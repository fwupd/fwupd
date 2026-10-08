/*
 * Copyright 2017 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include <fwupdplugin.h>

#include "fu-config-private.h"
#include "fu-context-private.h"
#include "fu-volume-private.h"

static void
fu_context_efivars_func(void)
{
	gboolean ret;
	g_autoptr(FuContext) ctx = fu_context_new_full(FU_CONTEXT_FLAG_DUMMY_EFIVARS);
	g_autoptr(GError) error = NULL;

	ret = fu_context_efivars_check_free_space(ctx, 10240, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	ret = fu_context_efivars_check_free_space(ctx, 10241, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_BROKEN_SYSTEM);
	g_assert_false(ret);
}

typedef struct {
	guint cnt;
	FuVolume *volume; /* no-ref */
	gchar *filename;
} FuContextEspWriteHelper;

static void
fu_context_esp_write_helper_free(FuContextEspWriteHelper *helper)
{
	g_free(helper->filename);
	g_free(helper);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(FuContextEspWriteHelper, fu_context_esp_write_helper_free)

static void
fu_context_esp_write_cb(FuContext *ctx, FuVolume *volume, const gchar *filename, gpointer user_data)
{
	FuContextEspWriteHelper *helper = (FuContextEspWriteHelper *)user_data;
	helper->cnt++;
	helper->volume = volume;
	g_set_str(&helper->filename, filename);
}

static void
fu_context_esp_write_func(void)
{
	gboolean ret;
	g_autofree gchar *filename = NULL;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuContextEspWriteHelper) helper = g_new0(FuContextEspWriteHelper, 1);
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(FuVolume) volume = NULL;
	g_autoptr(GBytes) bytes = NULL;
	g_autoptr(GError) error = NULL;

	/* set up test harness */
	tmpdir = fu_temporary_directory_new("context-esp-write", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);
	volume = fu_volume_new_from_mount_path(fu_temporary_directory_get_path(tmpdir));

	/* adding the ESP volume connects to the write-file signal */
	fu_context_add_esp_volume(ctx, volume);
	g_signal_connect(FU_CONTEXT(ctx), "esp-write", G_CALLBACK(fu_context_esp_write_cb), helper);

	/* writing to the volume re-emits from the context */
	filename =
	    g_build_filename(fu_temporary_directory_get_path(tmpdir), "EFI", "hello.cap", NULL);
	bytes = g_bytes_new_static("hello", 5);
	ret = fu_volume_write_file(volume, filename, bytes, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* the ::esp-write signal was emitted with the correct volume and filename */
	g_assert_cmpint(helper->cnt, ==, 1);
	g_assert_true(helper->volume == volume);
	g_assert_cmpstr(helper->filename, ==, filename);
}

static void
fu_context_esp_location_func(void)
{
	g_autofree gchar *esp_path = NULL;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(FuVolume) volume_expected = NULL;
	g_autoptr(FuVolume) volume = NULL;
	g_autoptr(GError) error = NULL;

	/* set up a valid ESP */
	tmpdir = fu_temporary_directory_new("context-esp-location", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);
	esp_path = g_build_filename(fu_temporary_directory_get_path(tmpdir), "EFI", NULL);
	g_assert_cmpint(g_mkdir_with_parents(esp_path, 0700), ==, 0);
	volume_expected = fu_volume_new_from_mount_path(fu_temporary_directory_get_path(tmpdir));
	fu_volume_set_partition_kind(volume_expected, FU_VOLUME_KIND_ESP);
	fu_context_add_esp_volume(ctx, volume_expected);

	/* use the preferred ESP when it matches */
	fu_context_set_esp_location(ctx, fu_temporary_directory_get_path(tmpdir));
	volume = fu_context_get_default_esp(ctx, &error);
	g_assert_no_error(error);
	g_assert_true(volume == volume_expected);

	/* fall back to automatic selection when the preferred path is not an ESP */
	g_clear_object(&volume);
	fu_context_set_esp_location(ctx, "/does/not/exist");
	g_test_expect_message("FuContext",
			      G_LOG_LEVEL_WARNING,
			      "user specified ESP * not found, falling back to *");
	volume = fu_context_get_default_esp(ctx, &error);
	g_test_assert_expected_messages();
	g_assert_no_error(error);
	g_assert_true(volume == volume_expected);
}

static void
fu_context_esp_sole_not_esp_func(void)
{
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(FuVolume) volume = NULL;
	g_autoptr(FuVolume) result = NULL;
	g_autoptr(GError) error = NULL;

	/* set up a vfat volume that is NOT a valid ESP: it has no EFI directory */
	tmpdir = fu_temporary_directory_new("context-esp-sole-not-esp", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);
	volume = fu_volume_new_from_mount_path(fu_temporary_directory_get_path(tmpdir));
	fu_volume_set_partition_kind(volume, FU_VOLUME_KIND_ESP);
	fu_context_add_esp_volume(ctx, volume);

	/* the sole candidate mounts fine but is not an ESP, so it must be
	 * rejected rather than returned to the caller */
	result = fu_context_get_default_esp(ctx, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
	g_assert_null(result);
}

static void
fu_context_backends_func(void)
{
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuBackend) backend2 = NULL;
	g_autoptr(FuBackend) backend = g_object_new(FU_TYPE_BACKEND, "name", "dummy", NULL);
	g_autoptr(GError) error = NULL;

	fu_context_add_backend(ctx, backend);
	backend2 = fu_context_get_backend_by_name(ctx, "dummy", &error);
	g_assert_no_error(error);
	g_assert_nonnull(backend2);
}

static void
fu_context_flags_func(void)
{
	g_autoptr(FuContext) ctx = fu_context_new();

	g_assert_false(fu_context_has_flag(ctx, FU_CONTEXT_FLAG_SAVE_EVENTS));
	fu_context_add_flag(ctx, FU_CONTEXT_FLAG_SAVE_EVENTS);
	g_assert_true(fu_context_has_flag(ctx, FU_CONTEXT_FLAG_SAVE_EVENTS));
	fu_context_remove_flag(ctx, FU_CONTEXT_FLAG_SAVE_EVENTS);
	fu_context_remove_flag(ctx, FU_CONTEXT_FLAG_SAVE_EVENTS);
	g_assert_false(fu_context_has_flag(ctx, FU_CONTEXT_FLAG_SAVE_EVENTS));
	fu_context_add_flag(ctx, FU_CONTEXT_FLAG_SAVE_EVENTS);
	fu_context_add_flag(ctx, FU_CONTEXT_FLAG_SAVE_EVENTS);
	g_assert_true(fu_context_has_flag(ctx, FU_CONTEXT_FLAG_SAVE_EVENTS));
}

static void
fu_context_udev_subsystems_func(void)
{
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) plugin_names1 = NULL;
	g_autoptr(GPtrArray) plugin_names2 = NULL;
	g_autoptr(GPtrArray) udev_subsystems = NULL;

	/* ensure we add the base subsystem too */
	fu_context_add_udev_subsystem(ctx, "usb", NULL);
	fu_context_add_udev_subsystem(ctx, "block:partition", "uf2");
	udev_subsystems = fu_context_get_udev_subsystems(ctx);
	g_assert_nonnull(udev_subsystems);
	g_assert_cmpint(udev_subsystems->len, ==, 3);

	/* add another plugin that can handle *all* block devices */
	fu_context_add_udev_subsystem(ctx, "block", "uf3");

	/* both specified, so return uf2 and uf3 */
	plugin_names1 =
	    fu_context_get_plugin_names_for_udev_subsystem(ctx, "block:partition", &error);
	g_assert_no_error(error);
	g_assert_nonnull(plugin_names1);
	g_assert_cmpint(plugin_names1->len, ==, 2);

	/* devtype unset, so just uf3 */
	plugin_names2 = fu_context_get_plugin_names_for_udev_subsystem(ctx, "block", &error);
	g_assert_no_error(error);
	g_assert_nonnull(plugin_names2);
	g_assert_cmpint(plugin_names2->len, ==, 1);
}

