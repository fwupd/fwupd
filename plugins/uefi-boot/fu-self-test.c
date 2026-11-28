/*
 * Copyright 2020 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include <fwupdplugin.h>

#include "fwupd-security-attr-private.h"

#include "fu-context-private.h"
#include "fu-device-private.h"
#include "fu-efi-signature-private.h"
#include "fu-efi-x509-signature-private.h"
#include "fu-pefile-struct.h"
#include "fu-plugin-private.h"
#include "fu-security-attrs-private.h"
#include "fu-uefi-boot-common.h"
#include "fu-uefi-boot-db-device.h"
#include "fu-uefi-boot-dbx-crt.h"
#include "fu-uefi-boot-dbx-device.h"
#include "fu-uefi-boot-dbx-svn.h"
#include "fu-uefi-boot-kek-device.h"
#include "fu-uefi-boot-plugin.h"

/* the test quirk file adds the Windows Production PCA instance ID to this certificate */
#define FU_UEFI_BOOT_SELF_TEST_WINDOWS_PCA "O=Test,CN=Test Windows PCA"

static FuFirmware *
fu_uefi_boot_self_test_siglist_x509_new(const gchar *subject)
{
	gboolean ret;
	g_autoptr(FuEfiX509Signature) sig = fu_efi_x509_signature_new();
	g_autoptr(FuFirmware) siglist = NULL;
	g_autoptr(GError) error = NULL;

	fu_efi_x509_signature_set_subject(sig, subject);
	siglist = fu_efi_signature_list_new();
	ret = fu_firmware_add_image(siglist, FU_FIRMWARE(sig), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	return g_steal_pointer(&siglist);
}

/* sets up the PK, KEK, db and dbx so that the plugin can coldplug */
static FuContext *
fu_uefi_boot_self_test_coldplug_context_new(FuEfiSecureBootSiglistKind kind_external,
					    const gchar *db_subject)
{
	gboolean ret;
	guint8 buf[32] = {0x0};
	struct {
		FuEfiSecureBootSiglistKind kind;
		const gchar *subject;
	} map[] = {
	    {FU_EFI_SECURE_BOOT_SIGLIST_KIND_PK, "O=Test,CN=Test PK"},
	    {FU_EFI_SECURE_BOOT_SIGLIST_KIND_KEK, "O=Test,CN=Test KEK CA 2023"},
	    {FU_EFI_SECURE_BOOT_SIGLIST_KIND_DB, db_subject},
	};
	g_autofree gchar *quirks_dir =
	    g_test_build_filename(G_TEST_DIST, "tests", "quirks.d", NULL);
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(FuEfiSignature) sig_dbx = fu_efi_signature_new(FU_EFI_SIGNATURE_KIND_SHA256);
	g_autoptr(FuFirmware) siglist_dbx = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GBytes) csum = g_bytes_new(buf, sizeof(buf));
	g_autoptr(GError) error = NULL;

	ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_CACHE | FU_CONTEXT_FLAG_DUMMY_EFIVARS |
				  FU_CONTEXT_FLAG_INHIBIT_VOLUME_MOUNT);
	fu_context_set_path(ctx, FU_PATH_KIND_DATADIR_QUIRKS, quirks_dir);
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	for (guint i = 0; i < G_N_ELEMENTS(map); i++) {
		if (map[i].kind == kind_external) {
			g_autoptr(FuEfiSignature) sig =
			    fu_efi_signature_new(FU_EFI_SIGNATURE_KIND_EXTERNAL);
			g_autoptr(FuFirmware) siglist = NULL;
			siglist = fu_efi_signature_list_new();
			ret = fu_firmware_add_image(siglist, FU_FIRMWARE(sig), &error);
			g_assert_no_error(error);
			g_assert_true(ret);
			ret = fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
								 map[i].kind,
								 siglist,
								 &error);
			g_assert_no_error(error);
			g_assert_true(ret);
		} else {
			g_autoptr(FuFirmware) siglist =
			    fu_uefi_boot_self_test_siglist_x509_new(map[i].subject);
			ret = fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
								 map[i].kind,
								 siglist,
								 &error);
			g_assert_no_error(error);
			g_assert_true(ret);
		}
	}
	fu_firmware_set_bytes(FU_FIRMWARE(sig_dbx), csum);
	siglist_dbx = fu_efi_signature_list_new();
	ret = fu_firmware_add_image(siglist_dbx, FU_FIRMWARE(sig_dbx), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_DBX,
						 siglist_dbx,
						 &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	return g_steal_pointer(&ctx);
}

/* runs coldplug and returns the only child of the device with the given type */
static FuDevice *
fu_uefi_boot_self_test_coldplug(FuPlugin *plugin, GType gtype)
{
	gboolean ret;
	FuDevice *device_found = NULL;
	GPtrArray *devices;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GError) error = NULL;

	ret = fu_plugin_runner_coldplug(plugin, progress, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	devices = fu_plugin_get_devices(plugin);
	for (guint i = 0; i < devices->len; i++) {
		FuDevice *device = g_ptr_array_index(devices, i);
		if (G_TYPE_CHECK_INSTANCE_TYPE(device, gtype))
			device_found = device;
	}
	g_assert_nonnull(device_found);
	g_assert_cmpint(fu_device_get_children(device_found)->len, ==, 1);
	return g_object_ref(g_ptr_array_index(fu_device_get_children(device_found), 0));
}

static FuDevice *
fu_uefi_boot_self_test_coldplug_child(FuEfiSecureBootSiglistKind kind_external,
				      const gchar *db_subject,
				      GType gtype)
{
	g_autoptr(FuContext) ctx =
	    fu_uefi_boot_self_test_coldplug_context_new(kind_external, db_subject);
	g_autoptr(FuPlugin) plugin = NULL;

	plugin = fu_plugin_new_from_gtype(fu_uefi_boot_plugin_get_type(), ctx);
	fu_plugin_runner_init(plugin);
	fwupd_plugin_add_flag(FWUPD_PLUGIN(plugin), FWUPD_PLUGIN_FLAG_TEST_ONLY);
	return fu_uefi_boot_self_test_coldplug(plugin, gtype);
}

static void
fu_uefi_boot_kek_external_locked_func(void)
{
	g_autoptr(FuDevice) child = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	/* PK is external, so KEK child should be locked */
	child = fu_uefi_boot_self_test_coldplug_child(FU_EFI_SECURE_BOOT_SIGLIST_KIND_PK,
						      "O=Test,CN=Test UEFI CA 2023",
						      FU_TYPE_UEFI_BOOT_KEK_DEVICE);
	g_assert_true(fu_device_has_problem(child, FWUPD_DEVICE_PROBLEM_FIRMWARE_LOCKED));
}

static void
fu_uefi_boot_kek_external_not_locked_func(void)
{
	g_autoptr(FuDevice) child = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	/* PK is NOT external, so KEK child should NOT be locked */
	child = fu_uefi_boot_self_test_coldplug_child(FU_EFI_SECURE_BOOT_SIGLIST_KIND_UNKNOWN,
						      "O=Test,CN=Test UEFI CA 2023",
						      FU_TYPE_UEFI_BOOT_KEK_DEVICE);
	g_assert_false(fu_device_has_problem(child, FWUPD_DEVICE_PROBLEM_FIRMWARE_LOCKED));
}

