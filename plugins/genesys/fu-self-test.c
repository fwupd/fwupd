/*
 * Copyright 2026 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-context-private.h"
#include "fu-device-private.h"
#include "fu-genesys-usbhub-device.h"
#include "fu-genesys-usbhub-firmware.h"

/* build a minimal GL3523 hub image with optional brand project tool string */
static GBytes *
fu_genesys_usbhub_firmware_test_build(FuGenesysTsVersion ts_version,
				      const gchar *ic_type,
				      const gchar *project)
{
	gboolean ret;
	g_autoptr(FuFirmware) firmware = g_object_new(FU_TYPE_GENESYS_USBHUB_FIRMWARE, NULL);
	g_autoptr(FwupdJsonObject) json_obj = fwupd_json_object_new();
	g_autoptr(GBytes) fw = NULL;
	g_autoptr(GError) error = NULL;

	fwupd_json_object_add_string(json_obj,
				     "tool_string_version",
				     fu_genesys_ts_version_to_string(ts_version));
	fwupd_json_object_add_string(json_obj, "mask_project_code", "ABCD");
	fwupd_json_object_add_string(json_obj, "mask_project_ic_type", ic_type);
	if (project != NULL)
		fwupd_json_object_add_string(json_obj, "brand_project", project);
	ret = fu_firmware_build(firmware, json_obj, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	fw = fu_firmware_write(firmware, &error);
	g_assert_no_error(error);
	g_assert_nonnull(fw);
	return g_steal_pointer(&fw);
}

static void
fu_genesys_usbhub_firmware_json_func(void)
{
	gboolean ret;
	g_autofree gchar *filename = NULL;
	g_autoptr(GError) error = NULL;

	filename = g_test_build_filename(G_TEST_DIST, "tests", "genesys-usbhub.builder.json", NULL);
	ret = fu_firmware_roundtrip_from_filename(filename,
						  NULL,
						  FU_FIRMWARE_BUILDER_FLAG_NONE,
						  &error);
	g_assert_no_error(error);
	g_assert_true(ret);
}

static void
fu_genesys_usbhub_firmware_brand_project_func(void)
{
	gboolean ret;
	const gchar *tmp;
	g_autoptr(FuFirmware) firmware = g_object_new(FU_TYPE_GENESYS_USBHUB_FIRMWARE, NULL);
	g_autoptr(GBytes) fw = NULL;
	g_autoptr(GError) error = NULL;

	fw = fu_genesys_usbhub_firmware_test_build(FU_GENESYS_TS_VERSION_BRAND_PROJECT,
						   "352310",
						   "MYPROJECT");
	ret = fu_firmware_parse_bytes(firmware, fw, 0x0, FU_FIRMWARE_PARSE_FLAG_NO_SEARCH, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	tmp = fu_genesys_usbhub_firmware_get_brand_project(FU_GENESYS_USBHUB_FIRMWARE(firmware));
	g_assert_cmpstr(tmp, ==, "MYPROJECT");
	tmp = fu_genesys_usbhub_firmware_get_mask_project_ic_type(
	    FU_GENESYS_USBHUB_FIRMWARE(firmware));
	g_assert_cmpstr(tmp, ==, "352310");
}

static void
fu_genesys_usbhub_firmware_brand_project_old_func(void)
{
	gboolean ret;
	const gchar *tmp;
	g_autoptr(FuFirmware) firmware = g_object_new(FU_TYPE_GENESYS_USBHUB_FIRMWARE, NULL);
	g_autoptr(GBytes) fw = NULL;
	g_autoptr(GError) error = NULL;

	/* tool string too old to have a project, so it should be ignored */
	fw = fu_genesys_usbhub_firmware_test_build(FU_GENESYS_TS_VERSION_DYNAMIC_13_BYTE,
						   "352310",
						   "MYPROJECT");
	ret = fu_firmware_parse_bytes(firmware, fw, 0x0, FU_FIRMWARE_PARSE_FLAG_NO_SEARCH, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	tmp = fu_genesys_usbhub_firmware_get_brand_project(FU_GENESYS_USBHUB_FIRMWARE(firmware));
	g_assert_null(tmp);
	tmp = fu_genesys_usbhub_firmware_get_mask_project_ic_type(
	    FU_GENESYS_USBHUB_FIRMWARE(firmware));
	g_assert_cmpstr(tmp, ==, "352310");
}

static void
fu_genesys_usbhub_device_strict_project_check_func(void)
{
	gboolean ret;
	g_autoptr(FuContext) ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_QUIRKS);
	g_autoptr(FuDevice) device = NULL;
	g_autoptr(FuFirmware) firmware = g_object_new(FU_TYPE_GENESYS_USBHUB_FIRMWARE, NULL);
	g_autoptr(GBytes) fw = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GError) error2 = NULL;

	fw = fu_genesys_usbhub_firmware_test_build(FU_GENESYS_TS_VERSION_BRAND_PROJECT,
						   "352310",
						   "MYPROJECT");
	ret = fu_firmware_parse_bytes(firmware, fw, 0x0, FU_FIRMWARE_PARSE_FLAG_NO_SEARCH, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* device has no project, so the strict check must refuse the firmware */
	device = g_object_new(FU_TYPE_GENESYS_USBHUB_DEVICE, "context", ctx, NULL);
	fu_device_add_private_flag(device, FU_GENESYS_USBHUB_FLAG_VERIFY_PROJECT);
	ret = fu_device_check_firmware(device, firmware, FU_FIRMWARE_PARSE_FLAG_NONE, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE);
	g_assert_nonnull(strstr(error->message, "PROJECT"));
	g_assert_false(ret);

	/* without the flag the project is not checked, and it fails later for another reason */
	fu_device_remove_private_flag(device, FU_GENESYS_USBHUB_FLAG_VERIFY_PROJECT);
	ret = fu_device_check_firmware(device, firmware, FU_FIRMWARE_PARSE_FLAG_NONE, &error2);
	g_assert_error(error2, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
	g_assert_null(strstr(error2->message, "PROJECT"));
	g_assert_false(ret);

	/* when both device and firmware lack a project, verify-project must still fail closed */
	{
		g_autoptr(FuFirmware) fw_noproj =
		    g_object_new(FU_TYPE_GENESYS_USBHUB_FIRMWARE, NULL);
		g_autoptr(GBytes) blob_noproj =
		    fu_genesys_usbhub_firmware_test_build(FU_GENESYS_TS_VERSION_DYNAMIC_13_BYTE,
							  "352310",
							  NULL);
		g_autoptr(GError) error3 = NULL;

		ret = fu_firmware_parse_bytes(fw_noproj,
					      blob_noproj,
					      0x0,
					      FU_FIRMWARE_PARSE_FLAG_NO_SEARCH,
					      &error3);
		g_assert_no_error(error3);
		g_assert_true(ret);
		fu_device_add_private_flag(device, FU_GENESYS_USBHUB_FLAG_VERIFY_PROJECT);
		ret = fu_device_check_firmware(device,
					       fw_noproj,
					       FU_FIRMWARE_PARSE_FLAG_NONE,
					       &error3);
		g_assert_error(error3, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE);
		g_assert_false(ret);
	}
}

static void
fu_genesys_usbhub_device_proxy_required_func(void)
{
	g_autoptr(FuDevice) hub = g_object_new(FU_TYPE_GENESYS_USBHUB_DEVICE, NULL);
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GError) error = NULL;
	FuDeviceClass *klass = FU_DEVICE_GET_CLASS(hub);

	/* proxy-required never falls back to USB control pipe when proxy is missing */
	fu_device_add_private_flag(hub, FU_GENESYS_USBHUB_FLAG_PROXY_REQUIRED);
	g_assert_false(klass->detach(hub, progress, &error));
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
	g_clear_error(&error);
	g_assert_false(klass->attach(hub, progress, &error));
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
	g_clear_error(&error);
}

static void
fu_genesys_usbhub_device_bank_code_size_func(void)
{
	g_autoptr(GError) error = NULL;

	/* flash code-size bounds */
	g_assert_false(fu_genesys_usbhub_device_validate_bank_code_size(0, 0xB000, &error));
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA);
	g_clear_error(&error);
	g_assert_false(fu_genesys_usbhub_device_validate_bank_code_size(0xC000, 0xB000, &error));
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA);
	g_clear_error(&error);
	g_assert_true(fu_genesys_usbhub_device_validate_bank_code_size(0x6000, 0xB000, &error));
	g_assert_no_error(error);
}

