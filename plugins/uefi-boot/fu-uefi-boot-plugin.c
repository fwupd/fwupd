/*
 * Copyright 2025 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-uefi-boot-db-device.h"
#include "fu-uefi-boot-dbx-crt.h"
#include "fu-uefi-boot-dbx-device.h"
#include "fu-uefi-boot-kek-device.h"
#include "fu-uefi-boot-pk-device.h"
#include "fu-uefi-boot-plugin.h"

struct _FuUefiBootPlugin {
	FuPlugin parent_instance;
	FuUefiBootPkDevice *device_pk;
	FuUefiBootKekDevice *device_kek;
	FuUefiBootDbDevice *device_db;
	FuUefiBootDbxDevice *device_dbx;
};

G_DEFINE_TYPE(FuUefiBootPlugin, fu_uefi_boot_plugin, FU_TYPE_PLUGIN)

#define FU_UEFI_BOOT_PLUGIN_INHIBIT_ID_REVOKE "revoke-certificates"

/* allow the user to opt-out of revoking db certificates */
static void
fu_uefi_boot_plugin_ensure_revoke_inhibit(FuUefiBootPlugin *self)
{
	FuPlugin *plugin = FU_PLUGIN(self);
	GPtrArray *children = fu_device_get_children(FU_DEVICE(self->device_dbx));
	gboolean enabled = fu_plugin_get_config_value_boolean(plugin, "RevokeCertificates");

	for (guint i = 0; i < children->len; i++) {
		FuDevice *child = g_ptr_array_index(children, i);
		if (!FU_IS_UEFI_BOOT_DBX_CRT(child))
			continue;
		if (enabled) {
			fu_device_uninhibit(child, FU_UEFI_BOOT_PLUGIN_INHIBIT_ID_REVOKE);
		} else {
			fu_device_inhibit(
			    child,
			    FU_UEFI_BOOT_PLUGIN_INHIBIT_ID_REVOKE,
			    "Certificate revocation is disabled by RevokeCertificates");
		}
	}
}

/* the daemon config file was edited, so the user may have changed RevokeCertificates */
static void
fu_uefi_boot_plugin_config_changed_cb(FuContext *ctx, FuUefiBootPlugin *self)
{
	fu_uefi_boot_plugin_ensure_revoke_inhibit(self);
}

static gboolean
fu_uefi_boot_plugin_coldplug(FuPlugin *plugin, FuProgress *progress, GError **error)
{
	FuContext *ctx = fu_plugin_get_context(plugin);
	FuUefiBootPlugin *self = FU_UEFI_BOOT_PLUGIN(plugin);
	const gchar *pk_key_id;
	GPtrArray *db_children;
	GPtrArray *kek_children;

	/* PK */
	if (!fu_device_probe(FU_DEVICE(self->device_pk), error))
		return FALSE;
	pk_key_id = fu_uefi_boot_pk_device_get_key_id(FU_UEFI_PK_DEVICE(self->device_pk));
	if (pk_key_id != NULL)
		fu_plugin_add_report_metadata(plugin, "UefiPkKeyId", pk_key_id);
	fu_plugin_add_device(plugin, FU_DEVICE(self->device_pk));

	/* KEK */
	if (!fu_device_probe(FU_DEVICE(self->device_kek), error))
		return FALSE;
	kek_children = fu_device_get_children(FU_DEVICE(self->device_kek));
	for (guint i = 0; i < kek_children->len; i++) {
		FuDevice *kek_child = g_ptr_array_index(kek_children, i);
		if (fu_device_has_private_flag(FU_DEVICE(self->device_pk),
					       FU_UEFI_DEVICE_PRIVATE_FLAG_IS_EXTERNAL)) {
			fu_device_add_problem(kek_child, FWUPD_DEVICE_PROBLEM_FIRMWARE_LOCKED);
		}
	}
	if (fu_context_has_hwid_flag(ctx, "no-kek-updates")) {
		fu_device_inhibit(FU_DEVICE(self->device_kek),
				  "no-kek",
				  "Cannot accept KEK updates");
	}
	fu_plugin_add_device(plugin, FU_DEVICE(self->device_kek));

	/* db */
	if (!fu_device_probe(FU_DEVICE(self->device_db), error))
		return FALSE;
	db_children = fu_device_get_children(FU_DEVICE(self->device_db));
	for (guint i = 0; i < db_children->len; i++) {
		FuDevice *db_child = g_ptr_array_index(db_children, i);
		if (!fu_plugin_get_config_value_boolean(plugin, "UpdateWindowsCA") &&
		    !fu_context_has_flag(ctx, FU_CONTEXT_FLAG_DUAL_BOOT_WINDOWS) &&
		    fu_device_has_instance_id(db_child,
					      /* Windows Production PCA */
					      "UEFI\\CRT_1A8B6903D64CC9AD09D12FCB355663A458A09EF0",
					      FU_DEVICE_INSTANCE_FLAG_VISIBLE)) {
			fu_device_add_problem(db_child, FWUPD_DEVICE_PROBLEM_LOWER_PRIORITY);
		}
		if (fu_device_has_private_flag(FU_DEVICE(self->device_kek),
					       FU_UEFI_DEVICE_PRIVATE_FLAG_IS_EXTERNAL)) {
			fu_device_add_problem(db_child, FWUPD_DEVICE_PROBLEM_FIRMWARE_LOCKED);
		}
	}
	fu_plugin_add_device(plugin, FU_DEVICE(self->device_db));

	/* dbx */
	if (!fu_device_probe(FU_DEVICE(self->device_dbx), error))
		return FALSE;
	if (fu_context_has_hwid_flag(ctx, "no-dbx-updates")) {
		fu_device_inhibit(FU_DEVICE(self->device_dbx),
				  "no-dbx",
				  "System firmware cannot accept DBX updates");
	}
	fu_uefi_boot_plugin_ensure_revoke_inhibit(self);
	fu_plugin_add_device(plugin, FU_DEVICE(self->device_dbx));

	/* success */
	return TRUE;
}

