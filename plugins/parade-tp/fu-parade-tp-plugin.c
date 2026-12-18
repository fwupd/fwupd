/*
 * Copyright 2026 Ruvim Piholyuk <ruvim.piholyuk@paradetech.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-parade-tp-device.h"
#include "fu-parade-tp-firmware.h"
#include "fu-parade-tp-plugin.h"

struct _FuParadeTpPlugin {
	FuPlugin parent_instance;
};

G_DEFINE_TYPE(FuParadeTpPlugin, fu_parade_tp_plugin, FU_TYPE_PLUGIN)

static void
fu_parade_tp_plugin_init(FuParadeTpPlugin *self)
{
	fu_plugin_add_flag(FU_PLUGIN(self), FWUPD_PLUGIN_FLAG_MUTABLE_ENUMERATION);
}

static void
fu_parade_tp_plugin_constructed(GObject *obj)
{
	FuPlugin *plugin = FU_PLUGIN(obj);
	fu_plugin_add_udev_subsystem(plugin, "hidraw");
	fu_plugin_add_device_gtype(plugin, FU_TYPE_PARADE_TP_DEVICE);
	fu_plugin_add_firmware_gtype(plugin, FU_TYPE_PARADE_TP_FIRMWARE);
	G_OBJECT_CLASS(fu_parade_tp_plugin_parent_class)->constructed(obj);
}

static void
fu_parade_tp_plugin_class_init(FuParadeTpPluginClass *klass)
{
	FuPluginClass *plugin_class = FU_PLUGIN_CLASS(klass);
	plugin_class->constructed = fu_parade_tp_plugin_constructed;
}
