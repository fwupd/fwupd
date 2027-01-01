/*
 * Copyright 2027 Eugene Savelov <6831340+savelov@users.noreply.github.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-goodix-tls-device.h"
#include "fu-goodix-tls-firmware.h"
#include "fu-goodix-tls-plugin.h"

struct _FuGoodixTlsPlugin {
	FuPlugin parent_instance;
};

G_DEFINE_TYPE(FuGoodixTlsPlugin, fu_goodix_tls_plugin, FU_TYPE_PLUGIN)

static void
fu_goodix_tls_plugin_init(FuGoodixTlsPlugin *self)
{
}

static void
fu_goodix_tls_plugin_constructed(GObject *obj)
{
	FuPlugin *plugin = FU_PLUGIN(obj);
	FuContext *ctx = fu_plugin_get_context(plugin);
	fu_context_add_quirk_key(ctx, "GoodixTlsFirmwareName");
	fu_plugin_add_udev_subsystem(plugin, "usb");
	fu_plugin_add_device_gtype(plugin, FU_TYPE_GOODIX_TLS_DEVICE);
	fu_plugin_add_firmware_gtype(plugin, FU_TYPE_GOODIX_TLS_FIRMWARE);

	/* chain up to parent */
	G_OBJECT_CLASS(fu_goodix_tls_plugin_parent_class)->constructed(obj);
}

static void
fu_goodix_tls_plugin_class_init(FuGoodixTlsPluginClass *klass)
{
	FuPluginClass *plugin_class = FU_PLUGIN_CLASS(klass);
	plugin_class->constructed = fu_goodix_tls_plugin_constructed;
}