static void
fu_genesys_usbhub_device_bank_state_func(void)
{
	g_autoptr(GError) err_sig =
	    g_error_new_literal(FWUPD_ERROR, FWUPD_ERROR_SIGNATURE_INVALID, "corrupt bank header");
	g_autoptr(GError) err_io =
	    g_error_new_literal(FWUPD_ERROR, FWUPD_ERROR_READ, "USB transfer failed");
	g_autoptr(GBytes) good_fw =
	    fu_genesys_usbhub_firmware_test_build(FU_GENESYS_TS_VERSION_BRAND_PROJECT,
						  "352510",
						  "LNV_P34WD40_L10");
	g_autoptr(GByteArray) bad_fw = g_byte_array_new();

	/* bank state classification from error and checksum */
	g_assert_cmpint(fu_genesys_usbhub_device_bank_state_from_error(err_sig),
			==,
			FU_GENESYS_USBHUB_BANK_STATE_INVALID);
	g_assert_cmpint(fu_genesys_usbhub_device_bank_state_from_error(err_io),
			==,
			FU_GENESYS_USBHUB_BANK_STATE_UNKNOWN);
	g_assert_cmpint(
	    fu_genesys_usbhub_device_bank_state_from_image(g_bytes_get_data(good_fw, NULL),
							   g_bytes_get_size(good_fw)),
	    ==,
	    FU_GENESYS_USBHUB_BANK_STATE_VALID);

	g_byte_array_append(bad_fw, g_bytes_get_data(good_fw, NULL), g_bytes_get_size(good_fw));
	bad_fw->data[bad_fw->len - 1] ^= 0xFF;
	g_assert_cmpint(fu_genesys_usbhub_device_bank_state_from_image(bad_fw->data, bad_fw->len),
			==,
			FU_GENESYS_USBHUB_BANK_STATE_INVALID);
}

