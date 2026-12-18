/*
 * Copyright 2023 Denis Pynkin <denis.pynkin@collabora.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-qc-s5gen2-ble-device.h"
#include "fu-qc-s5gen2-device.h"
#include "fu-qc-s5gen2-firmware.h"
#include "fu-qc-s5gen2-hid-device.h"
#include "fu-qc-s5gen2-plugin.h"

struct _FuQcS5gen2Plugin {
	FuPlugin parent_instance;
};

G_DEFINE_TYPE(FuQcS5gen2Plugin, fu_qc_s5gen2_plugin, FU_TYPE_PLUGIN)

static void
fu_qc_s5gen2_plugin_init(FuQcS5gen2Plugin *self)
{
	fu_plugin_add_flag(FU_PLUGIN(self), FWUPD_PLUGIN_FLAG_MUTABLE_ENUMERATION);
}

static void
fu_qc_s5gen2_plugin_constructed(GObject *obj)
{
	FuPlugin *plugin = FU_PLUGIN(obj);
	FuContext *ctx = fu_plugin_get_context(plugin);
	fu_context_add_quirk_key(ctx, "QcS5gen2Gaia3VendorId");
	fu_plugin_add_udev_subsystem(plugin, "usb");
	fu_plugin_add_device_gtype(plugin, FU_TYPE_QC_S5GEN2_BLE_DEVICE);
	fu_plugin_add_device_gtype(plugin, FU_TYPE_QC_S5GEN2_HID_DEVICE);
	fu_plugin_set_device_gtype_default(plugin, FU_TYPE_QC_S5GEN2_DEVICE);
	fu_plugin_add_firmware_gtype(plugin, FU_TYPE_QC_S5GEN2_FIRMWARE);

	/* chain up to parent */
	G_OBJECT_CLASS(fu_qc_s5gen2_plugin_parent_class)->constructed(obj);
}

static gboolean
fu_qc_s5gen2_plugin_backend_device_added(FuPlugin *plugin,
					 FuDevice *device,
					 FuProgress *progress,
					 GError **error)
{
	FuContext *ctx = fu_plugin_get_context(plugin);
	g_autoptr(FuDevice) dev = NULL;
	g_autoptr(FuDevice) proxy = NULL;
	g_autoptr(FuDeviceLocker) locker_proxy = NULL;
	g_autoptr(FuDeviceLocker) locker = NULL;

	/* progress */
	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_add_flag(progress, FU_PROGRESS_FLAG_NO_PROFILE);
	fu_progress_add_step(progress, FWUPD_STATUS_LOADING, 4, "created");
	fu_progress_add_step(progress, FWUPD_STATUS_LOADING, 48, "open");
	fu_progress_add_step(progress, FWUPD_STATUS_LOADING, 48, "add");

	dev = g_object_new(FU_TYPE_QC_S5GEN2_DEVICE, "context", ctx, NULL);
	fu_device_incorporate(dev,
			      device,
			      FU_DEVICE_INCORPORATE_FLAG_ALL & ~FU_DEVICE_INCORPORATE_FLAG_PROXY);

	if (FU_IS_BLUETOOTH_DEVICE(device)) {
		/*
		 * FuBluetoothDevice already carries a FuBluetoothProxy and sets
		 * proxy_gtype=FuBluetoothProxy, so ProxyGType=FuQcS5gen2BleDevice
		 * from quirks is ignored on the backend device. Wire the 2-layer
		 * proxy chain explicitly:
		 *   FuQcS5gen2Device -> FuQcS5gen2BleDevice -> FuBluetoothProxy
		 */
		proxy = g_object_new(FU_TYPE_QC_S5GEN2_BLE_DEVICE, "context", ctx, NULL);
		fu_device_incorporate(proxy, device, FU_DEVICE_INCORPORATE_FLAG_ALL);
	} else {
		GType proxy_gtype = fu_device_get_proxy_gtype(device);
		if (proxy_gtype == G_TYPE_INVALID)
			proxy_gtype = FU_TYPE_QC_S5GEN2_HID_DEVICE;
		proxy = g_object_new(proxy_gtype, "context", ctx, NULL);
		fu_device_incorporate(proxy,
				      device,
				      FU_DEVICE_INCORPORATE_FLAG_ALL &
					  ~FU_DEVICE_INCORPORATE_FLAG_PROXY);
	}

	fu_device_add_private_flag(dev, FU_DEVICE_PRIVATE_FLAG_REFCOUNTED_PROXY);
	fu_device_set_proxy(dev, proxy);
	fu_device_set_target(dev, proxy);
	fu_progress_step_done(progress);

	/* open proxy first, incorporate discovered identity, then open device */
	locker_proxy = fu_device_locker_new(proxy, error);
	if (locker_proxy == NULL)
		return FALSE;
	fu_device_incorporate(dev, proxy, FU_DEVICE_INCORPORATE_FLAG_BASECLASS);
	locker = fu_device_locker_new(dev, error);
	if (locker == NULL)
		return FALSE;
	fu_progress_step_done(progress);

	fu_plugin_add_device(plugin, dev);
	fu_progress_step_done(progress);
	return TRUE;
}

static void
fu_qc_s5gen2_plugin_class_init(FuQcS5gen2PluginClass *klass)
{
	FuPluginClass *plugin_class = FU_PLUGIN_CLASS(klass);
	plugin_class->constructed = fu_qc_s5gen2_plugin_constructed;
	plugin_class->backend_device_added = fu_qc_s5gen2_plugin_backend_device_added;
}
