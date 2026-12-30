/*
 * Copyright 2026 B.O.W
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-bow-hid-device.h"
#include "fu-bow-hid-firmware.h"
#include "fu-bow-hid-plugin.h"

struct _FuBowHidPlugin {
	FuPlugin parent_instance;
};

G_DEFINE_TYPE(FuBowHidPlugin, fu_bow_hid_plugin, FU_TYPE_PLUGIN)

static void
fu_bow_hid_plugin_init(FuBowHidPlugin *self)
{
}

static void
fu_bow_hid_plugin_constructed(GObject *obj)
{
	FuPlugin *plugin = FU_PLUGIN(obj);
	fu_plugin_add_udev_subsystem(plugin, "usb");
	fu_plugin_add_device_gtype(plugin, FU_TYPE_BOW_HID_DEVICE);
	fu_plugin_add_firmware_gtype(plugin, FU_TYPE_BOW_HID_FIRMWARE);

	/* chain up to parent */
	G_OBJECT_CLASS(fu_bow_hid_plugin_parent_class)->constructed(obj);
}

static void
fu_bow_hid_plugin_class_init(FuBowHidPluginClass *klass)
{
	FuPluginClass *plugin_class = FU_PLUGIN_CLASS(klass);
	plugin_class->constructed = fu_bow_hid_plugin_constructed;
}