static void
fu_uefi_boot_db_default_ids_func(void)
{
	gboolean ret;
	GPtrArray *children;
	gboolean found_crtd = FALSE;
	g_autofree gchar *quirk_fn = NULL;
	g_autoptr(FuContext) ctx =
	    fu_context_new_full(FU_CONTEXT_FLAG_NO_CACHE | FU_CONTEXT_FLAG_DUMMY_EFIVARS |
				FU_CONTEXT_FLAG_INHIBIT_VOLUME_MOUNT);
	g_autoptr(FuDevice) device = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(FuFirmware) siglist_db = NULL;
	g_autoptr(FuFirmware) siglist_default = NULL;
	g_autoptr(GError) error = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	/* set up quirks */
	tmpdir = fu_temporary_directory_new("uefi-db", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);
	quirk_fn = fu_temporary_directory_build(tmpdir, "uefi-db.quirk", NULL);
	ret = g_file_set_contents(quirk_fn,
				  "[93f84748-c854-5d6b-b78a-13c2361e0758]\n"
				  "Flags = use-db-default-ids\n",
				  -1,
				  &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	fu_context_set_tmpdir(ctx, FU_PATH_KIND_DATADIR_QUIRKS, tmpdir);
	fu_hwids_add_guid(fu_context_get_hwids(ctx), "93f84748-c854-5d6b-b78a-13c2361e0758");
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_HWID_CONFIG, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_true(fu_context_has_hwid_flag(ctx, "use-db-default-ids"));

	/* set the db and dbDefault EFI variables */
	siglist_db = fu_uefi_boot_self_test_siglist_x509_new("O=Test,CN=Test UEFI CA 2011");
	ret = fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_DB,
						 siglist_db,
						 &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	siglist_default = fu_uefi_boot_self_test_siglist_x509_new("O=Test,CN=Test UEFI CA 2023");
	ret = fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_DB_DEFAULT,
						 siglist_default,
						 &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* probe should create children with CRTD instance IDs */
	device = FU_DEVICE(fu_uefi_boot_db_device_new(ctx));
	ret = fu_device_probe(device, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* verify at least one child has a CRTD instance ID */
	children = fu_device_get_children(device);
	g_assert_cmpint(children->len, >, 0);
	for (guint i = 0; i < children->len; i++) {
		FuDevice *child = g_ptr_array_index(children, i);
		GPtrArray *instance_ids = fu_device_get_instance_ids(child);
		for (guint j = 0; j < instance_ids->len; j++) {
			const gchar *instance_id = g_ptr_array_index(instance_ids, j);
			if (g_strstr_len(instance_id, -1, "CRTD_") != NULL) {
				found_crtd = TRUE;
				break;
			}
		}
	}
	g_assert_true(found_crtd);
}

static void
fu_uefi_boot_db_no_default_ids_func(void)
{
	gboolean ret;
	GPtrArray *children;
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(FuDevice) device = NULL;
	g_autoptr(FuFirmware) siglist = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GError) error = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	/* flag should NOT be set */
	ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_CACHE | FU_CONTEXT_FLAG_DUMMY_EFIVARS |
				  FU_CONTEXT_FLAG_INHIBIT_VOLUME_MOUNT | FU_CONTEXT_FLAG_NO_QUIRKS);
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_false(fu_context_has_hwid_flag(ctx, "use-db-default-ids"));

	/* probe should create children without CRTD instance IDs */
	siglist = fu_uefi_boot_self_test_siglist_x509_new("O=Test,CN=Test UEFI CA 2011");
	ret = fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_DB,
						 siglist,
						 &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	device = FU_DEVICE(fu_uefi_boot_db_device_new(ctx));
	ret = fu_device_probe(device, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* verify no child has a CRTD instance ID */
	children = fu_device_get_children(device);
	g_assert_cmpint(children->len, >, 0);
	for (guint i = 0; i < children->len; i++) {
		FuDevice *child = g_ptr_array_index(children, i);
		GPtrArray *instance_ids = fu_device_get_instance_ids(child);
		for (guint j = 0; j < instance_ids->len; j++) {
			const gchar *instance_id = g_ptr_array_index(instance_ids, j);
			g_assert_null(g_strstr_len(instance_id, -1, "CRTD_"));
		}
	}
}

static void
fu_uefi_boot_db_revoked_func(void)
{
	gboolean ret;
	GPtrArray *children;
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(FuDevice) device = NULL;
	g_autoptr(FuFirmware) siglist_db = fu_efi_signature_list_new();
	g_autoptr(FuFirmware) siglist_dbx = fu_efi_signature_list_new();
	g_autoptr(FuFirmware) siglist_revoked = NULL;
	g_autoptr(FuFirmware) siglist_trusted = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GByteArray) buf_db = g_byte_array_new();
	g_autoptr(GBytes) blob_db = NULL;
	g_autoptr(GBytes) blob_revoked = NULL;
	g_autoptr(GBytes) blob_trusted = NULL;
	g_autoptr(GError) error = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_CACHE | FU_CONTEXT_FLAG_DUMMY_EFIVARS |
				  FU_CONTEXT_FLAG_INHIBIT_VOLUME_MOUNT | FU_CONTEXT_FLAG_NO_QUIRKS);
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* the db is two EFI_SIGNATURE_LISTs back-to-back, and writing generates a new
	 * certificate each time so the dbx has to use the exact same blob as the db */
	siglist_revoked = fu_uefi_boot_self_test_siglist_x509_new("O=Test,CN=Test Revoked CA 2011");
	siglist_trusted = fu_uefi_boot_self_test_siglist_x509_new("O=Test,CN=Test Trusted CA 2023");
	blob_revoked = fu_firmware_write(siglist_revoked, &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob_revoked);
	blob_trusted = fu_firmware_write(siglist_trusted, &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob_trusted);
	fu_byte_array_append_bytes(buf_db, blob_revoked);
	fu_byte_array_append_bytes(buf_db, blob_trusted);
	blob_db = g_bytes_new(buf_db->data, buf_db->len);
	ret = fu_firmware_parse_bytes(siglist_db,
				      blob_db,
				      0x0,
				      FU_FIRMWARE_PARSE_FLAG_CACHE_BLOB,
				      &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_firmware_parse_bytes(siglist_dbx,
				      blob_revoked,
				      0x0,
				      FU_FIRMWARE_PARSE_FLAG_CACHE_BLOB,
				      &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_DB,
						 siglist_db,
						 &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_DBX,
						 siglist_dbx,
						 &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* only the trusted certificate is shown */
	device = FU_DEVICE(fu_uefi_boot_db_device_new(ctx));
	ret = fu_device_probe(device, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	children = fu_device_get_children(device);
	g_assert_cmpint(children->len, ==, 1);
	g_assert_cmpstr(fu_device_get_name(g_ptr_array_index(children, 0)), ==, "Trusted CA");
}

static void
fu_uefi_boot_db_revoked_same_key_func(void)
{
	gboolean ret;
	GPtrArray *children;
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(FuDevice) device = NULL;
	g_autoptr(FuFirmware) siglist_db = fu_efi_signature_list_new();
	g_autoptr(FuFirmware) siglist_dbx = fu_efi_signature_list_new();
	g_autoptr(FuFirmware) siglist_tmp = NULL;
	g_autoptr(FuFirmware) sig_db = NULL;
	g_autoptr(FuFirmware) sig_dbx = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GByteArray) buf_dbx = g_byte_array_new();
	g_autoptr(GBytes) blob_db = NULL;
	g_autoptr(GBytes) blob_dbx = NULL;
	g_autoptr(GError) error = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_CACHE | FU_CONTEXT_FLAG_DUMMY_EFIVARS |
				  FU_CONTEXT_FLAG_INHIBIT_VOLUME_MOUNT | FU_CONTEXT_FLAG_NO_QUIRKS);
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* the dbx has a different certificate with the same key, made by changing the last
	 * byte of the DER data, which is inside the signature */
	siglist_tmp = fu_uefi_boot_self_test_siglist_x509_new("O=Test,CN=Test Reissued CA 2011");
	blob_db = fu_firmware_write(siglist_tmp, &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob_db);
	fu_byte_array_append_bytes(buf_dbx, blob_db);
	buf_dbx->data[buf_dbx->len - 1] ^= 0xFF;
	blob_dbx = g_bytes_new(buf_dbx->data, buf_dbx->len);

	/* sanity check the key IDs match but the data does not */
	ret = fu_firmware_parse_bytes(siglist_db,
				      blob_db,
				      0x0,
				      FU_FIRMWARE_PARSE_FLAG_CACHE_BLOB,
				      &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_firmware_parse_bytes(siglist_dbx,
				      blob_dbx,
				      0x0,
				      FU_FIRMWARE_PARSE_FLAG_CACHE_BLOB,
				      &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	sig_db = fu_firmware_get_image_by_idx(siglist_db, 0, &error);
	g_assert_no_error(error);
	g_assert_nonnull(sig_db);
	sig_dbx = fu_firmware_get_image_by_idx(siglist_dbx, 0, &error);
	g_assert_no_error(error);
	g_assert_nonnull(sig_dbx);
	g_assert_cmpstr(fu_firmware_get_id(sig_db), ==, fu_firmware_get_id(sig_dbx));
	g_assert_false(g_bytes_equal(blob_db, blob_dbx));
	ret = fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_DB,
						 siglist_db,
						 &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_DBX,
						 siglist_dbx,
						 &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* the db certificate is not blocked */
	device = FU_DEVICE(fu_uefi_boot_db_device_new(ctx));
	ret = fu_device_probe(device, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	children = fu_device_get_children(device);
	g_assert_cmpint(children->len, ==, 1);
	g_assert_cmpstr(fu_device_get_name(g_ptr_array_index(children, 0)), ==, "Reissued CA");
}

static void
fu_uefi_boot_db_external_locked_func(void)
{
	g_autoptr(FuDevice) child = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	/* KEK is external, so db child should be locked */
	child = fu_uefi_boot_self_test_coldplug_child(FU_EFI_SECURE_BOOT_SIGLIST_KIND_KEK,
						      "O=Test,CN=Test UEFI CA 2023",
						      FU_TYPE_UEFI_BOOT_DB_DEVICE);
	g_assert_true(fu_device_has_problem(child, FWUPD_DEVICE_PROBLEM_FIRMWARE_LOCKED));
}

static void
fu_uefi_boot_db_external_not_locked_func(void)
{
	g_autoptr(FuDevice) child = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	/* KEK is NOT external, so db child should NOT be locked */
	child = fu_uefi_boot_self_test_coldplug_child(FU_EFI_SECURE_BOOT_SIGLIST_KIND_UNKNOWN,
						      "O=Test,CN=Test UEFI CA 2023",
						      FU_TYPE_UEFI_BOOT_DB_DEVICE);
	g_assert_false(fu_device_has_problem(child, FWUPD_DEVICE_PROBLEM_FIRMWARE_LOCKED));
}

static void
fu_uefi_boot_db_windows_ca_lower_priority_func(void)
{
	g_autoptr(FuDevice) child = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	/* without dual-boot and without UpdateWindowsCA → lower priority */
	child = fu_uefi_boot_self_test_coldplug_child(FU_EFI_SECURE_BOOT_SIGLIST_KIND_UNKNOWN,
						      FU_UEFI_BOOT_SELF_TEST_WINDOWS_PCA,
						      FU_TYPE_UEFI_BOOT_DB_DEVICE);
	g_assert_true(fu_device_has_problem(child, FWUPD_DEVICE_PROBLEM_LOWER_PRIORITY));
}

static void
fu_uefi_boot_db_windows_ca_dual_boot_func(void)
{
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(FuDevice) child = NULL;
	g_autoptr(FuPlugin) plugin = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	/* with dual-boot Windows → NOT lower priority */
	ctx = fu_uefi_boot_self_test_coldplug_context_new(FU_EFI_SECURE_BOOT_SIGLIST_KIND_UNKNOWN,
							  FU_UEFI_BOOT_SELF_TEST_WINDOWS_PCA);
	fu_context_add_flag(ctx, FU_CONTEXT_FLAG_DUAL_BOOT_WINDOWS);
	plugin = fu_plugin_new_from_gtype(fu_uefi_boot_plugin_get_type(), ctx);
	fu_plugin_runner_init(plugin);
	fwupd_plugin_add_flag(FWUPD_PLUGIN(plugin), FWUPD_PLUGIN_FLAG_TEST_ONLY);
	child = fu_uefi_boot_self_test_coldplug(plugin, FU_TYPE_UEFI_BOOT_DB_DEVICE);
	g_assert_false(fu_device_has_problem(child, FWUPD_DEVICE_PROBLEM_LOWER_PRIORITY));
}

static void
fu_uefi_boot_db_windows_ca_config_override_func(void)
{
	gboolean ret;
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(FuDevice) child = NULL;
	g_autoptr(FuPlugin) plugin = NULL;
	g_autoptr(GError) error = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	/* with UpdateWindowsCA=true → NOT lower priority */
	ctx = fu_uefi_boot_self_test_coldplug_context_new(FU_EFI_SECURE_BOOT_SIGLIST_KIND_UNKNOWN,
							  FU_UEFI_BOOT_SELF_TEST_WINDOWS_PCA);
	plugin = fu_plugin_new_from_gtype(fu_uefi_boot_plugin_get_type(), ctx);
	fu_plugin_runner_init(plugin);
	fwupd_plugin_add_flag(FWUPD_PLUGIN(plugin), FWUPD_PLUGIN_FLAG_TEST_ONLY);
	ret = fu_plugin_runner_modify_config(plugin, "UpdateWindowsCA", "true", &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	child = fu_uefi_boot_self_test_coldplug(plugin, FU_TYPE_UEFI_BOOT_DB_DEVICE);
	g_assert_false(fu_device_has_problem(child, FWUPD_DEVICE_PROBLEM_LOWER_PRIORITY));
}

static void
fu_uefi_boot_db_modify_config_func(void)
{
	gboolean ret;
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(FuPlugin) plugin = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GError) error = NULL;

	ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_CACHE | FU_CONTEXT_FLAG_DUMMY_EFIVARS |
				  FU_CONTEXT_FLAG_INHIBIT_VOLUME_MOUNT | FU_CONTEXT_FLAG_NO_QUIRKS);
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	plugin = fu_plugin_new_from_gtype(fu_uefi_boot_plugin_get_type(), ctx);
	fu_plugin_runner_init(plugin);
	fwupd_plugin_add_flag(FWUPD_PLUGIN(plugin), FWUPD_PLUGIN_FLAG_TEST_ONLY);

	/* invalid key */
	ret = fu_plugin_runner_modify_config(plugin, "NotAKey", "value", &error);
	g_assert_false(ret);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
}

static void
fu_uefi_boot_db_self_test_check_production(FuDevice *device, /* nocheck:name */
					   FwupdSecurityAttrResult result)
{
	g_autoptr(FuSecurityAttr) attr = NULL;
	g_autoptr(FuSecurityAttrs) attrs = fu_security_attrs_new();
	g_autoptr(GError) error = NULL;

	fu_device_add_security_attrs(device, attrs);
	attr = fu_security_attrs_get_by_appstream_id(attrs,
						     FWUPD_SECURITY_ATTR_ID_UEFI_DB_PRODUCTION,
						     &error);
	g_assert_no_error(error);
	g_assert_nonnull(attr);
	g_assert_cmpint(fu_security_attr_get_result(attr), ==, result);
	g_assert_cmpint(fu_security_attr_has_flag(attr, FWUPD_SECURITY_ATTR_FLAG_SUCCESS),
			==,
			result == FWUPD_SECURITY_ATTR_RESULT_VALID);
}

static void
fu_uefi_boot_db_security_attr_production_test_cert_func(void)
{
	gboolean ret;
	GPtrArray *children;
	gboolean seen_insecure_platform = FALSE;
	g_autofree gchar *quirks_dir =
	    g_test_build_filename(G_TEST_DIST, "tests", "quirks.d", NULL);
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(FuDevice) device = NULL;
	g_autoptr(FuFirmware) siglist = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GError) error = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	/* build a db with the default MakeCert.exe test key name */
	ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_CACHE | FU_CONTEXT_FLAG_DUMMY_EFIVARS |
				  FU_CONTEXT_FLAG_INHIBIT_VOLUME_MOUNT);
	fu_context_set_path(ctx, FU_PATH_KIND_DATADIR_QUIRKS, quirks_dir);
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	siglist = fu_uefi_boot_self_test_siglist_x509_new("O=Test,CN=Joe's-Software-Emporium");
	ret = fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_DB,
						 siglist,
						 &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* probe should create a child with the insecure-platform problem from the quirk */
	device = FU_DEVICE(fu_uefi_boot_db_device_new(ctx));
	fu_device_set_plugin(device, "uefi_boot");
	ret = fu_device_probe(device, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	children = fu_device_get_children(device);
	g_assert_cmpint(children->len, >, 0);
	for (guint i = 0; i < children->len; i++) {
		FuDevice *child = g_ptr_array_index(children, i);
		if (fu_device_has_problem(child, FWUPD_DEVICE_PROBLEM_INSECURE_PLATFORM)) {
			seen_insecure_platform = TRUE;
			break;
		}
	}
	g_assert_true(seen_insecure_platform);

	/* the production attr should be not-valid as a test key is enrolled */
	fu_uefi_boot_db_self_test_check_production(device, FWUPD_SECURITY_ATTR_RESULT_NOT_VALID);
}

static void
fu_uefi_boot_db_security_attr_production_func(void)
{
	g_autoptr(FuContext) ctx =
	    fu_context_new_full(FU_CONTEXT_FLAG_NO_QUIRKS | FU_CONTEXT_FLAG_INHIBIT_VOLUME_MOUNT);
	g_autoptr(FuDevice) device = FU_DEVICE(fu_uefi_boot_db_device_new(ctx));
	g_autoptr(FuDevice) device_child = fu_device_new(ctx);

	/* create a db device with a child that has no test key */
	fu_device_set_id(device, "db");
	fu_device_set_plugin(device, "uefi_boot");
	fu_device_set_id(device_child, "db-child");
	fu_device_add_child(device, device_child);

	/* the production attr should exist and be valid */
	fu_uefi_boot_db_self_test_check_production(device, FWUPD_SECURITY_ATTR_RESULT_VALID);
}

static void
fu_uefi_boot_dbx_version_func(void)
{
	gboolean ret;
	const gchar *csums[] = {
	    "96275dfd6282a522b011177ee049296952ac794832091f937fbbf92869028629", /* 20260402 */
	    "e14c88dc48339c0555686849a4e3f8986d558e65c4fc863a1a4f1d40478bd47c", /* 20250902 */
	};
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(FuDevice) device = NULL;
	g_autoptr(FuEfiX509Signature) sig_kek = fu_efi_x509_signature_new();
	g_autoptr(FuFirmware) siglist_dbx = fu_efi_signature_list_new();
	g_autoptr(FuFirmware) siglist_kek = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GError) error = NULL;

#ifndef HAVE_GNUTLS
	/* not possible to generate a certificate */
	g_test_skip("requires GnuTLS");
	return;
#endif

	ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_CACHE | FU_CONTEXT_FLAG_DUMMY_EFIVARS |
				  FU_CONTEXT_FLAG_INHIBIT_VOLUME_MOUNT);
	fu_context_set_path(ctx, FU_PATH_KIND_DATADIR_QUIRKS, g_test_get_dir(G_TEST_DIST));
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* create a plausible KEK */
	fu_efi_x509_signature_set_issuer(sig_kek, "C=UK,O=fwupd,CN=fwupd root CA 2012");
	fu_efi_x509_signature_set_subject(sig_kek,
					  "C=UK,O=Hughski Ltd.,CN=Hughski Ltd. KEK CA 2012");
	siglist_kek = fu_efi_signature_list_new();
	ret = fu_firmware_add_image(siglist_kek, FU_FIRMWARE(sig_kek), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_KEK,
						 siglist_kek,
						 &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* create a plausible dbx */
	for (guint i = 0; i < G_N_ELEMENTS(csums); i++) {
		g_autoptr(FuEfiSignature) sig = fu_efi_signature_new(FU_EFI_SIGNATURE_KIND_SHA256);
		g_autoptr(GBytes) csum = NULL;

		csum = fu_bytes_from_string(csums[i], &error);
		g_assert_no_error(error);
		g_assert_nonnull(csum);
		fu_efi_signature_set_owner(sig, FU_EFI_SIGNATURE_GUID_MICROSOFT);
		fu_firmware_set_bytes(FU_FIRMWARE(sig), csum);
		fu_firmware_add_image(siglist_dbx, FU_FIRMWARE(sig), NULL);
	}
	ret = fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_DBX,
						 siglist_dbx,
						 &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* detect version number */
	device = FU_DEVICE(fu_uefi_boot_dbx_device_new(ctx));
	ret = fu_device_probe(device, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpstr(fu_device_get_version(device), ==, "20260402");
}

static void
fu_uefi_boot_dbx_zero_func(void)
{
	gboolean ret;
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(FuDevice) device = NULL;
	g_autoptr(FuEfiSignature) sig = fu_efi_signature_new(FU_EFI_SIGNATURE_KIND_SHA256);
	g_autoptr(FuFirmware) siglist = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GBytes) csum = NULL;
	g_autoptr(GError) error = NULL;

	ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_CACHE | FU_CONTEXT_FLAG_DUMMY_EFIVARS |
				  FU_CONTEXT_FLAG_INHIBIT_VOLUME_MOUNT | FU_CONTEXT_FLAG_NO_QUIRKS);
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	device = FU_DEVICE(fu_uefi_boot_dbx_device_new(ctx));

	/* zero hash = empty */
	csum =
	    fu_bytes_from_string("0000000000000000000000000000000000000000000000000000000000000000",
				 &error);
	g_assert_no_error(error);
	g_assert_nonnull(csum);
	fu_firmware_set_bytes(FU_FIRMWARE(sig), csum);
	fu_efi_signature_set_owner(sig, FU_EFI_SIGNATURE_GUID_ZERO);
	siglist = fu_efi_signature_list_new();
	ret = fu_firmware_add_image(siglist, FU_FIRMWARE(sig), &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* create a plausible KEK and an "empty" dbx */
	ret = fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_KEK,
						 siglist,
						 &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_DBX,
						 siglist,
						 &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* detect version number */
	ret = fu_device_probe(device, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpint(fu_device_get_version_raw(device), ==, 0);
	g_assert_cmpstr(fu_device_get_version(device), ==, "0");
}

static void
fu_uefi_boot_dbx_image_func(void)
{
	struct {
		const gchar *basename;
		const gchar *checksum;
	} map[] = {
	    {"bootmgr.efi", "fd26aad248cc1e21e0c6b453212b2b309f7e221047bf22500ed0f8ce30bd1610"},
	    {"fwupdx64-2.efi", "6e0f01e7018c90a1e3d24908956fbeffd29a620c6c5f3ffa3feb2f2802ed4448"},
	};
	for (guint i = 0; i < G_N_ELEMENTS(map); i++) {
		gboolean ret;
		g_autofree gchar *csum = NULL;
		g_autofree gchar *fn = NULL;
		g_autoptr(FuFirmware) firmware = fu_pefile_firmware_new();
		g_autoptr(GError) error = NULL;
		g_autoptr(GFile) file = NULL;

		fn = g_test_build_filename(G_TEST_DIST, "tests", map[i].basename, NULL);
		file = g_file_new_for_path(fn);
		if (!g_file_query_exists(file, NULL)) {
			g_autofree gchar *msg =
			    g_strdup_printf("failed to find file %s", map[i].basename);
			g_test_skip(msg);
			return;
		}
		ret = fu_firmware_parse_file(firmware, file, FU_FIRMWARE_PARSE_FLAG_NONE, &error);
		if (!ret)
			g_prefix_error(&error, "%s: ", map[i].basename);
		g_assert_no_error(error);
		g_assert_true(ret);

		csum = fu_firmware_get_checksum(firmware, G_CHECKSUM_SHA256, &error);
		g_assert_no_error(error);
		g_assert_nonnull(csum);
		g_assert_cmpstr(csum, ==, map[i].checksum);
	}
}

static void
fu_uefi_boot_dbx_not_present_func(void)
{
	gboolean ret;
	g_autofree gchar *fn = NULL;
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(FuDevice) device = NULL;
	g_autoptr(FuFirmware) siglist = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GError) error = NULL;

	ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_CACHE | FU_CONTEXT_FLAG_DUMMY_EFIVARS |
				  FU_CONTEXT_FLAG_INHIBIT_VOLUME_MOUNT | FU_CONTEXT_FLAG_NO_QUIRKS);
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	device = FU_DEVICE(fu_uefi_boot_dbx_device_new(ctx));

	/* create a KEK with Microsoft's signature */
	fn = g_test_build_filename(G_TEST_DIST, "tests", "efi-signature-list.builder.json", NULL);
	siglist = fu_firmware_new_from_filename(fn, &error);
	g_assert_no_error(error);
	g_assert_nonnull(siglist);
	ret = fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_KEK,
						 siglist,
						 &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_device_probe(device, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
}

