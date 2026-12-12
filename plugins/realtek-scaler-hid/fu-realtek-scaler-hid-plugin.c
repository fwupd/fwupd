/*
 * Copyright 2026 Realtek Corporation
 * Copyright 2026 Shadow Zhang <shadow_zhang@realsil.com.cn>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#include "config.h"

#include "fu-realtek-scaler-hid-device.h"
#include "fu-realtek-scaler-hid-plugin.h"

struct _FuRealtekScalerHidPlugin {
	FuPlugin parent_instance;
};

G_DEFINE_TYPE(FuRealtekScalerHidPlugin, fu_realtek_scaler_hid_plugin, FU_TYPE_PLUGIN)

/**
 * fu_realtek_scaler_hid_plugin_init:
 * @self: a #FuRealtekScalerHidPlugin
 *
 * Initializes the plugin instance.
 **/
static void
fu_realtek_scaler_hid_plugin_init(FuRealtekScalerHidPlugin *self)
{
}

/**
 * fu_realtek_scaler_hid_plugin_constructed:
 * @obj: a #FuRealtekScalerHidPlugin
 *
 * Adds the udev subsystem and device type for the plugin.
 **/
static void
fu_realtek_scaler_hid_plugin_constructed(GObject *obj)
{
	FuPlugin *plugin = FU_PLUGIN(obj);
	fu_plugin_add_udev_subsystem(plugin, "usb");
	fu_plugin_add_device_gtype(plugin, FU_TYPE_REALTEK_SCALER_HID_DEVICE);

	/* chain up to parent */
	G_OBJECT_CLASS(fu_realtek_scaler_hid_plugin_parent_class)->constructed(obj);
}

/**
 * fu_realtek_scaler_hid_plugin_class_init:
 * @klass: a #FuRealtekScalerHidPluginClass
 *
 * Initializes the plugin class, registering the vfuncs.
 **/
static void
fu_realtek_scaler_hid_plugin_class_init(FuRealtekScalerHidPluginClass *klass)
{
	FuPluginClass *plugin_class = FU_PLUGIN_CLASS(klass);
	plugin_class->constructed = fu_realtek_scaler_hid_plugin_constructed;
}
