/*
 * Copyright 2026 Arno Dubois <a.dubois@criteo.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-dell-psb-device.h"
#include "fu-dell-psb-maser.h"
#include "fu-dell-psb-plugin.h"

struct _FuDellPsbPlugin {
	FuPlugin parent_instance;
};

G_DEFINE_TYPE(FuDellPsbPlugin, fu_dell_psb_plugin, FU_TYPE_PLUGIN)

static void
fu_dell_psb_plugin_init(FuDellPsbPlugin *self)
{
}

static gboolean
fu_dell_psb_plugin_composite_cleanup(FuPlugin *plugin,
				     GPtrArray *devices,
				     FwupdUpdateState update_state,
				     GError **error)
{
	FuContext *ctx = fu_plugin_get_context(plugin);
	gboolean updated = FALSE;

	/* nothing is staged, or something failed */
	if (update_state != FWUPD_UPDATE_STATE_SUCCESS)
		return TRUE;

	/* once per transaction, as the switches share the one BMC */
	for (guint i = 0; i < devices->len; i++) {
		FuDevice *device = g_ptr_array_index(devices, i);
		if (!FU_IS_DELL_PSB_DEVICE(device))
			continue;
		if (fu_device_get_update_state(device) == FWUPD_UPDATE_STATE_NEEDS_REBOOT)
			updated = TRUE;
	}
	if (!updated)
		return TRUE;

	/* the vendor tool does this too, so that the next reboot activates the image */
	if (!fu_dell_psb_maser_register_power_cycle(ctx, error)) {
		g_prefix_error_literal(error, "failed to register power cycle with the BMC: ");
		return FALSE;
	}
	return TRUE;
}

static void
fu_dell_psb_plugin_constructed(GObject *obj)
{
	FuPlugin *plugin = FU_PLUGIN(obj);
	FuContext *ctx = fu_plugin_get_context(plugin);

	/* the device checks this key against the PCI parent's instance ID */
	fu_context_add_quirk_key(ctx, "DellPsbDevice");
	fu_plugin_add_device_udev_subsystem(plugin, "scsi_generic");
	fu_plugin_add_device_gtype(plugin, FU_TYPE_DELL_PSB_DEVICE);

	/* chain up to parent */
	G_OBJECT_CLASS(fu_dell_psb_plugin_parent_class)->constructed(obj);
}

static void
fu_dell_psb_plugin_class_init(FuDellPsbPluginClass *klass)
{
	FuPluginClass *plugin_class = FU_PLUGIN_CLASS(klass);
	plugin_class->constructed = fu_dell_psb_plugin_constructed;
	plugin_class->composite_cleanup = fu_dell_psb_plugin_composite_cleanup;
}