static void
fu_uefi_boot_dbx_prepare_firmware_func(void)
{
	gboolean ret;
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(FuDevice) device = NULL;
	g_autoptr(FuEfiSignature) sig = fu_efi_signature_new(FU_EFI_SIGNATURE_KIND_SHA256);
	g_autoptr(FuFirmware) auth2 = g_object_new(FU_TYPE_EFI_VARIABLE_AUTHENTICATION2, NULL);
	g_autoptr(FuFirmware) firmware = NULL;
	g_autoptr(FuInputStream) stream = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GPtrArray) imgs = NULL;
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GBytes) blob_out = NULL;
	g_autoptr(GBytes) csum = NULL;
	g_autoptr(GError) error = NULL;

	ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_CACHE | FU_CONTEXT_FLAG_DUMMY_EFIVARS |
				  FU_CONTEXT_FLAG_INHIBIT_VOLUME_MOUNT | FU_CONTEXT_FLAG_NO_QUIRKS);
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	device = FU_DEVICE(fu_uefi_boot_dbx_device_new(ctx));

	/* build a plausible signed dbx update */
	csum =
	    fu_bytes_from_string("418ad44c79e3fddd6a0574b24fcf0fb8fee4b3ff2be635d21a5c0852bdea635c",
				 &error);
	g_assert_no_error(error);
	g_assert_nonnull(csum);
	fu_firmware_set_bytes(FU_FIRMWARE(sig), csum);
	fu_firmware_add_image(auth2, FU_FIRMWARE(sig), NULL);
	blob = fu_firmware_write(auth2, &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob);

	/* parse it back through the device */
	stream = FWUPD_INPUT_STREAM(fwupd_memory_input_stream_new_from_bytes(blob));
	firmware = fu_device_prepare_firmware(device,
					      stream,
					      progress,
					      FU_FIRMWARE_PARSE_FLAG_CACHE_STREAM,
					      &error);
	g_assert_no_error(error);
	g_assert_nonnull(firmware);

	/* the concrete type has to survive, so that other plugins can introspect the
	 * payload -- see fu_snapd_uefi_plugin_composite_peek_firmware() */
	g_assert_true(FU_IS_EFI_VARIABLE_AUTHENTICATION2(firmware));
	imgs = fu_firmware_get_images(firmware);
	g_assert_cmpint(imgs->len, ==, 1);

	/* ...and the payload has to be byte-identical, as it is written verbatim into the
	 * efivar by fu_uefi_boot_dbx_device_write_firmware() */
	blob_out = fu_firmware_get_bytes(firmware, &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob_out);
	g_assert_true(g_bytes_equal(blob, blob_out));
}

