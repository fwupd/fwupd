/*
 * Copyright 2026 Aaron Ye <aaron_ye@ilitek.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-ilitek-tddi-device.h"
#include "fu-ilitek-tddi-firmware.h"
#include "fu-ilitek-tddi-plugin.h"

struct _FuIlitekTddiPlugin {
	FuPlugin parent_instance;
};

G_DEFINE_TYPE(FuIlitekTddiPlugin, fu_ilitek_tddi_plugin, FU_TYPE_PLUGIN)

static void
fu_ilitek_tddi_plugin_init(FuIlitekTddiPlugin *self)
{
	fu_plugin_add_flag(FU_PLUGIN(self), FWUPD_PLUGIN_FLAG_MUTABLE_ENUMERATION);
}

static void
fu_ilitek_tddi_plugin_constructed(GObject *obj)
{
	FuPlugin *plugin = FU_PLUGIN(obj);
	FuContext *ctx = fu_plugin_get_context(plugin);
	fu_context_add_quirk_key(ctx, "IlitekTddiFlashLockMask");
	fu_context_add_quirk_key(ctx, "IlitekTddiFlashLockValue");
	fu_context_add_quirk_key(ctx, "IlitekTddiFlashUnlockMask");
	fu_context_add_quirk_key(ctx, "IlitekTddiFlashUnlockValue");
	fu_context_add_quirk_key(ctx, "IlitekTddiFlashOtpMask");
	fu_plugin_add_udev_subsystem(plugin, "hidraw");
	fu_plugin_add_device_gtype(plugin, FU_TYPE_ILITEK_TDDI_DEVICE);
	fu_plugin_add_firmware_gtype(plugin, FU_TYPE_ILITEK_TDDI_FIRMWARE);

	/* chain up to parent */
	G_OBJECT_CLASS(fu_ilitek_tddi_plugin_parent_class)->constructed(obj);
}

static void
fu_ilitek_tddi_plugin_class_init(FuIlitekTddiPluginClass *klass)
{
	FuPluginClass *plugin_class = FU_PLUGIN_CLASS(klass);
	plugin_class->constructed = fu_ilitek_tddi_plugin_constructed;
}
