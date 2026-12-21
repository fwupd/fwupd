/*
 * Copyright 2026 Test <t@example.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-parade-tp-firmware.h"

static void
fu_parade_tp_firmware_json_func(void)
{
	gboolean ret;
	g_autofree gchar *filename = NULL;
	g_autoptr(GError) error = NULL;

	filename = g_test_build_filename(G_TEST_DIST, "tests", "parade-tp.builder.json", NULL);
	ret = fu_firmware_roundtrip_from_filename(filename,
						  "d1d86896d3b153d333928d16383c70dd52f176e8",
						  FU_FIRMWARE_BUILDER_FLAG_NONE,
						  &error);
	g_assert_no_error(error);
	g_assert_true(ret);
}

int
main(int argc, char **argv)
{
	(void)g_setenv("G_TEST_SRCDIR", SRCDIR, FALSE);
	g_test_init(&argc, &argv, NULL);
	g_type_ensure(FU_TYPE_PARADE_TP_FIRMWARE);
	g_test_add_func("/parade-tp/firmware/json", fu_parade_tp_firmware_json_func);
	return g_test_run();
}