static void
fu_context_has_udev_subsystem_func(void)
{
	g_autoptr(FuContext) ctx = fu_context_new();

	/* nothing registered yet */
	g_assert_false(fu_context_has_udev_subsystem(ctx, "usb"));

	/* plain subsystem, with and without a plugin */
	fu_context_add_udev_subsystem(ctx, "usb", NULL);
	fu_context_add_udev_subsystem(ctx, "hidraw", "logitech-hidpp");
	g_assert_true(fu_context_has_udev_subsystem(ctx, "usb"));
	g_assert_true(fu_context_has_udev_subsystem(ctx, "hidraw"));

	/* subsystem:devtype also registers the base subsystem */
	fu_context_add_udev_subsystem(ctx, "block:partition", "uf2");
	g_assert_true(fu_context_has_udev_subsystem(ctx, "block:partition"));
	g_assert_true(fu_context_has_udev_subsystem(ctx, "block"));

	/* not registered */
	g_assert_false(fu_context_has_udev_subsystem(ctx, "block:disk"));
	g_assert_false(fu_context_has_udev_subsystem(ctx, "pciport"));
	g_assert_false(fu_context_has_udev_subsystem(ctx, ""));
}

static void
fu_context_state_func(void)
{
	g_autoptr(FuContext) ctx = fu_context_new();

	g_assert_cmpint(fu_context_get_power_state(ctx), ==, FU_POWER_STATE_UNKNOWN);
	g_assert_cmpint(fu_context_get_lid_state(ctx), ==, FU_LID_STATE_UNKNOWN);
	g_assert_cmpint(fu_context_get_display_state(ctx), ==, FU_DISPLAY_STATE_UNKNOWN);
	g_assert_cmpint(fu_context_get_battery_level(ctx), ==, FWUPD_BATTERY_LEVEL_INVALID);

	fu_context_set_power_state(ctx, FU_POWER_STATE_BATTERY);
	fu_context_set_power_state(ctx, FU_POWER_STATE_BATTERY);
	fu_context_set_lid_state(ctx, FU_LID_STATE_CLOSED);
	fu_context_set_lid_state(ctx, FU_LID_STATE_CLOSED);
	fu_context_set_display_state(ctx, FU_DISPLAY_STATE_CONNECTED);
	fu_context_set_display_state(ctx, FU_DISPLAY_STATE_CONNECTED);
	fu_context_set_battery_level(ctx, 50);
	fu_context_set_battery_level(ctx, 50);

	g_assert_cmpint(fu_context_get_power_state(ctx), ==, FU_POWER_STATE_BATTERY);
	g_assert_cmpint(fu_context_get_lid_state(ctx), ==, FU_LID_STATE_CLOSED);
	g_assert_cmpint(fu_context_get_display_state(ctx), ==, FU_DISPLAY_STATE_CONNECTED);
	g_assert_cmpint(fu_context_get_battery_level(ctx), ==, 50);
}