static gboolean
fu_uefi_boot_plugin_modify_config(FuPlugin *plugin,
				  const gchar *key,
				  const gchar *value,
				  GError **error)
{
	FuUefiBootPlugin *self = FU_UEFI_BOOT_PLUGIN(plugin);
	const gchar *keys[] = {"UpdateWindowsCA", "RevokeCertificates", NULL};
	if (!g_strv_contains(keys, key)) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "config key %s not supported",
			    key);
		return FALSE;
	}
	if (!fu_plugin_set_config_value(plugin, key, value, error))
		return FALSE;
	if (g_strcmp0(key, "RevokeCertificates") == 0)
		fu_uefi_boot_plugin_ensure_revoke_inhibit(self);
	return TRUE;
}

static void
fu_uefi_boot_plugin_init(FuUefiBootPlugin *self)
{
}

static void
fu_uefi_boot_plugin_constructed(GObject *obj)
{
	FuPlugin *plugin = FU_PLUGIN(obj);
	FuUefiBootPlugin *self = FU_UEFI_BOOT_PLUGIN(plugin);
	g_autoptr(FuVolume) esp = NULL;
	g_autoptr(GError) error_udisks2 = NULL;
	FuContext *ctx = fu_plugin_get_context(plugin);

	self->device_pk = fu_uefi_boot_pk_device_new(ctx);
	self->device_kek = fu_uefi_boot_kek_device_new(ctx);
	self->device_db = fu_uefi_boot_db_device_new(ctx);
	self->device_dbx = fu_uefi_boot_dbx_device_new(ctx);

	fu_plugin_add_device_gtype(plugin, FU_TYPE_UEFI_BOOT_PK_DEVICE);
	fu_plugin_add_device_gtype(plugin, FU_TYPE_UEFI_BOOT_KEK_DEVICE);
	fu_plugin_add_device_gtype(plugin, FU_TYPE_UEFI_BOOT_DB_DEVICE);
	fu_plugin_add_device_gtype(plugin, FU_TYPE_UEFI_BOOT_DBX_DEVICE);

	/* defaults changed here will also be reflected in the fwupd.conf man page */
	fu_plugin_set_config_default(plugin, "UpdateWindowsCA", "false");
	fu_plugin_set_config_default(plugin, "RevokeCertificates", "true");
	fu_plugin_add_firmware_gtype(plugin, FU_TYPE_EFI_SIGNATURE_LIST);
	g_signal_connect_object(ctx,
				"config-changed",
				G_CALLBACK(fu_uefi_boot_plugin_config_changed_cb),
				self,
				G_CONNECT_DEFAULT);

	/* ensure that an ESP was found */
	esp = fu_context_get_default_esp(ctx, &error_udisks2);
	if (esp == NULL) {
		g_info("cannot find default ESP: %s", error_udisks2->message);
		fu_plugin_add_flag(plugin, FWUPD_PLUGIN_FLAG_ESP_NOT_FOUND);
		fu_plugin_add_flag(plugin, FWUPD_PLUGIN_FLAG_CLEAR_UPDATABLE);
		fu_plugin_add_flag(plugin, FWUPD_PLUGIN_FLAG_USER_WARNING);
	}

	/* chain up to parent */
	G_OBJECT_CLASS(fu_uefi_boot_plugin_parent_class)->constructed(obj);
}

static void
fu_uefi_boot_plugin_finalize(GObject *obj)
{
	FuUefiBootPlugin *self = FU_UEFI_BOOT_PLUGIN(obj);
	g_clear_object(&self->device_pk);
	g_clear_object(&self->device_kek);
	g_clear_object(&self->device_db);
	g_clear_object(&self->device_dbx);
	G_OBJECT_CLASS(fu_uefi_boot_plugin_parent_class)->finalize(obj);
}

static void
fu_uefi_boot_plugin_class_init(FuUefiBootPluginClass *klass)
{
	FuPluginClass *plugin_class = FU_PLUGIN_CLASS(klass);
	GObjectClass *object_class = G_OBJECT_CLASS(klass);
	object_class->finalize = fu_uefi_boot_plugin_finalize;
	plugin_class->modify_config = fu_uefi_boot_plugin_modify_config;
	plugin_class->constructed = fu_uefi_boot_plugin_constructed;
	plugin_class->coldplug = fu_uefi_boot_plugin_coldplug;
}