static void
fu_genesys_usbhub_device_select_update_bank_func(void)
{
	gboolean backup_bank1 = FALSE;
	FuGenesysBank bank1_valid = {
	    .state = FU_GENESYS_USBHUB_BANK_STATE_VALID,
	    .version = 0x0000,
	};
	FuGenesysBank bank2_invalid = {
	    .state = FU_GENESYS_USBHUB_BANK_STATE_INVALID,
	    .version = 0x0000,
	};
	FuGenesysBank bank1_invalid = {
	    .state = FU_GENESYS_USBHUB_BANK_STATE_INVALID,
	    .version = 0x0000,
	};
	FuGenesysBank bank2_valid = {
	    .state = FU_GENESYS_USBHUB_BANK_STATE_VALID,
	    .version = 0x8716,
	};

	/* dual-bank selection (GL3523 vs GL3525) */
	g_assert_false(fu_genesys_usbhub_device_select_update_bank2(TRUE,
								    &bank1_valid,
								    &bank2_invalid,
								    &backup_bank1));
	g_assert_true(backup_bank1);

	g_assert_false(fu_genesys_usbhub_device_select_update_bank2(TRUE,
								    &bank1_invalid,
								    &bank2_valid,
								    &backup_bank1));
	g_assert_false(backup_bank1);

	g_assert_true(fu_genesys_usbhub_device_select_update_bank2(FALSE,
								   &bank1_valid,
								   &bank2_invalid,
								   &backup_bank1));
	g_assert_false(backup_bank1);
}

static void
fu_genesys_usbhub_device_check_update_bank_func(void)
{
	g_autoptr(GError) error = NULL;

	/* sole valid bank erase protection & GL3525 newest-bank boot guard */
	g_assert_false(
	    fu_genesys_usbhub_device_check_update_bank(TRUE,
						       TRUE,
						       FALSE,
						       FU_GENESYS_USBHUB_BANK_STATE_VALID,
						       FU_GENESYS_USBHUB_BANK_STATE_INVALID,
						       0x8620,
						       0x0000,
						       FALSE,
						       0x8625,
						       &error));
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
	g_clear_error(&error);

	g_assert_false(
	    fu_genesys_usbhub_device_check_update_bank(TRUE,
						       TRUE,
						       TRUE,
						       FU_GENESYS_USBHUB_BANK_STATE_VALID,
						       FU_GENESYS_USBHUB_BANK_STATE_VALID,
						       0x8625,
						       0x8620,
						       TRUE,
						       0x8621,
						       &error));
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
	g_clear_error(&error);
}

int
main(int argc, char **argv)
{
	(void)g_setenv("G_TEST_SRCDIR", SRCDIR, FALSE);
	g_test_init(&argc, &argv, NULL);
	g_type_ensure(FU_TYPE_GENESYS_USBHUB_FIRMWARE);
	g_test_add_func("/genesys/usbhub-firmware/json", fu_genesys_usbhub_firmware_json_func);
	g_test_add_func("/genesys/usbhub-firmware/brand-project",
			fu_genesys_usbhub_firmware_brand_project_func);
	g_test_add_func("/genesys/usbhub-firmware/brand-project-old",
			fu_genesys_usbhub_firmware_brand_project_old_func);
	g_test_add_func("/genesys/usbhub-device/strict-project-check",
			fu_genesys_usbhub_device_strict_project_check_func);
	g_test_add_func("/genesys/usbhub-device/proxy-required",
			fu_genesys_usbhub_device_proxy_required_func);
	g_test_add_func("/genesys/usbhub-device/bank-code-size",
			fu_genesys_usbhub_device_bank_code_size_func);
	g_test_add_func("/genesys/usbhub-device/bank-state",
			fu_genesys_usbhub_device_bank_state_func);
	g_test_add_func("/genesys/usbhub-device/select-update-bank",
			fu_genesys_usbhub_device_select_update_bank_func);
	g_test_add_func("/genesys/usbhub-device/check-update-bank",
			fu_genesys_usbhub_device_check_update_bank_func);
	return g_test_run();
}