static void
fu_context_firmware_gtypes_func(void)
{
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(GArray) gtypes = NULL;
	g_autoptr(GPtrArray) gtype_ids = NULL;

	fu_context_add_firmware_gtype(ctx, FU_TYPE_FIRMWARE);

	gtype_ids = fu_context_get_firmware_gtype_ids(ctx);
	g_assert_nonnull(gtype_ids);
	g_assert_cmpint(gtype_ids->len, ==, 1);
	g_assert_cmpstr(g_ptr_array_index(gtype_ids, 0), ==, "raw");

	gtypes = fu_context_get_firmware_gtypes(ctx);
	g_assert_nonnull(gtypes);
	g_assert_cmpint(gtypes->len, ==, 1);
	g_assert_cmpint(g_array_index(gtypes, GType, 0), ==, FU_TYPE_FIRMWARE);

	g_assert_cmpint(fu_context_get_firmware_gtype_by_id(ctx, "raw"), ==, FU_TYPE_FIRMWARE);
	g_assert_cmpint(fu_context_get_firmware_gtype_by_id(ctx, "n/a"), ==, G_TYPE_INVALID);
}

static void
fu_context_hwids_dmi_func(void)
{
	g_autofree gchar *dump = NULL;
	g_autofree gchar *testdatadir = NULL;
	g_autoptr(FuContext) ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_CACHE);
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GError) error = NULL;
	gboolean ret;

	/* set up test harness */
	testdatadir = g_test_build_filename(G_TEST_DIST, "tests", NULL);
	fu_context_set_path(ctx, FU_PATH_KIND_DATADIR_QUIRKS, testdatadir);
	fu_context_set_path(ctx, FU_PATH_KIND_SYSFSDIR_DMI, testdatadir);

	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_HWID_DMI, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	dump = fu_firmware_to_string(FU_FIRMWARE(fu_context_get_smbios(ctx)));
	g_debug("%s", dump);

	g_assert_cmpstr(fu_context_get_hwid_value(ctx, FU_HWIDS_KEY_MANUFACTURER), ==, "FwupdTest");
	g_assert_cmpuint(fu_context_get_chassis_kind(ctx), ==, 16);

	/* check quirked flags were set */
	g_assert_true(fu_context_has_flag(ctx, FU_CONTEXT_FLAG_IGNORE_EFIVARS_FREE_SPACE));
	g_assert_false(fu_context_has_flag(ctx, FU_CONTEXT_FLAG_INSECURE_UEFI));

	/* not allowed to be set from a quirk */
	g_assert_false(fu_context_has_flag(ctx, FU_CONTEXT_FLAG_DUMMY_EFIVARS));
}

