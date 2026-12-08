/*
 * Copyright 2026 JS Park <mameforever2@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-lxs-touch-device.h"
#include "fu-lxs-touch-firmware.h"
#include "fu-lxs-touch-lxsip-device.h"
#include "fu-lxs-touch-lxsip-firmware.h"
#include "fu-lxs-touch-plugin.h"
#include "fu-lxs-touch-sw47702-device.h"
#include "fu-lxs-touch-sw47702-firmware.h"

struct _FuLxsTouchPlugin {
	FuPlugin parent_instance;
};

G_DEFINE_TYPE(FuLxsTouchPlugin, fu_lxs_touch_plugin, FU_TYPE_PLUGIN)

/* lxs-touch.quirk decides which devices are offered to this plugin, this table decides which
 * device classes are tried for them. An exact VID and PID rule wins over a VID rule, so a known
 * PID can be pinned to one class. The classes of a rule are tried in order: each one verifies the
 * protocol when the device is opened and declines it when the device speaks another protocol, so
 * ICs with different protocols can share a VID without listing every PID. The known PIDs are
 * pinned so the devices that speak SWIP never see the LXSIP probe, any other PID is tried as
 * LXSIP first and then as the SWIP IC of its VID. The SW47702 and the SW47706 keep their PID in
 * the bootloader, so one row covers both modes of an IC: the protocol name that is read from the
 * device tells them apart, not the PID */
static const FuLxsTouchIcEntry fu_lxs_touch_plugin_ics[] = {
    /* SW42101 (SWIP) */
    {0x1FD2, 0x5010, {fu_lxs_touch_device_get_type}},
    {0x1FD2, 0xB011, {fu_lxs_touch_device_get_type}},
    {0x1FD2,
     FU_LXS_TOUCH_PID_ANY,
     {fu_lxs_touch_lxsip_device_get_type, fu_lxs_touch_device_get_type}},
    /* SW47702 (SWIP) */
    {0x29BD, 0x9082, {fu_lxs_touch_sw47702_device_get_type}},
    /* SW47706 (LXSIP) */
    {0x29BD, 0x9086, {fu_lxs_touch_lxsip_device_get_type}},
    {0x29BD,
     FU_LXS_TOUCH_PID_ANY,
     {fu_lxs_touch_lxsip_device_get_type, fu_lxs_touch_sw47702_device_get_type}},
};

static const FuLxsTouchIcEntry *
fu_lxs_touch_plugin_lookup_entry(const FuLxsTouchIcEntry *entries,
				 gsize n_entries,
				 guint16 vid,
				 guint16 pid)
{
	const FuLxsTouchIcEntry *entry_vid = NULL;

	for (gsize i = 0; i < n_entries; i++) {
		const FuLxsTouchIcEntry *entry = &entries[i];
		if (entry->vid != vid)
			continue;
		if (entry->pid == pid)
			return entry;
		if (entry->pid == FU_LXS_TOUCH_PID_ANY && entry_vid == NULL)
			entry_vid = entry;
	}
	return entry_vid;
}

const FuLxsTouchIcEntry *
fu_lxs_touch_plugin_get_entry(guint16 vid, guint16 pid)
{
	return fu_lxs_touch_plugin_lookup_entry(fu_lxs_touch_plugin_ics,
						G_N_ELEMENTS(fu_lxs_touch_plugin_ics),
						vid,
						pid);
}

guint
fu_lxs_touch_plugin_get_entry_gtypes(const FuLxsTouchIcEntry *entry, GType *gtypes)
{
	guint n_gtypes = 0;

	for (guint i = 0; i < FU_LXS_TOUCH_IC_GTYPES_MAX && entry->get_gtypes[i] != NULL; i++)
		gtypes[n_gtypes++] = entry->get_gtypes[i]();
	return n_gtypes;
}

