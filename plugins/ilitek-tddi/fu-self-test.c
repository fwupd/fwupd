/*
 * Copyright 2026 Aaron Ye <aaron_ye@ilitek.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-ilitek-tddi-firmware.h"

static void
fu_ilitek_tddi_firmware_json_func(void)
{
	gboolean ret;
	g_autofree gchar *filename = NULL;
	g_autoptr(GError) error = NULL;

	filename = g_test_build_filename(G_TEST_DIST, "tests", "ilitek-tddi.builder.json", NULL);
	ret = fu_firmware_roundtrip_from_filename(filename,
						  "fffa6396c19dd071b1c4b9b1e5db6add71110d31",
						  FU_FIRMWARE_BUILDER_FLAG_NONE,
						  &error);
	g_assert_no_error(error);
	g_assert_true(ret);
}

static void
fu_ilitek_tddi_firmware_block_records_func(void)
{
	gboolean ret;
	g_autoptr(FuFirmware) firmware = fu_ilitek_tddi_firmware_new();
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GString) str = g_string_new(NULL);

	/* bootloader blocks, which are not added as images */
	for (guint i = 0; i < 33; i++)
		g_string_append(str, ":070000AF000000003FFF0903\n");
	g_string_append(str, ":00000001FF\n");
	blob = g_bytes_new(str->str, str->len);
	ret = fu_firmware_parse_bytes(firmware, blob, 0x0, FU_FIRMWARE_PARSE_FLAG_NONE, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE);
	g_assert_nonnull(g_strstr_len(error->message, -1, "too many block records"));
	g_assert_false(ret);
}

int
main(int argc, char **argv)
{
	(void)g_setenv("G_TEST_SRCDIR", SRCDIR, FALSE);
	g_test_init(&argc, &argv, NULL);
	g_type_ensure(FU_TYPE_ILITEK_TDDI_FIRMWARE);
	g_test_add_func("/ilitek-tddi/firmware/json", fu_ilitek_tddi_firmware_json_func);
	g_test_add_func("/ilitek-tddi/firmware/block-records",
			fu_ilitek_tddi_firmware_block_records_func);
	return g_test_run();
}