static void
fu_context_hwids_unset_func(void)
{
	g_autoptr(FuContext) ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_QUIRKS);
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GError) error = NULL;
	gboolean ret;

	fu_context_add_flag(ctx, FU_CONTEXT_FLAG_NO_CACHE);
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_HWID_CONFIG, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* ensure that we processed the ~hwid-test-flag */
	g_assert_false(fu_context_has_hwid_flag(ctx, "hwid-test-flag"));
}

static void
fu_context_hwids_fdt_func(void)
{
	gboolean ret;
	g_autofree gchar *dump = NULL;
	g_autofree gchar *fn = NULL;
	g_autoptr(FuContext) ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_QUIRKS);
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(FuFirmware) fdt_tmp = NULL;
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GFile) file = NULL;

	fu_context_add_firmware_gtypes(ctx);

	/* set up test harness */
	tmpdir = fu_temporary_directory_new("hwids", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);
	fu_context_set_tmpdir(ctx, FU_PATH_KIND_LOCALSTATEDIR_PKG, tmpdir);

	/* write file */
	fdt_tmp = fu_firmware_new_from_json("{\n"
					    "  \"gtype\": \"FuFdtFirmware\",\n"
					    "  \"firmware\": [\n"
					    "    {\n"
					    "      \"gtype\": \"FuFdtImage\",\n"
					    "      \"metadata\": [\n"
					    "        {\n"
					    "          \"key\": \"compatible\",\n"
					    "          \"format\": \"str\",\n"
					    "          \"value\": \"pine64,rockpro64-v2.1\"\n"
					    "        },\n"
					    "        {\n"
					    "          \"key\": \"chassis-type\",\n"
					    "          \"format\": \"str\",\n"
					    "          \"value\": \"tablet\"\n"
					    "        },\n"
					    "        {\n"
					    "          \"key\": \"vendor\",\n"
					    "          \"format\": \"str\",\n"
					    "          \"value\": \"fwupd\"\n"
					    "        }\n"
					    "      ],\n"
					    "      \"firmware\": [\n"
					    "        {\n"
					    "          \"gtype\": \"FuFdtImage\",\n"
					    "          \"id\": \"ibm,firmware-versions\",\n"
					    "          \"metadata\": [\n"
					    "            {\n"
					    "              \"key\": \"version\",\n"
					    "              \"format\": \"str\",\n"
					    "              \"value\": \"1.2.3\"\n"
					    "            }\n"
					    "          ]\n"
					    "        },\n"
					    "        {\n"
					    "          \"gtype\": \"FuFdtImage\",\n"
					    "          \"id\": \"vpd\",\n"
					    "          \"firmware\": [\n"
					    "            {\n"
					    "              \"gtype\": \"FuFdtImage\",\n"
					    "              \"id\": \"root-node-vpd@a000\",\n"
					    "              \"firmware\": [\n"
					    "                {\n"
					    "                  \"gtype\": \"FuFdtImage\",\n"
					    "                  \"id\": \"enclosure@1e00\",\n"
					    "                  \"firmware\": [\n"
					    "                    {\n"
					    "                      \"gtype\": \"FuFdtImage\",\n"
					    "                      \"id\": \"backplane@800\",\n"
					    "                      \"metadata\": [\n"
					    "                        {\n"
					    "                          \"key\": \"part-number\",\n"
					    "                          \"format\": \"str\",\n"
					    "                          \"value\": \"Tablet\"\n"
					    "                        }\n"
					    "                      ]\n"
					    "                    }\n"
					    "                  ]\n"
					    "                }\n"
					    "              ]\n"
					    "            }\n"
					    "          ]\n"
					    "        }\n"
					    "      ]\n"
					    "    }\n"
					    "  ]\n"
					    "}\n",
					    &error);
	g_assert_no_error(error);
	g_assert_nonnull(fdt_tmp);
	fn = fu_temporary_directory_build(tmpdir, "system.dtb", NULL);
	file = g_file_new_for_path(fn);
	ret = fu_firmware_write_file(FU_FIRMWARE(fdt_tmp), file, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_HWID_FDT, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	dump = fu_firmware_to_string(FU_FIRMWARE(fu_context_get_smbios(ctx)));
	g_debug("%s", dump);

	g_assert_cmpstr(fu_context_get_hwid_value(ctx, FU_HWIDS_KEY_MANUFACTURER), ==, "fwupd");
	g_assert_cmpstr(fu_context_get_hwid_value(ctx, FU_HWIDS_KEY_BASEBOARD_PRODUCT),
			==,
			"Tablet");
	g_assert_cmpuint(fu_context_get_chassis_kind(ctx), ==, FU_SMBIOS_CHASSIS_KIND_TABLET);
}