static gboolean
fu_lxs_touch_plugin_add_device_from_gtypes(FuPlugin *plugin,
					   FuDevice *device,
					   const GType *gtypes,
					   guint n_gtypes,
					   GError **error)
{
	gint code = FWUPD_ERROR_NOT_SUPPORTED;
	g_autoptr(GString) tried = g_string_new(NULL);

	for (guint i = 0; i < n_gtypes; i++) {
		g_autoptr(FuDevice) dev = NULL;
		g_autoptr(FuDeviceLocker) locker = NULL;
		g_autoptr(GError) error_local = NULL;

		/* opening the device verifies the protocol, so a device that speaks another one is
		 * declined and the next class gets its turn */
		dev = g_object_new(gtypes[i], "context", fu_plugin_get_context(plugin), NULL);
		fu_device_incorporate(dev, device, FU_DEVICE_INCORPORATE_FLAG_ALL);
		locker = fu_device_locker_new(dev, &error_local);
		if (locker == NULL) {
			fwupd_error_convert(&error_local);
			g_debug("%s declined: %s", g_type_name(gtypes[i]), error_local->message);
			if (code == FWUPD_ERROR_NOT_SUPPORTED &&
			    !g_error_matches(error_local, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED))
				code = error_local->code;
			if (tried->len > 0)
				g_string_append(tried, ", ");
			g_string_append_printf(tried,
					       "%s: %s",
					       g_type_name(gtypes[i]),
					       error_local->message);
			continue;
		}
		fu_plugin_add_device(plugin, dev);
		return TRUE;
	}

	/* a device that no class accepted is only an error if one of them could not talk to it */
	g_set_error(error,
		    FWUPD_ERROR,
		    code,
		    "no device class accepted the device: %s",
		    tried->str);
	return FALSE;
}

static void
fu_lxs_touch_plugin_init(FuLxsTouchPlugin *self)
{
}

static void
fu_lxs_touch_plugin_constructed(GObject *obj)
{
	FuPlugin *plugin = FU_PLUGIN(obj);
	fu_plugin_add_udev_subsystem(plugin, "hidraw");
	fu_plugin_set_device_gtype_default(plugin, FU_TYPE_LXS_TOUCH_DEVICE);
	fu_plugin_add_device_gtype(plugin, FU_TYPE_LXS_TOUCH_SW47702_DEVICE);
	fu_plugin_add_device_gtype(plugin, FU_TYPE_LXS_TOUCH_LXSIP_DEVICE);
	fu_plugin_add_firmware_gtype(plugin, FU_TYPE_LXS_TOUCH_FIRMWARE);
	fu_plugin_add_firmware_gtype(plugin, FU_TYPE_LXS_TOUCH_SW47702_FIRMWARE);
	fu_plugin_add_firmware_gtype(plugin, FU_TYPE_LXS_TOUCH_LXSIP_FIRMWARE);

	/* chain up to parent */
	G_OBJECT_CLASS(fu_lxs_touch_plugin_parent_class)->constructed(obj);
}

static gboolean
fu_lxs_touch_plugin_backend_device_added(FuPlugin *plugin,
					 FuDevice *device,
					 FuProgress *progress,
					 GError **error)
{
	GType gtypes[FU_LXS_TOUCH_IC_GTYPES_MAX] = {G_TYPE_INVALID};
	guint n_gtypes = 0;
	GType gtype = fu_device_get_specialized_gtype(device);

	/* a GType from a quirk always wins, so a new PID can be tried without a rebuild */
	if (gtype != G_TYPE_INVALID) {
		gtypes[n_gtypes++] = gtype;
	} else {
		const FuLxsTouchIcEntry *entry =
		    fu_lxs_touch_plugin_get_entry(fu_device_get_vid(device),
						  fu_device_get_pid(device));
		if (entry != NULL)
			n_gtypes = fu_lxs_touch_plugin_get_entry_gtypes(entry, gtypes);
	}
	if (n_gtypes == 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "no known IC for VID 0x%04x, PID 0x%04x",
			    fu_device_get_vid(device),
			    fu_device_get_pid(device));
		return FALSE;
	}
	return fu_lxs_touch_plugin_add_device_from_gtypes(plugin, device, gtypes, n_gtypes, error);
}

static void
fu_lxs_touch_plugin_class_init(FuLxsTouchPluginClass *klass)
{
	FuPluginClass *plugin_class = FU_PLUGIN_CLASS(klass);
	plugin_class->constructed = fu_lxs_touch_plugin_constructed;
	plugin_class->backend_device_added = fu_lxs_touch_plugin_backend_device_added;
}