static void
fu_uefi_boot_dbx_validate_filename_func(void)
{
	gboolean ret;
	g_autofree gchar *checksum = NULL;
	g_autofree gchar *fn_pe = NULL;
	g_autofree gchar *fn_json = NULL;
	g_autoptr(FuContext) ctx = fu_context_new_full(FU_CONTEXT_FLAG_INHIBIT_VOLUME_MOUNT);
	g_autoptr(FuEfiSignature) sig = fu_efi_signature_new(FU_EFI_SIGNATURE_KIND_SHA256);
	g_autoptr(FuFirmware) pefile = NULL;
	g_autoptr(FuFirmware) pefile_tmp = fu_pefile_firmware_new();
	g_autoptr(FuFirmware) siglist = fu_efi_signature_list_new();
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GBytes) blob_pe = NULL;
	g_autoptr(GBytes) csum = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GFile) file_pe = NULL;

	/* so FuPefileFirmware et al. can be resolved from the builder JSON */
	fu_context_add_firmware_gtypes(ctx);

	/* build a plausible PE file using a builder.json */
	fn_json = g_test_build_filename(G_TEST_DIST, "tests", "pefile.builder.json", NULL);
	pefile = fu_firmware_new_from_filename(fn_json, &error);
	g_assert_no_error(error);
	g_assert_nonnull(pefile);
	blob_pe = fu_firmware_write(pefile, &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob_pe);

	/* save it to disk so it can be re-parsed as an on-ESP binary */
	tmpdir = fu_temporary_directory_new("uefi-boot-dbx", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);
	fn_pe = fu_temporary_directory_build(tmpdir, "bootx64.efi", NULL);
	ret = fu_bytes_set_contents(fn_pe, blob_pe, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* get the Authenticode checksum of the written PE file */
	file_pe = g_file_new_for_path(fn_pe);
	ret = fu_firmware_parse_file(pefile_tmp, file_pe, FU_FIRMWARE_PARSE_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	checksum = fu_firmware_get_checksum(pefile_tmp, G_CHECKSUM_SHA256, &error);
	g_assert_no_error(error);
	g_assert_nonnull(checksum);

	/* a dbx that does not contain the checksum validates fine */
	ret = fu_uefi_boot_signature_list_validate_filename(ctx,
							    FU_EFI_SIGNATURE_LIST(siglist),
							    fn_pe,
							    FU_FIRMWARE_PARSE_FLAG_NONE,
							    &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* add the Authenticode checksum of the PE file into the installed dbx */
	csum = fu_bytes_from_string(checksum, &error);
	g_assert_no_error(error);
	g_assert_nonnull(csum);
	fu_efi_signature_set_owner(sig, FU_EFI_SIGNATURE_GUID_MICROSOFT);
	fu_firmware_set_bytes(FU_FIRMWARE(sig), csum);
	fu_firmware_add_image(siglist, FU_FIRMWARE(sig), NULL);

	/* now the checksum is present in the dbx, validation must fail */
	ret = fu_uefi_boot_signature_list_validate_filename(ctx,
							    FU_EFI_SIGNATURE_LIST(siglist),
							    fn_pe,
							    FU_FIRMWARE_PARSE_FLAG_NONE,
							    &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NEEDS_USER_ACTION);
	g_assert_false(ret);
	g_clear_error(&error);

	/* a file that is not a PE file is silently ignored */
	ret = fu_uefi_boot_signature_list_validate_filename(ctx,
							    FU_EFI_SIGNATURE_LIST(siglist),
							    fn_json,
							    FU_FIRMWARE_PARSE_FLAG_NONE,
							    &error);
	g_assert_no_error(error);
	g_assert_true(ret);
}

#define FU_UEFI_BOOT_SELF_TEST_SVN_OWNER "9d132b6c-59d5-4388-ab1c-185cfcb2eb92"
#define FU_UEFI_BOOT_SELF_TEST_SVN_GUID	 "9d132b61-59d5-4388-ab1c-185c3cb2eb92"

/* an SVN is a fake SHA256 hash, which is parsed back into a FU_EFI_SIGNATURE_KIND_SVN */
static FuEfiSignature *
fu_uefi_boot_self_test_svn_signature_new(guint16 major, guint16 minor)
{
	gboolean ret;
	fwupd_guid_t guid = {0x0};
	g_autoptr(FuEfiSignature) sig = fu_efi_signature_new(FU_EFI_SIGNATURE_KIND_SHA256);
	g_autoptr(FuStructEfiSignatureSvn) st = fu_struct_efi_signature_svn_new();
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GError) error = NULL;

	ret = fwupd_guid_from_string(FU_UEFI_BOOT_SELF_TEST_SVN_GUID,
				     &guid,
				     FWUPD_GUID_FLAG_MIXED_ENDIAN,
				     &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	fu_struct_efi_signature_svn_set_guid(st, &guid);
	fu_struct_efi_signature_svn_set_major(st, major);
	fu_struct_efi_signature_svn_set_minor(st, minor);
	blob = fu_struct_efi_signature_svn_to_bytes(st);
	fu_efi_signature_set_owner(sig, FU_UEFI_BOOT_SELF_TEST_SVN_OWNER);
	fu_firmware_set_bytes(FU_FIRMWARE(sig), blob);
	return g_steal_pointer(&sig);
}

/* sets up a KEK with two X.509 certificates, a db with an X.509 certificate and a hash, and a dbx
 * with an SVN and a hash */
static FuContext *
fu_uefi_boot_self_test_svn_context_new(const gchar *db_subject, guint16 major, guint16 minor)
{
	gboolean ret;
	guint8 buf[32] = {0x0};
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(FuEfiSignature) sig_db_hash = fu_efi_signature_new(FU_EFI_SIGNATURE_KIND_SHA256);
	g_autoptr(FuEfiSignature) sig_svn = fu_uefi_boot_self_test_svn_signature_new(major, minor);
	g_autoptr(FuEfiSignature) sig_dbx_hash = fu_efi_signature_new(FU_EFI_SIGNATURE_KIND_SHA256);
	g_autoptr(FuEfiX509Signature) sig_kek = fu_efi_x509_signature_new();
	g_autoptr(FuFirmware) siglist_db = NULL;
	g_autoptr(FuFirmware) siglist_dbx = fu_efi_signature_list_new();
	g_autoptr(FuFirmware) siglist_kek = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GBytes) csum_db = NULL;
	g_autoptr(GBytes) csum_dbx = NULL;
	g_autoptr(GError) error = NULL;

	ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_CACHE | FU_CONTEXT_FLAG_DUMMY_EFIVARS);
	fu_context_set_path(ctx, FU_PATH_KIND_DATADIR_QUIRKS, g_test_get_dir(G_TEST_DIST));
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* the KEK has two certificates, either of which can sign the dbx update */
	siglist_kek = fu_uefi_boot_self_test_siglist_x509_new("O=Test,CN=Test KEK CA 2011");
	fu_efi_x509_signature_set_subject(sig_kek, "O=Test,CN=Test KEK CA 2023");
	ret = fu_firmware_add_image(siglist_kek, FU_FIRMWARE(sig_kek), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_KEK,
						 siglist_kek,
						 &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* the db has a certificate and also a hash, which has no subject vendor */
	siglist_db = fu_uefi_boot_self_test_siglist_x509_new(db_subject);
	buf[0] = 0xAA;
	csum_db = g_bytes_new(buf, sizeof(buf));
	fu_firmware_set_bytes(FU_FIRMWARE(sig_db_hash), csum_db);
	ret = fu_firmware_add_image(siglist_db, FU_FIRMWARE(sig_db_hash), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_DB,
						 siglist_db,
						 &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* the dbx has a normal revoked hash and the SVN */
	buf[0] = 0xBB;
	csum_dbx = g_bytes_new(buf, sizeof(buf));
	fu_efi_signature_set_owner(sig_dbx_hash, FU_EFI_SIGNATURE_GUID_MICROSOFT);
	fu_firmware_set_bytes(FU_FIRMWARE(sig_dbx_hash), csum_dbx);
	ret = fu_firmware_add_image(siglist_dbx, FU_FIRMWARE(sig_dbx_hash), &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	ret = fu_firmware_add_image(siglist_dbx, FU_FIRMWARE(sig_svn), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_DBX,
						 siglist_dbx,
						 &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	return g_steal_pointer(&ctx);
}

static void
fu_uefi_boot_dbx_svn_version_func(void)
{
	struct {
		guint16 major;
		guint64 version_raw;
		const gchar *version;
		const gchar *checksum;
	} map[] = {
	    {9,
	     20260630,
	     "20260630",
	     "01612b139dd5598843ab1c185c3cb2eb92000009000000000000000000000000"},
	    {12,
	     20261020,
	     "20261020",
	     "01612b139dd5598843ab1c185c3cb2eb9200000c000000000000000000000000"},
	};

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	/* these SVNs are listed in the quirk file */
	for (guint i = 0; i < G_N_ELEMENTS(map); i++) {
		gboolean ret;
		g_autoptr(FuContext) ctx = NULL;
		g_autoptr(FuDevice) device = NULL;
		g_autoptr(GError) error = NULL;

		ctx = fu_uefi_boot_self_test_svn_context_new(
		    "O=Microsoft Corporation,CN=Microsoft UEFI CA 2023",
		    map[i].major,
		    0);
		device = fu_uefi_boot_dbx_svn_new(ctx);
		ret = fu_device_probe(device, &error);
		g_assert_no_error(error);
		g_assert_true(ret);
		g_assert_cmpint(fu_device_get_version_raw(device), ==, map[i].version_raw);
		g_assert_cmpstr(fu_device_get_version(device), ==, map[i].version);

		/* the installed SVN entry is used as the device checksum for the metadata */
		g_assert_true(fu_device_has_checksum(device, map[i].checksum));
	}
}

static void
fu_uefi_boot_dbx_svn_instance_ids_func(void)
{
	gboolean ret;
	struct {
		FuEfiSecureBootSiglistKind kind;
		guint certs;
		gboolean found;
	} map[] = {
	    {FU_EFI_SECURE_BOOT_SIGLIST_KIND_KEK, 2, TRUE},
	    {FU_EFI_SECURE_BOOT_SIGLIST_KIND_DB, 1, FALSE},
	};
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(FuDevice) device = NULL;
	g_autoptr(GError) error = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	ctx = fu_uefi_boot_self_test_svn_context_new(
	    "O=Microsoft Corporation,CN=Microsoft UEFI CA 2023",
	    9,
	    0);
	device = fu_uefi_boot_dbx_svn_new(ctx);
	ret = fu_device_probe(device, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* each KEK certificate is used for a GUID, but the db certificate is not */
	for (guint i = 0; i < G_N_ELEMENTS(map); i++) {
		guint certs = 0;
		g_autoptr(FuFirmware) siglist = NULL;
		g_autoptr(GPtrArray) sigs = NULL;

		siglist = fu_efivars_get_secure_boot_siglist(fu_context_get_efivars(ctx),
							     map[i].kind,
							     &error);
		g_assert_no_error(error);
		g_assert_nonnull(siglist);
		sigs = fu_firmware_get_images(siglist);
		for (guint j = 0; j < sigs->len; j++) {
			FuFirmware *sig = g_ptr_array_index(sigs, j);
			g_autofree gchar *checksum = NULL;
			g_autofree gchar *instance_id = NULL;
			g_autofree gchar *instance_id_tmp = NULL;

			if (!FU_IS_EFI_X509_SIGNATURE(sig))
				continue;
			checksum = fu_firmware_get_checksum(sig, G_CHECKSUM_SHA256, &error);
			g_assert_no_error(error);
			g_assert_nonnull(checksum);
			instance_id_tmp = g_strdup_printf("UEFI\\CRT_%s&ARCH_%s&TYPE_SVN",
							  checksum,
							  fu_uefi_boot_get_efi_arch());
			instance_id = g_utf8_strup(instance_id_tmp, -1);
			g_assert_cmpint(fu_device_has_instance_id(device,
								  instance_id,
								  FU_DEVICE_INSTANCE_FLAG_VISIBLE),
					==,
					map[i].found);
			certs++;
		}
		g_assert_cmpint(certs, ==, map[i].certs);
	}
}

static void
fu_uefi_boot_dbx_svn_metadata_func(void)
{
	gboolean ret;
	GPtrArray *checksums;
	g_autofree gchar *xml_tmp = NULL;
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(FuDevice) device = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) rels = NULL;
	g_autoptr(XbSilo) silo = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	/* SVN 8.1 is not listed in the quirk file */
	ctx = fu_uefi_boot_self_test_svn_context_new(
	    "O=Microsoft Corporation,CN=Microsoft UEFI CA 2023",
	    8,
	    1);
	device = fu_uefi_boot_dbx_svn_new(ctx);
	ret = fu_device_probe(device, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpint(fu_device_get_version_raw(device), ==, 0);

	/* the installed SVN is the device checksum */
	checksums = fu_device_get_checksums(device);
	g_assert_cmpint(checksums->len, ==, 1);
	xml_tmp = g_strdup_printf("<components>"
				  "  <component>"
				  "    <releases>"
				  "      <release version=\"20990101\"/>"
				  "      <release version=\"20270101\">"
				  "        <checksum target=\"device\">%s</checksum>"
				  "      </release>"
				  "    </releases>"
				  "  </component>"
				  "</components>",
				  (const gchar *)g_ptr_array_index(checksums, 0));
	silo = xb_silo_new_from_xml(xml_tmp, &error);
	g_assert_no_error(error);
	g_assert_nonnull(silo);
	rels = xb_silo_query(silo, "components/component/releases/release", 0, &error);
	g_assert_no_error(error);
	g_assert_nonnull(rels);
	g_assert_cmpint(rels->len, ==, 2);

	/* an offered release must not set the installed version */
	fu_device_ensure_from_release(device, g_ptr_array_index(rels, 0));
	g_assert_cmpint(fu_device_get_version_raw(device), ==, 0);

	/* the release matching the installed SVN does */
	fu_device_ensure_from_release(device, g_ptr_array_index(rels, 1));
	g_assert_cmpint(fu_device_get_version_raw(device), ==, 20270101);
}

static void
fu_uefi_boot_dbx_svn_unknown_func(void)
{
	gboolean ret;
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(FuDevice) device = NULL;
	g_autoptr(GError) error = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	/* SVN 8.1 is not listed in the quirk file */
	ctx = fu_uefi_boot_self_test_svn_context_new(
	    "O=Microsoft Corporation,CN=Microsoft UEFI CA 2023",
	    8,
	    1);
	device = fu_uefi_boot_dbx_svn_new(ctx);
	ret = fu_device_probe(device, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpint(fu_device_get_version_raw(device), ==, 0);
}

static void
fu_uefi_boot_dbx_svn_not_microsoft_func(void)
{
	gboolean ret;
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(FuDevice) device = NULL;
	g_autoptr(GError) error = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	/* SVNs only make sense when using the Microsoft CA */
	ctx = fu_uefi_boot_self_test_svn_context_new("O=Test,CN=Test UEFI CA 2023", 9, 0);
	device = fu_uefi_boot_dbx_svn_new(ctx);
	ret = fu_device_probe(device, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
	g_assert_false(ret);
}

static void
fu_uefi_boot_dbx_svn_child_func(void)
{
	struct {
		const gchar *db_subject;
		guint children;
	} map[] = {
	    {"O=Microsoft Corporation,CN=Microsoft UEFI CA 2023", 1},
	    {"O=Test,CN=Test UEFI CA 2023", 0},
	};

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	/* the dbx device only gets an SVN child when there is a Microsoft db certificate */
	for (guint i = 0; i < G_N_ELEMENTS(map); i++) {
		gboolean ret;
		GPtrArray *children;
		g_autoptr(FuContext) ctx = NULL;
		g_autoptr(FuDevice) device = NULL;
		g_autoptr(GError) error = NULL;

		ctx = fu_uefi_boot_self_test_svn_context_new(map[i].db_subject, 9, 0);
		device = FU_DEVICE(fu_uefi_boot_dbx_device_new(ctx));
		ret = fu_device_probe(device, &error);
		g_assert_no_error(error);
		g_assert_true(ret);
		children = fu_device_get_children(device);
		g_assert_cmpint(children->len, ==, map[i].children);
		if (map[i].children > 0) {
			FuDevice *child = g_ptr_array_index(children, 0);
			g_assert_true(FU_IS_UEFI_BOOT_DBX_SVN(child));
			g_assert_cmpstr(fu_device_get_version(child), ==, "20260630");
		}
	}
}

/* the 2011 CA is marked as revocable in a quirk file generated at runtime */
#define FU_UEFI_BOOT_SELF_TEST_CA2011 "O=Test,CN=Test Revocable CA 2011"
#define FU_UEFI_BOOT_SELF_TEST_CA2023 "O=Test,CN=Test Revocable CA 2023"

/* a self-signed certificate, with a new key each time */
static GBytes *
fu_uefi_boot_self_test_x509_der_new(const gchar *subject)
{
	g_autoptr(FuX509Certificate) crt = fu_x509_certificate_new();
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GError) error = NULL;

	fu_x509_certificate_set_subject(crt, subject);
	blob = fu_firmware_write(FU_FIRMWARE(crt), &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob);
	return g_steal_pointer(&blob);
}

/* the key ID as used in the instance IDs */
static gchar *
fu_uefi_boot_self_test_x509_der_get_id(GBytes *blob)
{
	gboolean ret;
	g_autoptr(FuX509Certificate) crt = fu_x509_certificate_new();
	g_autoptr(GError) error = NULL;

	ret = fu_firmware_parse_bytes(FU_FIRMWARE(crt),
				      blob,
				      0x0,
				      FU_FIRMWARE_PARSE_FLAG_NONE,
				      &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	return g_utf8_strup(fu_firmware_get_id(FU_FIRMWARE(crt)), -1);
}

/* a raw signature, so that the DER data is written verbatim rather than regenerated */
static FuEfiSignature *
fu_uefi_boot_self_test_x509_raw_new(GBytes *blob)
{
	g_autoptr(FuEfiSignature) sig = fu_efi_signature_new(FU_EFI_SIGNATURE_KIND_X509);
	fu_efi_signature_set_owner(sig, FU_EFI_SIGNATURE_GUID_MICROSOFT);
	fu_firmware_set_bytes(FU_FIRMWARE(sig), blob);
	return g_steal_pointer(&sig);
}

static void
fu_uefi_boot_self_test_siglist_add_raw(FuFirmware *siglist, GBytes *blob)
{
	gboolean ret;
	g_autoptr(FuEfiSignature) sig = fu_uefi_boot_self_test_x509_raw_new(blob);
	g_autoptr(GError) error = NULL;
	ret = fu_firmware_add_image(siglist, FU_FIRMWARE(sig), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
}

typedef enum {
	FU_UEFI_BOOT_SELF_TEST_CRT_FLAG_NONE = 0,
	FU_UEFI_BOOT_SELF_TEST_CRT_FLAG_DB_CA2011 = 1 << 0,
	FU_UEFI_BOOT_SELF_TEST_CRT_FLAG_DB_CA2023 = 1 << 1,
	FU_UEFI_BOOT_SELF_TEST_CRT_FLAG_DBX_CA2011 = 1 << 2,
} FuUefiBootSelfTestCrtFlags;

/* sets up the quirks, PK, KEK, db and dbx for the certificate revocation tests */
static FuContext *
fu_uefi_boot_self_test_crt_context_new(GBytes *ca2011,
				       GBytes *ca2023,
				       FuUefiBootSelfTestCrtFlags flags)
{
	gboolean ret;
	guint8 buf[32] = {0x0};
	g_autofree gchar *ca2011_id = fu_uefi_boot_self_test_x509_der_get_id(ca2011);
	g_autofree gchar *quirk = NULL;
	g_autofree gchar *quirk_fn = NULL;
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(FuEfiSignature) sig_dbx = fu_efi_signature_new(FU_EFI_SIGNATURE_KIND_SHA256);
	g_autoptr(FuFirmware) siglist_db = fu_efi_signature_list_new();
	g_autoptr(FuFirmware) siglist_dbx = fu_efi_signature_list_new();
	g_autoptr(FuFirmware) siglist_kek = NULL;
	g_autoptr(FuFirmware) siglist_pk = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GBytes) csum = g_bytes_new(buf, sizeof(buf));
	g_autoptr(GError) error = NULL;

	/* the key ID is different each time */
	tmpdir = fu_temporary_directory_new("uefi-boot-crt-quirks", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);
	quirk = g_strdup_printf("[UEFI\\CRT_%s&TYPE_REVOKE]\n"
				"Flags = revocable\n"
				"[UEFI\\CRT_%s&TYPE_REVOKE&STATE_REVOKED]\n"
				"VersionRaw = 20240409\n",
				ca2011_id,
				ca2011_id);
	quirk_fn = fu_temporary_directory_build(tmpdir, "uefi-boot-crt.quirk", NULL);
	ret = g_file_set_contents(quirk_fn, quirk, -1, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_CACHE | FU_CONTEXT_FLAG_DUMMY_EFIVARS);
	fu_context_set_path(ctx,
			    FU_PATH_KIND_DATADIR_QUIRKS,
			    fu_temporary_directory_get_path(tmpdir));
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* PK and KEK */
	siglist_pk = fu_uefi_boot_self_test_siglist_x509_new("O=Test,CN=Test PK");
	ret = fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_PK,
						 siglist_pk,
						 &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	siglist_kek = fu_uefi_boot_self_test_siglist_x509_new("O=Test,CN=Test KEK CA 2023");
	ret = fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_KEK,
						 siglist_kek,
						 &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* db */
	if (flags & FU_UEFI_BOOT_SELF_TEST_CRT_FLAG_DB_CA2011)
		fu_uefi_boot_self_test_siglist_add_raw(siglist_db, ca2011);
	if (flags & FU_UEFI_BOOT_SELF_TEST_CRT_FLAG_DB_CA2023)
		fu_uefi_boot_self_test_siglist_add_raw(siglist_db, ca2023);
	ret = fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_DB,
						 siglist_db,
						 &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* dbx, with the exact same certificate as the db */
	fu_efi_signature_set_owner(sig_dbx, FU_EFI_SIGNATURE_GUID_MICROSOFT);
	fu_firmware_set_bytes(FU_FIRMWARE(sig_dbx), csum);
	ret = fu_firmware_add_image(siglist_dbx, FU_FIRMWARE(sig_dbx), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	if (flags & FU_UEFI_BOOT_SELF_TEST_CRT_FLAG_DBX_CA2011)
		fu_uefi_boot_self_test_siglist_add_raw(siglist_dbx, ca2011);
	ret = fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_DBX,
						 siglist_dbx,
						 &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	return g_steal_pointer(&ctx);
}

/* returns the certificate revocation child, or NULL */
static FuDevice *
fu_uefi_boot_self_test_crt_child(FuDevice *device) /* nocheck:name */
{
	GPtrArray *children = fu_device_get_children(device);
	for (guint i = 0; i < children->len; i++) {
		FuDevice *child = g_ptr_array_index(children, i);
		if (FU_IS_UEFI_BOOT_DBX_CRT(child))
			return g_object_ref(child);
	}
	return NULL;
}

static FuDevice *
fu_uefi_boot_self_test_crt_probe(FuContext *ctx)
{
	gboolean ret;
	g_autoptr(FuDevice) device = FU_DEVICE(fu_uefi_boot_dbx_device_new(ctx));
	g_autoptr(GError) error = NULL;

	ret = fu_device_probe(device, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	return fu_uefi_boot_self_test_crt_child(device);
}

static void
fu_uefi_boot_dbx_crt_not_revoked_func(void)
{
	g_autofree gchar *ca2011_id = NULL;
	g_autofree gchar *instance_id = NULL;
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(FuDevice) child = NULL;
	g_autoptr(GBytes) ca2011 = NULL;
	g_autoptr(GBytes) ca2023 = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	ca2011 = fu_uefi_boot_self_test_x509_der_new(FU_UEFI_BOOT_SELF_TEST_CA2011);
	ca2023 = fu_uefi_boot_self_test_x509_der_new(FU_UEFI_BOOT_SELF_TEST_CA2023);
	ctx = fu_uefi_boot_self_test_crt_context_new(ca2011,
						     ca2023,
						     FU_UEFI_BOOT_SELF_TEST_CRT_FLAG_DB_CA2011 |
							 FU_UEFI_BOOT_SELF_TEST_CRT_FLAG_DB_CA2023);
	child = fu_uefi_boot_self_test_crt_probe(ctx);
	g_assert_nonnull(child);
	g_assert_cmpstr(fu_device_get_version(child), ==, "0");
	g_assert_cmpstr(fu_device_get_name(child), ==, "UEFI dbx (Revocable CA 2011)");
	g_assert_true(fu_device_has_private_flag(child, FU_UEFI_BOOT_DBX_CRT_FLAG_REVOCABLE));
	g_assert_false(fu_device_has_inhibit(child, "no-replacement"));
	ca2011_id = fu_uefi_boot_self_test_x509_der_get_id(ca2011);
	instance_id = g_strdup_printf("UEFI\\CRT_%s&TYPE_REVOKE", ca2011_id);
	g_assert_true(
	    fu_device_has_instance_id(child, instance_id, FU_DEVICE_INSTANCE_FLAG_QUIRKS));
}

static void
fu_uefi_boot_dbx_crt_revoked_func(void)
{
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(GBytes) ca2011 = NULL;
	g_autoptr(GBytes) ca2023 = NULL;
	g_autoptr(FuDevice) child = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	/* the version is from the quirk file */
	ca2011 = fu_uefi_boot_self_test_x509_der_new(FU_UEFI_BOOT_SELF_TEST_CA2011);
	ca2023 = fu_uefi_boot_self_test_x509_der_new(FU_UEFI_BOOT_SELF_TEST_CA2023);
	ctx = fu_uefi_boot_self_test_crt_context_new(
	    ca2011,
	    ca2023,
	    FU_UEFI_BOOT_SELF_TEST_CRT_FLAG_DB_CA2011 | FU_UEFI_BOOT_SELF_TEST_CRT_FLAG_DB_CA2023 |
		FU_UEFI_BOOT_SELF_TEST_CRT_FLAG_DBX_CA2011);
	child = fu_uefi_boot_self_test_crt_probe(ctx);
	g_assert_nonnull(child);
	g_assert_cmpstr(fu_device_get_version(child), ==, "20240409");
}

static void
fu_uefi_boot_dbx_crt_no_replacement_func(void)
{
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(GBytes) ca2011 = NULL;
	g_autoptr(GBytes) ca2023 = NULL;
	g_autoptr(FuDevice) child = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	/* no Test Revocable CA 2023 in the db */
	ca2011 = fu_uefi_boot_self_test_x509_der_new(FU_UEFI_BOOT_SELF_TEST_CA2011);
	ca2023 = fu_uefi_boot_self_test_x509_der_new(FU_UEFI_BOOT_SELF_TEST_CA2023);
	ctx = fu_uefi_boot_self_test_crt_context_new(ca2011,
						     ca2023,
						     FU_UEFI_BOOT_SELF_TEST_CRT_FLAG_DB_CA2011);
	child = fu_uefi_boot_self_test_crt_probe(ctx);
	g_assert_nonnull(child);
	g_assert_true(fu_device_has_inhibit(child, "no-replacement"));
}

static void
fu_uefi_boot_dbx_crt_not_revocable_func(void)
{
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(GBytes) ca2011 = NULL;
	g_autoptr(GBytes) ca2023 = NULL;
	g_autoptr(FuDevice) child = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	/* only Test Revocable CA 2023 in the db, which is not listed in the quirk file */
	ca2011 = fu_uefi_boot_self_test_x509_der_new(FU_UEFI_BOOT_SELF_TEST_CA2011);
	ca2023 = fu_uefi_boot_self_test_x509_der_new(FU_UEFI_BOOT_SELF_TEST_CA2023);
	ctx = fu_uefi_boot_self_test_crt_context_new(ca2011,
						     ca2023,
						     FU_UEFI_BOOT_SELF_TEST_CRT_FLAG_DB_CA2023);
	child = fu_uefi_boot_self_test_crt_probe(ctx);
	g_assert_null(child);
}

static void
fu_uefi_boot_dbx_crt_dbx_version_func(void)
{
	gboolean ret;
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(GBytes) ca2011 = NULL;
	g_autoptr(GBytes) ca2023 = NULL;
	g_autoptr(FuDevice) device = NULL;
	g_autoptr(GError) error = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	/* the revoked certificate is the last dbx entry, but must not change the dbx version */
	ca2011 = fu_uefi_boot_self_test_x509_der_new(FU_UEFI_BOOT_SELF_TEST_CA2011);
	ca2023 = fu_uefi_boot_self_test_x509_der_new(FU_UEFI_BOOT_SELF_TEST_CA2023);
	ctx = fu_uefi_boot_self_test_crt_context_new(
	    ca2011,
	    ca2023,
	    FU_UEFI_BOOT_SELF_TEST_CRT_FLAG_DB_CA2011 | FU_UEFI_BOOT_SELF_TEST_CRT_FLAG_DB_CA2023 |
		FU_UEFI_BOOT_SELF_TEST_CRT_FLAG_DBX_CA2011);
	device = FU_DEVICE(fu_uefi_boot_dbx_device_new(ctx));
	ret = fu_device_probe(device, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_true(fu_device_has_instance_id(
	    device,
	    "UEFI\\CSUM_0000000000000000000000000000000000000000000000000000000000000000",
	    FU_DEVICE_INSTANCE_FLAG_QUIRKS));
	g_assert_cmpint(fu_device_get_checksums(device)->len, ==, 1);
}

static void
fu_uefi_boot_dbx_crt_config_func(void)
{
	gboolean ret;
	GPtrArray *devices;
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(GBytes) ca2011 = NULL;
	g_autoptr(GBytes) ca2023 = NULL;
	g_autoptr(FuDevice) child = NULL;
	g_autoptr(FuPlugin) plugin = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GError) error = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	ca2011 = fu_uefi_boot_self_test_x509_der_new(FU_UEFI_BOOT_SELF_TEST_CA2011);
	ca2023 = fu_uefi_boot_self_test_x509_der_new(FU_UEFI_BOOT_SELF_TEST_CA2023);
	ctx = fu_uefi_boot_self_test_crt_context_new(ca2011,
						     ca2023,
						     FU_UEFI_BOOT_SELF_TEST_CRT_FLAG_DB_CA2011 |
							 FU_UEFI_BOOT_SELF_TEST_CRT_FLAG_DB_CA2023);
	plugin = fu_plugin_new_from_gtype(fu_uefi_boot_plugin_get_type(), ctx);
	fu_plugin_runner_init(plugin);
	fwupd_plugin_add_flag(FWUPD_PLUGIN(plugin), FWUPD_PLUGIN_FLAG_TEST_ONLY);
	ret = fu_plugin_runner_coldplug(plugin, progress, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	devices = fu_plugin_get_devices(plugin);
	for (guint i = 0; i < devices->len; i++) {
		FuDevice *device = g_ptr_array_index(devices, i);
		if (FU_IS_UEFI_DBX_DEVICE(device))
			child = fu_uefi_boot_self_test_crt_child(device);
	}
	g_assert_nonnull(child);

	/* enabled by default */
	g_assert_false(fu_device_has_inhibit(child, "revoke-certificates"));

	/* opt-out */
	ret = fu_plugin_runner_modify_config(plugin, "RevokeCertificates", "false", &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_true(fu_device_has_inhibit(child, "revoke-certificates"));

	/* opt-in again */
	ret = fu_plugin_runner_modify_config(plugin, "RevokeCertificates", "true", &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_false(fu_device_has_inhibit(child, "revoke-certificates"));

	/* the user edits fwupd.conf while the daemon is running */
	ret = fu_plugin_set_config_value(plugin, "RevokeCertificates", "false", &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_false(fu_device_has_inhibit(child, "revoke-certificates"));
	g_signal_emit_by_name(fu_context_get_config(ctx), "changed");
	g_assert_true(fu_device_has_inhibit(child, "revoke-certificates"));

	/* ...and then changes it back */
	ret = fu_plugin_set_config_value(plugin, "RevokeCertificates", "true", &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_signal_emit_by_name(fu_context_get_config(ctx), "changed");
	g_assert_false(fu_device_has_inhibit(child, "revoke-certificates"));
}

static FuFirmware *
fu_uefi_boot_self_test_crt_prepare(FuDevice *device, /* nocheck:name */
				   GBytes *blob_crt,
				   GError **error)
{
	g_autoptr(FuFirmware) auth2 = g_object_new(FU_TYPE_EFI_VARIABLE_AUTHENTICATION2, NULL);
	g_autoptr(FuEfiSignature) sig = fu_uefi_boot_self_test_x509_raw_new(blob_crt);
	g_autoptr(FuInputStream) stream = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GBytes) blob = NULL;

	if (!fu_firmware_add_image(auth2, FU_FIRMWARE(sig), error))
		return NULL;
	blob = fu_firmware_write(auth2, error);
	if (blob == NULL)
		return NULL;
	stream = FWUPD_INPUT_STREAM(fwupd_memory_input_stream_new_from_bytes(blob));
	return fu_device_prepare_firmware(device,
					  stream,
					  progress,
					  FU_FIRMWARE_PARSE_FLAG_CACHE_STREAM |
					      FU_FIRMWARE_PARSE_FLAG_IGNORE_CHECKSUM,
					  error);
}

static void
fu_uefi_boot_dbx_crt_prepare_firmware_func(void)
{
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(GBytes) ca2011 = NULL;
	g_autoptr(GBytes) ca2023 = NULL;
	g_autoptr(FuDevice) child = NULL;
	g_autoptr(FuFirmware) firmware_ok = NULL;
	g_autoptr(FuFirmware) firmware_wrong = NULL;
	g_autoptr(GError) error = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	ca2011 = fu_uefi_boot_self_test_x509_der_new(FU_UEFI_BOOT_SELF_TEST_CA2011);
	ca2023 = fu_uefi_boot_self_test_x509_der_new(FU_UEFI_BOOT_SELF_TEST_CA2023);
	ctx = fu_uefi_boot_self_test_crt_context_new(ca2011,
						     ca2023,
						     FU_UEFI_BOOT_SELF_TEST_CRT_FLAG_DB_CA2011 |
							 FU_UEFI_BOOT_SELF_TEST_CRT_FLAG_DB_CA2023);
	child = fu_uefi_boot_self_test_crt_probe(ctx);
	g_assert_nonnull(child);

	/* revokes the correct certificate */
	firmware_ok = fu_uefi_boot_self_test_crt_prepare(child, ca2011, &error);
	g_assert_no_error(error);
	g_assert_nonnull(firmware_ok);

	/* revokes the replacement certificate! */
	firmware_wrong = fu_uefi_boot_self_test_crt_prepare(child, ca2023, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE);
	g_assert_null(firmware_wrong);
}

/* a PE file signed using a certificate with the specified subject */
static GBytes *
fu_uefi_boot_self_test_pefile_signed_new(const gchar *subject, GError **error)
{
	gsize cert_table_offset;
	gsize cert_table_hdr = FU_STRUCT_PE_DOS_HEADER_SIZE + FU_STRUCT_PE_COFF_FILE_HEADER_SIZE +
			       FU_STRUCT_PE_COFF_OPTIONAL_HEADER64_OFFSET_CERTIFICATE_TABLE;
	g_autoptr(FuFirmware) img = fu_firmware_new();
	g_autoptr(FuFirmware) pefile = fu_pefile_firmware_new();
	g_autoptr(FuPkcs7) pkcs7 = fu_pkcs7_new();
	g_autoptr(FuX509Certificate) crt = fu_x509_certificate_new();
	g_autoptr(FuStructPeWinCertificate) st = fu_struct_pe_win_certificate_new();
	g_autoptr(GByteArray) blob = NULL;
	g_autoptr(GBytes) blob_img = g_bytes_new_static("hello world", 11);
	g_autoptr(GBytes) blob_pkcs7 = NULL;

	/* the PKCS#7 signature includes the certificate */
	fu_x509_certificate_set_subject(crt, subject);
	if (!fu_firmware_add_image(FU_FIRMWARE(pkcs7), FU_FIRMWARE(crt), error))
		return NULL;
	blob_pkcs7 = fu_firmware_write(FU_FIRMWARE(pkcs7), error);
	if (blob_pkcs7 == NULL)
		return NULL;

	/* a PE file with a certificate table */
	fu_firmware_set_id(img, ".text");
	fu_firmware_set_bytes(img, blob_img);
	if (!fu_firmware_add_image(pefile, img, error))
		return NULL;
	blob = fu_firmware_write_array(pefile, error);
	if (blob == NULL)
		return NULL;
	fu_byte_array_set_size(blob, fu_common_align_up(blob->len, 3), 0x0);
	cert_table_offset = blob->len;
	fu_struct_pe_win_certificate_set_length(st,
						FU_STRUCT_PE_WIN_CERTIFICATE_SIZE +
						    g_bytes_get_size(blob_pkcs7));
	g_byte_array_append(blob, st->buf->data, st->buf->len);
	fu_byte_array_append_bytes(blob, blob_pkcs7);
	fu_byte_array_set_size(blob, fu_common_align_up(blob->len, 3), 0x0);
	if (!fu_memwrite_uint32_safe(blob->data,
				     blob->len,
				     cert_table_hdr,
				     cert_table_offset,
				     G_LITTLE_ENDIAN,
				     error))
		return NULL;
	if (!fu_memwrite_uint32_safe(blob->data,
				     blob->len,
				     cert_table_hdr + sizeof(guint32),
				     blob->len - cert_table_offset,
				     G_LITTLE_ENDIAN,
				     error))
		return NULL;
	return g_bytes_new(blob->data, blob->len);
}

static void
fu_uefi_boot_dbx_validate_signer_func(void)
{
	gboolean ret;
	g_autofree gchar *fn_pe = NULL;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuFirmware) siglist_bad = fu_efi_signature_list_new();
	g_autoptr(FuFirmware) siglist_good = fu_efi_signature_list_new();
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GBytes) blob_pe = NULL;
	g_autoptr(GBytes) ca2011 = NULL;
	g_autoptr(GBytes) ca2023 = NULL;
	g_autoptr(GError) error = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	/* a PE file signed using the 2011 CA */
	blob_pe = fu_uefi_boot_self_test_pefile_signed_new(FU_UEFI_BOOT_SELF_TEST_CA2011, &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob_pe);
	tmpdir = fu_temporary_directory_new("uefi-boot-dbx-signer", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);
	fn_pe = fu_temporary_directory_build(tmpdir, "bootx64.efi", NULL);
	ret = fu_bytes_set_contents(fn_pe, blob_pe, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* the siglists have to be parsed to get the X.509 subject */
	ca2011 = fu_uefi_boot_self_test_x509_der_new(FU_UEFI_BOOT_SELF_TEST_CA2011);
	ca2023 = fu_uefi_boot_self_test_x509_der_new(FU_UEFI_BOOT_SELF_TEST_CA2023);
	fu_uefi_boot_self_test_siglist_add_raw(siglist_bad, ca2011);
	fu_uefi_boot_self_test_siglist_add_raw(siglist_good, ca2023);
	{
		FuFirmware *siglists[] = {siglist_bad, siglist_good};
		gboolean expected[] = {FALSE, TRUE};
		for (guint i = 0; i < G_N_ELEMENTS(siglists); i++) {
			g_autoptr(FuFirmware) siglist = fu_efi_signature_list_new();
			g_autoptr(GBytes) blob_siglist = NULL;
			g_autoptr(GError) error_local = NULL;

			blob_siglist = fu_firmware_write(siglists[i], &error_local);
			g_assert_no_error(error_local);
			g_assert_nonnull(blob_siglist);
			ret = fu_firmware_parse_bytes(siglist,
						      blob_siglist,
						      0x0,
						      FU_FIRMWARE_PARSE_FLAG_NONE,
						      &error_local);
			g_assert_no_error(error_local);
			g_assert_true(ret);
			ret = fu_uefi_boot_signature_list_validate_filename(
			    ctx,
			    FU_EFI_SIGNATURE_LIST(siglist),
			    fn_pe,
			    FU_FIRMWARE_PARSE_FLAG_NONE,
			    &error_local);
			if (expected[i]) {
				g_assert_no_error(error_local);
				g_assert_true(ret);
			} else {
				g_assert_error(error_local,
					       FWUPD_ERROR,
					       FWUPD_ERROR_NEEDS_USER_ACTION);
				g_assert_false(ret);
			}
		}
	}
}

static FuFirmware *
fu_uefi_boot_self_test_svn_prepare(FuDevice *device, /* nocheck:name */
				   GBytes *blob_crt,
				   GError **error)
{
	g_autoptr(FuEfiSignature) sig_svn = fu_uefi_boot_self_test_svn_signature_new(9, 0);
	g_autoptr(FuFirmware) auth2 = g_object_new(FU_TYPE_EFI_VARIABLE_AUTHENTICATION2, NULL);
	g_autoptr(FuInputStream) stream = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GBytes) blob = NULL;

	if (!fu_firmware_add_image(auth2, FU_FIRMWARE(sig_svn), error))
		return NULL;
	if (blob_crt != NULL) {
		g_autoptr(FuEfiSignature) sig_crt = fu_uefi_boot_self_test_x509_raw_new(blob_crt);
		if (!fu_firmware_add_image(auth2, FU_FIRMWARE(sig_crt), error))
			return NULL;
	}
	blob = fu_firmware_write(auth2, error);
	if (blob == NULL)
		return NULL;
	stream = FWUPD_INPUT_STREAM(fwupd_memory_input_stream_new_from_bytes(blob));
	return fu_device_prepare_firmware(device,
					  stream,
					  progress,
					  FU_FIRMWARE_PARSE_FLAG_CACHE_STREAM,
					  error);
}

static void
fu_uefi_boot_dbx_svn_prepare_firmware_func(void)
{
	gboolean ret;
	g_autofree gchar *fn_pe = NULL;
	g_autoptr(FuContext) ctx = NULL;
	g_autoptr(FuDevice) device = NULL;
	g_autoptr(FuFirmware) firmware_ok = NULL;
	g_autoptr(FuFirmware) firmware_blocked = NULL;
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GBytes) blob_pe = NULL;
	g_autoptr(GBytes) ca2011 = NULL;
	g_autoptr(GError) error = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("requires GnuTLS");
	return;
#endif

	/* the Windows Boot Manager on the ESP is signed using the 2011 CA */
	ctx = fu_uefi_boot_self_test_svn_context_new(
	    "O=Microsoft Corporation,CN=Microsoft UEFI CA 2023",
	    8,
	    1);
	tmpdir = fu_temporary_directory_new("uefi-boot-dbx-svn", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);
	fu_context_set_path(ctx, FU_PATH_KIND_UEFI_ESP, fu_temporary_directory_get_path(tmpdir));
	fn_pe =
	    fu_temporary_directory_build(tmpdir, "EFI", "Microsoft", "Boot", "bootmgfw.efi", NULL);
	blob_pe = fu_uefi_boot_self_test_pefile_signed_new(FU_UEFI_BOOT_SELF_TEST_CA2011, &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob_pe);
	ret = fu_path_mkdir_parent(fn_pe, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_bytes_set_contents(fn_pe, blob_pe, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	device = fu_uefi_boot_dbx_svn_new(ctx);
	ret = fu_device_probe(device, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* just the SVN */
	firmware_ok = fu_uefi_boot_self_test_svn_prepare(device, NULL, &error);
	g_assert_no_error(error);
	g_assert_nonnull(firmware_ok);
	g_assert_true(FU_IS_EFI_VARIABLE_AUTHENTICATION2(firmware_ok));

	/* the payload also revokes the signer of the Windows Boot Manager */
	ca2011 = fu_uefi_boot_self_test_x509_der_new(FU_UEFI_BOOT_SELF_TEST_CA2011);
	firmware_blocked = fu_uefi_boot_self_test_svn_prepare(device, ca2011, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NEEDS_USER_ACTION);
	g_assert_null(firmware_blocked);
}

static void
fu_uefi_boot_dbx_x509_matches_func(void)
{
	struct {
		const gchar *subject;
		const gchar *issuer;
		gboolean matches;
	} map[] = {
	    /* the revoked certificate itself */
	    {FU_UEFI_BOOT_SELF_TEST_CA2011, "O=Test,CN=Test Root CA", TRUE},
	    /* issued by the revoked certificate */
	    {"O=Test,CN=Test Bootloader", FU_UEFI_BOOT_SELF_TEST_CA2011, TRUE},
	    /* issued by the replacement certificate */
	    {"O=Test,CN=Test Bootloader", FU_UEFI_BOOT_SELF_TEST_CA2023, FALSE},
	    /* unrelated */
	    {FU_UEFI_BOOT_SELF_TEST_CA2023, "O=Test,CN=Test Root CA", FALSE},
	};
	g_autoptr(FuEfiX509Signature) sig = fu_efi_x509_signature_new();

	fu_efi_x509_signature_set_subject(sig, FU_UEFI_BOOT_SELF_TEST_CA2011);
	for (guint i = 0; i < G_N_ELEMENTS(map); i++) {
		g_autoptr(FuX509Certificate) crt = fu_x509_certificate_new();
		fu_x509_certificate_set_subject(crt, map[i].subject);
		fu_x509_certificate_set_issuer(crt, map[i].issuer);
		g_assert_cmpint(fu_uefi_boot_x509_signature_matches_certificate(sig, crt),
				==,
				map[i].matches);
	}
}

int
main(int argc, char **argv)
{
	(void)g_setenv("G_TEST_SRCDIR", SRCDIR, FALSE);
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/uefi-boot/kek/external-locked", fu_uefi_boot_kek_external_locked_func);
	g_test_add_func("/uefi-boot/kek/external-not-locked",
			fu_uefi_boot_kek_external_not_locked_func);
	g_test_add_func("/uefi-boot/db/default-ids", fu_uefi_boot_db_default_ids_func);
	g_test_add_func("/uefi-boot/db/no-default-ids", fu_uefi_boot_db_no_default_ids_func);
	g_test_add_func("/uefi-boot/db/revoked", fu_uefi_boot_db_revoked_func);
	g_test_add_func("/uefi-boot/db/revoked-same-key", fu_uefi_boot_db_revoked_same_key_func);
	g_test_add_func("/uefi-boot/db/external-locked", fu_uefi_boot_db_external_locked_func);
	g_test_add_func("/uefi-boot/db/external-not-locked",
			fu_uefi_boot_db_external_not_locked_func);
	g_test_add_func("/uefi-boot/db/modify-config", fu_uefi_boot_db_modify_config_func);
	g_test_add_func("/uefi-boot/db/windows-ca-lower-priority",
			fu_uefi_boot_db_windows_ca_lower_priority_func);
	g_test_add_func("/uefi-boot/db/windows-ca-dual-boot",
			fu_uefi_boot_db_windows_ca_dual_boot_func);
	g_test_add_func("/uefi-boot/db/windows-ca-config-override",
			fu_uefi_boot_db_windows_ca_config_override_func);
	g_test_add_func("/uefi-boot/db/security-attr-production",
			fu_uefi_boot_db_security_attr_production_func);
	g_test_add_func("/uefi-boot/db/security-attr-production-test-cert",
			fu_uefi_boot_db_security_attr_production_test_cert_func);
	g_test_add_func("/uefi-boot/dbx/image", fu_uefi_boot_dbx_image_func);
	g_test_add_func("/uefi-boot/dbx/zero", fu_uefi_boot_dbx_zero_func);
	g_test_add_func("/uefi-boot/dbx/version", fu_uefi_boot_dbx_version_func);
	g_test_add_func("/uefi-boot/dbx/not-present", fu_uefi_boot_dbx_not_present_func);
	g_test_add_func("/uefi-boot/dbx/prepare-firmware", fu_uefi_boot_dbx_prepare_firmware_func);
	g_test_add_func("/uefi-boot/dbx/validate-filename",
			fu_uefi_boot_dbx_validate_filename_func);
	g_test_add_func("/uefi-boot/dbx/svn-child", fu_uefi_boot_dbx_svn_child_func);
	g_test_add_func("/uefi-boot/dbx/validate-signer", fu_uefi_boot_dbx_validate_signer_func);
	g_test_add_func("/uefi-boot/dbx/x509-matches", fu_uefi_boot_dbx_x509_matches_func);
	g_test_add_func("/uefi-boot/dbx-svn/prepare-firmware",
			fu_uefi_boot_dbx_svn_prepare_firmware_func);
	g_test_add_func("/uefi-boot/dbx-crt/not-revoked", fu_uefi_boot_dbx_crt_not_revoked_func);
	g_test_add_func("/uefi-boot/dbx-crt/revoked", fu_uefi_boot_dbx_crt_revoked_func);
	g_test_add_func("/uefi-boot/dbx-crt/no-replacement",
			fu_uefi_boot_dbx_crt_no_replacement_func);
	g_test_add_func("/uefi-boot/dbx-crt/not-revocable",
			fu_uefi_boot_dbx_crt_not_revocable_func);
	g_test_add_func("/uefi-boot/dbx-crt/dbx-version", fu_uefi_boot_dbx_crt_dbx_version_func);
	g_test_add_func("/uefi-boot/dbx-crt/config", fu_uefi_boot_dbx_crt_config_func);
	g_test_add_func("/uefi-boot/dbx-crt/prepare-firmware",
			fu_uefi_boot_dbx_crt_prepare_firmware_func);
	g_test_add_func("/uefi-boot/dbx-svn/version", fu_uefi_boot_dbx_svn_version_func);
	g_test_add_func("/uefi-boot/dbx-svn/instance-ids", fu_uefi_boot_dbx_svn_instance_ids_func);
	g_test_add_func("/uefi-boot/dbx-svn/unknown", fu_uefi_boot_dbx_svn_unknown_func);
	g_test_add_func("/uefi-boot/dbx-svn/metadata", fu_uefi_boot_dbx_svn_metadata_func);
	g_test_add_func("/uefi-boot/dbx-svn/not-microsoft",
			fu_uefi_boot_dbx_svn_not_microsoft_func);
	return g_test_run();
}
