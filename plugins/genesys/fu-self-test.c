/*
 * Copyright 2026 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-context-private.h"
#include "fu-device-private.h"
#include "fu-genesys-common.h"
#include "fu-genesys-mst9u-device.h"
#include "fu-genesys-scaler-device.h"
#include "fu-genesys-scaler-firmware.h"
#include "fu-genesys-usbhub-device.h"
#include "fu-genesys-usbhub-firmware.h"
#include "fu-genesys-usbhub-struct.h"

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
}

/* a minimal image in the HP MST9U layout: code | signature | key ^ mstar | MTK_RSA_HEADER ^ mstar
 */
static guint8 *
fu_genesys_scaler_firmware_mtk_test_build(FuGenesysPublicKey *key, gsize *imgsz)
{
	const gsize marker_offset = 0x1FFE0;
	const gsize info_offset = 0x20000;
	const gsize codesz = 0x21000;
	const gsize sigsz = 0x100;
	gboolean ret;
	gsize keyoff;
	g_autoptr(FuStructGenesysScalerBankMarker) st_marker =
	    fu_struct_genesys_scaler_bank_marker_new();
	g_autoptr(FuStructGenesysScalerBankInfo) st_info = fu_struct_genesys_scaler_bank_info_new();
	g_autoptr(FuStructGenesysScalerMtkHeader) st_mtk =
	    fu_struct_genesys_scaler_mtk_header_new();
	g_autoptr(GByteArray) img = g_byte_array_new();
	g_autoptr(GError) error = NULL;

	/* code, with the sBoot marker and the bank info where the flash has them */
	for (gsize i = 0; i < marker_offset; i++)
		fu_byte_array_append_uint8(img, (guint8)(i * 7));
	g_byte_array_append(img, st_marker->buf->data, st_marker->buf->len);
	fu_byte_array_set_size(img, info_offset, 0x0);
	fu_struct_genesys_scaler_bank_info_set_signature_offset(st_info, codesz - 4);
	ret = fu_struct_genesys_scaler_bank_info_set_date(st_info, "20230725", &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_struct_genesys_scaler_bank_info_set_panel_rev(st_info, "IIM251", &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_byte_array_append(img, st_info->buf->data, st_info->buf->len);
	for (gsize i = img->len; i < codesz + sigsz; i++)
		fu_byte_array_append_uint8(img, (guint8)(i * 7));

	/* trailer */
	keyoff = img->len;
	memcpy(key->N, "N = ED6E1D2C", 12); /* nocheck:blocked */
	memcpy(key->E, "E = 010001", 10);   /* nocheck:blocked */
	g_byte_array_append(img, (const guint8 *)key, sizeof(*key));
	ret = fu_struct_genesys_scaler_mtk_header_set_model_name(st_mtk, "HP U28 4K", &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_byte_array_append(img, st_mtk->buf->data, st_mtk->buf->len);
	fu_genesys_scaler_firmware_xor_mstar(img->data + keyoff, img->len - keyoff);

	*imgsz = img->len;
	return g_byte_array_free(g_steal_pointer(&img), FALSE);
}

static void
fu_genesys_scaler_firmware_mtk_func(void)
{
	const gsize hdrsz = 0x100;
	gboolean ret;
	gsize imgsz = 0;
	FuGenesysPublicKey key = {0};
	g_autofree guint8 *img = fu_genesys_scaler_firmware_mtk_test_build(&key, &imgsz);
	g_autoptr(FuFirmware) firmware = g_object_new(FU_TYPE_GENESYS_SCALER_FIRMWARE, NULL);
	g_autoptr(FuFirmware) firmware_mtk = NULL;
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GBytes) blob_key = NULL;
	g_autoptr(GBytes) blob_payload = NULL;
	g_autoptr(GBytes) blob_written = NULL;
	g_autoptr(GError) error = NULL;

	blob = g_bytes_new(img, imgsz);

	ret = fu_firmware_parse_bytes(firmware, blob, 0x0, FU_FIRMWARE_PARSE_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	firmware_mtk =
	    fu_firmware_get_image_by_id(firmware, FU_GENESYS_SCALER_FIRMWARE_ID_MTK, &error);
	g_assert_no_error(error);
	g_assert_nonnull(firmware_mtk);

	/* the flash keeps everything but the header, with the key still XORed */
	blob_payload = fu_firmware_get_image_by_id_bytes(firmware, FU_FIRMWARE_ID_PAYLOAD, &error);
	g_assert_no_error(error);
	g_assert_cmpint(g_bytes_get_size(blob_payload), ==, imgsz - hdrsz);
	g_assert_cmpmem(g_bytes_get_data(blob_payload, NULL), imgsz - hdrsz, img, imgsz - hdrsz);

	/* the key is compared in plain text */
	blob_key = fu_firmware_get_image_by_id_bytes(firmware, FU_FIRMWARE_ID_SIGNATURE, &error);
	g_assert_no_error(error);
	g_assert_cmpmem(g_bytes_get_data(blob_key, NULL),
			g_bytes_get_size(blob_key),
			&key,
			sizeof(key));

	blob_written = fu_firmware_write(firmware, &error);
	g_assert_no_error(error);
	g_assert_cmpmem(g_bytes_get_data(blob_written, NULL),
			g_bytes_get_size(blob_written),
			img,
			imgsz);
}

/* HP writes the older bank, and bank B when both hold the same version */
static void
fu_genesys_mst9u_device_bank_func(void)
{
	g_assert_cmpint(fu_genesys_mst9u_device_write_bank(111, 111), ==, 1);
	g_assert_cmpint(fu_genesys_mst9u_device_write_bank(251, 111), ==, 1);
	g_assert_cmpint(fu_genesys_mst9u_device_write_bank(111, 251), ==, 0);
	g_assert_cmpint(fu_genesys_mst9u_device_write_bank(0, 251), ==, 0);
	g_assert_cmpint(fu_genesys_mst9u_device_write_bank(251, 0), ==, 1);

	/* the running bank is the one with the panel revision the scaler reports */
	g_assert_cmpint(fu_genesys_mst9u_device_running_bank(111, 251, 111, FALSE), ==, 0);
	g_assert_cmpint(fu_genesys_mst9u_device_running_bank(251, 111, 111, FALSE), ==, 1);
	g_assert_cmpint(fu_genesys_mst9u_device_running_bank(111, 251, 200, FALSE), ==, -1);

	/* the same revision in both banks only tells us when they hold the same image */
	g_assert_cmpint(fu_genesys_mst9u_device_running_bank(251, 251, 251, FALSE), ==, -1);
	g_assert_cmpint(fu_genesys_mst9u_device_running_bank(251, 251, 251, TRUE), ==, 0);
}

static void
fu_genesys_mst9u_device_prepare_func(void)
{
	struct {
		guint32 offset;
		guint32 value;
		gint code; /* FwupdError, or 0 */
	} cases[] = {
	    {0x0, 0x0, 0},				   /* as built */
	    {0x1FFE0, 0x0, FWUPD_ERROR_INVALID_DATA},	   /* no sBoot marker */
	    {0x20020, 0x100, FWUPD_ERROR_INVALID_DATA},	   /* signature in sBoot */
	    {0x20020, 0x1F0000, FWUPD_ERROR_INVALID_DATA}, /* signature past the image area */
	    {0x20020, 0x21000, FWUPD_ERROR_INVALID_FILE},  /* size disagrees with the file */
	};
	g_autoptr(FuContext) ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_QUIRKS);

	for (guint i = 0; i < G_N_ELEMENTS(cases); i++) {
		gsize imgsz = 0;
		FuGenesysPublicKey key = {0};
		g_autofree guint8 *img = fu_genesys_scaler_firmware_mtk_test_build(&key, &imgsz);
		g_autoptr(FuDevice) device = NULL;
		g_autoptr(FuFirmware) firmware = NULL;
		g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
		g_autoptr(GBytes) blob = NULL;
		g_autoptr(GError) error = NULL;
		g_autoptr(FuInputStream) stream = NULL;

		if (cases[i].offset != 0x0)
			fu_memwrite_uint32(img + cases[i].offset, cases[i].value, G_LITTLE_ENDIAN);
		blob = g_bytes_new(img, imgsz);
		stream = FWUPD_INPUT_STREAM(fwupd_memory_input_stream_new_from_bytes(blob));
		device = g_object_new(FU_TYPE_GENESYS_MST9U_DEVICE, "context", ctx, NULL);
		firmware = fu_device_prepare_firmware(device,
						      stream,
						      progress,
						      FU_FIRMWARE_PARSE_FLAG_NONE,
						      &error);
		if (cases[i].code == 0) {
			g_assert_no_error(error);
			g_assert_nonnull(firmware);
		} else {
			g_assert_error(error, FWUPD_ERROR, cases[i].code);
			g_assert_null(firmware);
		}
	}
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
	g_test_add_func("/genesys/scaler-firmware/mtk", fu_genesys_scaler_firmware_mtk_func);
	g_test_add_func("/genesys/mst9u-device/bank", fu_genesys_mst9u_device_bank_func);
	g_test_add_func("/genesys/mst9u-device/prepare", fu_genesys_mst9u_device_prepare_func);
	return g_test_run();
}