static void
fu_context_quirks_func(void)
{
	const gchar *tmp;
	gboolean ret;
	g_autofree gchar *testdatadir = NULL;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GError) error = NULL;

	/* set up test harness */
	testdatadir = g_test_build_filename(G_TEST_DIST, "tests", "quirks.d", NULL);
	fu_context_set_path(ctx, FU_PATH_KIND_DATADIR_QUIRKS, testdatadir);
	fu_context_add_flag(ctx, FU_CONTEXT_FLAG_NO_CACHE);
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* USB\\VID_0A5C&PID_6412 */
	tmp = fu_context_lookup_quirk_by_id(ctx, "7a1ba7b9-6bcd-54a4-8a36-d60cc5ee935c", "Flags");
	g_assert_cmpstr(tmp, ==, "ignore-runtime");

	/* ACME Inc.=True */
	tmp = fu_context_lookup_quirk_by_id(ctx, "ec77e295-7c63-5935-9957-be0472d9593a", "Name");
	g_assert_cmpstr(tmp, ==, "awesome");

	/* CORP* */
	tmp = fu_context_lookup_quirk_by_id(ctx, "3731cce4-484c-521f-a652-892c8e0a65c7", "Name");
	g_assert_cmpstr(tmp, ==, "town");

	/* baz */
	tmp = fu_context_lookup_quirk_by_id(ctx, "579a3b1c-d1db-5bdc-b6b9-e2c1b28d5b8a", "Unfound");
	g_assert_cmpstr(tmp, ==, NULL);

	/* unfound */
	tmp = fu_context_lookup_quirk_by_id(ctx, "8ff2ed23-b37e-5f61-b409-b7fe9563be36", "tests");
	g_assert_cmpstr(tmp, ==, NULL);

	/* unfound */
	tmp = fu_context_lookup_quirk_by_id(ctx, "8ff2ed23-b37e-5f61-b409-b7fe9563be36", "unfound");
	g_assert_cmpstr(tmp, ==, NULL);

	/* GUID */
	tmp = fu_context_lookup_quirk_by_id(ctx, "bb9ec3e2-77b3-53bc-a1f1-b05916715627", "Flags");
	g_assert_cmpstr(tmp, ==, "clever");
}

