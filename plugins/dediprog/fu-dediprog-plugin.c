/*
 * Copyright 2026 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-dediprog-device.h"
#include "fu-dediprog-plugin.h"

struct _FuDediprogPlugin {
	FuPlugin parent_instance;
};

G_DEFINE_TYPE(FuDediprogPlugin, fu_dediprog_plugin, FU_TYPE_PLUGIN)

static void
fu_dediprog_plugin_init(FuDediprogPlugin *self)
{
}

static void
fu_dediprog_plugin_constructed(GObject *obj)
{
	FuPlugin *plugin = FU_PLUGIN(obj);
	fu_plugin_add_udev_subsystem(plugin, "usb");
	fu_plugin_add_device_gtype(plugin, FU_TYPE_DEDIPROG_DEVICE);

	/* chain up to parent */
	G_OBJECT_CLASS(fu_dediprog_plugin_parent_class)->constructed(obj);
}

static void
fu_dediprog_plugin_class_init(FuDediprogPluginClass *klass)
{
	FuPluginClass *plugin_class = FU_PLUGIN_CLASS(klass);
	plugin_class->constructed = fu_dediprog_plugin_constructed;
}
