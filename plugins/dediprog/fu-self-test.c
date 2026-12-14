/*
 * Copyright 2026 Mario Limonciello <mario.limonciello@amd.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include <fwupdplugin.h>

#include "fu-context-private.h"
#include "fu-dediprog-cfi-device.h"

static FuDevice *
fu_dediprog_self_test_cfi_device_new(FuContext *ctx, const gchar *flash_id)
{
	gboolean ret;
	g_autoptr(FuDevice) device = NULL;
	g_autoptr(GError) error = NULL;

	device =
	    g_object_new(FU_TYPE_DEDIPROG_CFI_DEVICE, "context", ctx, "flash-id", flash_id, NULL);
	ret = fu_device_setup(device, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	return g_steal_pointer(&device);
}

/* installed tests have the fixture in a subdirectory of the installed test data, but when run
 * from Meson the quirk is next to the test in the source tree */
static gchar *
fu_dediprog_self_test_quirks_dir(void)
{
	g_autofree gchar *installed = g_test_build_filename(G_TEST_DIST, "tests", "dediprog", NULL);

	if (g_file_test(installed, G_FILE_TEST_IS_DIR))
		return g_steal_pointer(&installed);
	return g_strdup(g_test_get_dir(G_TEST_DIST));
}

static void
fu_dediprog_chips_quirk_func(void)
{
	gboolean ret;
	g_autofree gchar *quirks_dir = fu_dediprog_self_test_quirks_dir();
	g_autoptr(FuContext) ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_CACHE);
	g_autoptr(FuDevice) device = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GError) error = NULL;

	/* the generated quirks, which have the size and the flag */
	fu_context_set_path(ctx, FU_PATH_KIND_DATADIR_QUIRKS, quirks_dir);
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* GD25LB512MF */
	device = fu_dediprog_self_test_cfi_device_new(ctx, "C8601A");
	g_assert_true(fu_device_has_private_flag(device, "dediprog-supported"));
	g_assert_cmpint(fu_device_get_firmware_size_max(device), ==, 0x4000000);
}

static void
fu_dediprog_size_without_flag_func(void)
{
	gboolean ret;
	g_autofree gchar *quirk_fn = NULL;
	g_autoptr(FuContext) ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_CACHE);
	g_autoptr(FuDevice) device = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GError) error = NULL;

	/* a chip with a size, as it might come from cfi.quirk, but not known to work */
	tmpdir = fu_temporary_directory_new("dediprog", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);
	quirk_fn = fu_temporary_directory_build(tmpdir, "dediprog.quirk", NULL);
	ret = g_file_set_contents(quirk_fn,
				  "[CFI\\FLASHID_AB1234]\n"
				  "FirmwareSizeMax = 0x100000\n",
				  -1,
				  &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	fu_context_set_tmpdir(ctx, FU_PATH_KIND_DATADIR_QUIRKS, tmpdir);
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	device = fu_dediprog_self_test_cfi_device_new(ctx, "AB1234");
	g_assert_cmpint(fu_device_get_firmware_size_max(device), ==, 0x100000);
	g_assert_false(fu_device_has_private_flag(device, "dediprog-supported"));

	/* refused before the programmer is touched */
	blob = fu_device_dump_firmware(device, progress, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
	g_assert_null(blob);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/dediprog/chips-quirk", fu_dediprog_chips_quirk_func);
	g_test_add_func("/dediprog/size-without-flag", fu_dediprog_size_without_flag_func);
	return g_test_run();
}