static void
fu_context_host_bkc_func(void)
{
	gboolean ret;
	g_autofree gchar *host_bkc = NULL;
	g_autofree gchar *testdatadir_quirks = NULL;
	g_autofree gchar *testdatadir = NULL;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GError) error = NULL;

	/* set up test harness */
	testdatadir_quirks = g_test_build_filename(G_TEST_DIST, "tests", "quirks.d", NULL);
	fu_context_set_path(ctx, FU_PATH_KIND_DATADIR_QUIRKS, testdatadir_quirks);
	testdatadir = g_test_build_filename(G_TEST_DIST, "tests", NULL);
	fu_context_set_path(ctx, FU_PATH_KIND_SYSCONFDIR_PKG, testdatadir);
	fu_config_set_basename(fu_context_get_config(ctx), "bkc-fwupd.conf");

	fu_context_add_flag(ctx, FU_CONTEXT_FLAG_NO_CACHE);
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_HWID_CONFIG, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* ensure we matched the BKC */
	host_bkc = fu_context_get_host_bkcs_as_str(ctx);
	g_assert_cmpstr(host_bkc, ==, "one,two,uefi-secure-boot,three");
}

int
main(int argc, char **argv)
{
	(void)g_setenv("G_TEST_SRCDIR", SRCDIR, FALSE);
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/fwupd/context/quirks", fu_context_quirks_func);
	g_test_add_func("/fwupd/context/host-bkc", fu_context_host_bkc_func);
	g_test_add_func("/fwupd/context/flags", fu_context_flags_func);
	g_test_add_func("/fwupd/context/backends", fu_context_backends_func);
	g_test_add_func("/fwupd/context/esp-location", fu_context_esp_location_func);
	g_test_add_func("/fwupd/context/esp-sole-not-esp", fu_context_esp_sole_not_esp_func);
	g_test_add_func("/fwupd/context/esp-write", fu_context_esp_write_func);
	g_test_add_func("/fwupd/context/efivars", fu_context_efivars_func);
	g_test_add_func("/fwupd/context/hwids-dmi", fu_context_hwids_dmi_func);
	g_test_add_func("/fwupd/context/hwids-unset", fu_context_hwids_unset_func);
	g_test_add_func("/fwupd/context/hwids-fdt", fu_context_hwids_fdt_func);
	g_test_add_func("/fwupd/context/firmware-gtypes", fu_context_firmware_gtypes_func);
	g_test_add_func("/fwupd/context/state", fu_context_state_func);
	g_test_add_func("/fwupd/context/udev-subsystems", fu_context_udev_subsystems_func);
	g_test_add_func("/fwupd/context/has-udev-subsystem", fu_context_has_udev_subsystem_func);
	return g_test_run();
}
