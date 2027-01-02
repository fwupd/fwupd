/*
 * Copyright 2027 Eugene Savelov <savelov@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-context-private.h"
#include "fu-device-private.h"
#include "fu-goodix-tls-device.h"
#include "fu-goodix-tls-firmware.h"

static FuFirmware *
fu_goodix_tls_firmware_test_parse(const gchar *str, GError **error)
{
	g_autoptr(FuFirmware) firmware = g_object_new(FU_TYPE_GOODIX_TLS_FIRMWARE, NULL);
	g_autoptr(GByteArray) buf = g_byte_array_new();
	g_autoptr(GBytes) blob = NULL;

	fu_byte_array_set_size(buf, 0x100, 0xFF);
	g_byte_array_append(buf, (const guint8 *)str, strlen(str));
	blob = g_bytes_new(buf->data, buf->len);
	if (!fu_firmware_parse_bytes(firmware, blob, 0x0, FU_FIRMWARE_PARSE_FLAG_NONE, error))
		return NULL;
	return g_steal_pointer(&firmware);
}

static void
fu_goodix_tls_firmware_single_func(void)
{
	g_autoptr(FuFirmware) firmware = NULL;
	g_autoptr(GError) error = NULL;

	firmware = fu_goodix_tls_firmware_test_parse("5\"GF3268_RTSEC_APP_10037", &error);
	g_assert_no_error(error);
	g_assert_nonnull(firmware);
	g_assert_cmpstr(fu_firmware_get_version(firmware), ==, "10037");
	g_assert_cmpint(fu_firmware_get_version_raw(firmware), ==, 10037);
	g_assert_true(
	    fu_goodix_tls_firmware_has_name(FU_GOODIX_TLS_FIRMWARE(firmware), "GF3268_RTSEC_APP"));
	g_assert_false(
	    fu_goodix_tls_firmware_has_name(FU_GOODIX_TLS_FIRMWARE(firmware), "GF3208_RTSEC_APP"));
}

static void
fu_goodix_tls_firmware_patch_func(void)
{
	const guint8 patch[] = {0x12, 0x34};
	g_autoptr(FuFirmware) firmware = NULL;
	g_autoptr(GBytes) blob_patch = g_bytes_new_static(patch, sizeof(patch));
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GError) error = NULL;

	firmware = fu_goodix_tls_firmware_test_parse("5\"GF3268_RTSEC_APP_10037", &error);
	g_assert_no_error(error);
	g_assert_nonnull(firmware);

	/* the payload has to be preserved */
	fu_firmware_add_patch(firmware, 0x10, blob_patch);
	blob = fu_firmware_write(firmware, &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob);
	g_assert_cmpint(g_bytes_get_size(blob), ==, 0x100 + strlen("5\"GF3268_RTSEC_APP_10037"));
	g_assert_cmpint(((const guint8 *)g_bytes_get_data(blob, NULL))[0x0F], ==, 0xFF);
	g_assert_cmpint(((const guint8 *)g_bytes_get_data(blob, NULL))[0x10], ==, 0x12);
	g_assert_cmpint(((const guint8 *)g_bytes_get_data(blob, NULL))[0x11], ==, 0x34);
	g_assert_cmpint(((const guint8 *)g_bytes_get_data(blob, NULL))[0x12], ==, 0xFF);
}

static void
fu_goodix_tls_firmware_patch_invalid_func(void)
{
	const guint8 patch[] = {0x12, 0x34};
	g_autoptr(FuFirmware) firmware = NULL;
	g_autoptr(GBytes) blob_patch = g_bytes_new_static(patch, sizeof(patch));
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GError) error = NULL;

	firmware = fu_goodix_tls_firmware_test_parse("5\"GF3268_RTSEC_APP_10037", &error);
	g_assert_no_error(error);
	g_assert_nonnull(firmware);

	/* the last byte of the patch is outside the image */
	fu_firmware_add_patch(firmware,
			      0x100 + strlen("5\"GF3268_RTSEC_APP_10037") - 1,
			      blob_patch);
	blob = fu_firmware_write(firmware, &error);
	g_assert_nonnull(error);
	g_assert_null(blob);
}

static void
fu_goodix_tls_firmware_multiple_func(void)
{
	g_autoptr(FuFirmware) firmware = NULL;
	g_autoptr(GError) error = NULL;

	firmware =
	    fu_goodix_tls_firmware_test_parse("GF3208_RTSEC_APP_10062 GF3268_RTSEC_APP_10062",
					      &error);
	g_assert_no_error(error);
	g_assert_nonnull(firmware);
	g_assert_cmpstr(fu_firmware_get_version(firmware), ==, "10062");
	g_assert_true(
	    fu_goodix_tls_firmware_has_name(FU_GOODIX_TLS_FIRMWARE(firmware), "GF3208_RTSEC_APP"));
	g_assert_true(
	    fu_goodix_tls_firmware_has_name(FU_GOODIX_TLS_FIRMWARE(firmware), "GF3268_RTSEC_APP"));
}

static void
fu_goodix_tls_firmware_invalid_func(void)
{
	const gchar *strs[] = {
	    "",
	    "MILAN_RTSEC_IAP_10013",
	    "GF3268_RTSEC_APP_100",
	    "GF3268_RTSEC_APP_ABCDE",
	    "GF3208_RTSEC_APP_10062 GF3268_RTSEC_APP_10037",
	};
	for (guint i = 0; i < G_N_ELEMENTS(strs); i++) {
		g_autoptr(FuFirmware) firmware = NULL;
		g_autoptr(GError) error = NULL;
		firmware = fu_goodix_tls_firmware_test_parse(strs[i], &error);
		g_assert_nonnull(error);
		g_assert_null(firmware);
	}
}

static void
fu_goodix_tls_firmware_json_func(void)
{
	gboolean ret;
	g_autofree gchar *filename = NULL;
	g_autoptr(GError) error = NULL;

	filename = g_test_build_filename(G_TEST_DIST, "tests", "goodix-tls.builder.json", NULL);
	ret = fu_firmware_roundtrip_from_filename(filename,
						  "5e33da1f970ebe513763af9ad31aa77a26c14d7c",
						  FU_FIRMWARE_BUILDER_FLAG_NONE,
						  &error);
	g_assert_no_error(error);
	g_assert_true(ret);
}

/* an emulated device without any events fails on the first transfer */
static FuDevice *
fu_goodix_tls_device_test_new(FuContext *ctx)
{
	FuDevice *device = g_object_new(FU_TYPE_GOODIX_TLS_DEVICE, "context", ctx, NULL);
	fu_device_add_flag(device, FWUPD_DEVICE_FLAG_EMULATED);
	return device;
}

static void
fu_goodix_tls_device_wrapped_psk_func(void)
{
#ifdef HAVE_GNUTLS
	g_autofree gchar *checksum = NULL;
	g_autoptr(GByteArray) buf = NULL;
	g_autoptr(GError) error = NULL;

	/* the same value as used by all the existing free software */
	buf = fu_goodix_tls_device_build_wrapped_psk(&error);
	g_assert_no_error(error);
	g_assert_nonnull(buf);
	g_assert_cmpint(buf->len, ==, 96);
	checksum = g_compute_checksum_for_data(G_CHECKSUM_SHA256, buf->data, buf->len);
	g_assert_cmpstr(checksum,
			==,
			"ba1a86037c1d3c71c3af344955bd69a9a9861d9e911fa24985b677e8dbd72d43");
#else
	g_test_skip("no GnuTLS support");
#endif
}

static void
fu_goodix_tls_device_no_quirk_func(void)
{
	gboolean ret;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuDevice) device = fu_goodix_tls_device_test_new(ctx);
	g_autoptr(FuFirmware) firmware = NULL;
	g_autoptr(GError) error = NULL;

	firmware = fu_goodix_tls_firmware_test_parse("5\"GF3268_RTSEC_APP_10037", &error);
	g_assert_no_error(error);
	g_assert_nonnull(firmware);

	/* the sensor type is not known */
	ret = fu_device_check_firmware(device, firmware, FU_FIRMWARE_PARSE_FLAG_NONE, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
	g_assert_false(ret);
}

static void
fu_goodix_tls_device_bootloader_func(void)
{
	gboolean ret;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuDevice) device = fu_goodix_tls_device_test_new(ctx);
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GError) error = NULL;

	/* an interrupted update might have left some blocks, so this has to talk to the device */
	fu_device_add_flag(device, FWUPD_DEVICE_FLAG_IS_BOOTLOADER);
	ret = fu_device_detach_full(device, progress, &error);
#ifdef HAVE_GNUTLS
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_FOUND);
#else
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
#endif
	g_assert_false(ret);
	g_assert_false(fu_device_has_flag(device, FWUPD_DEVICE_FLAG_WAIT_FOR_REPLUG));
	g_clear_error(&error);

	/* the daemon does this after a failed write, and the device must not be restarted */
	ret = fu_device_attach_full(device, progress, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_false(fu_device_has_flag(device, FWUPD_DEVICE_FLAG_WAIT_FOR_REPLUG));
}

static void
fu_goodix_tls_device_runtime_func(void)
{
	gboolean ret;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuDevice) device = fu_goodix_tls_device_test_new(ctx);
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GError) error = NULL;

	/* already running */
	ret = fu_device_attach_full(device, progress, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* this has to talk to the device */
	ret = fu_device_detach_full(device, progress, &error);
#ifdef HAVE_GNUTLS
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_FOUND);
#else
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
#endif
	g_assert_false(ret);
	g_assert_false(fu_device_has_flag(device, FWUPD_DEVICE_FLAG_WAIT_FOR_REPLUG));
}

int
main(int argc, char **argv)
{
	(void)g_setenv("G_TEST_SRCDIR", SRCDIR, FALSE);
	g_test_init(&argc, &argv, NULL);
	g_type_ensure(FU_TYPE_GOODIX_TLS_FIRMWARE);
	g_test_add_func("/goodix-tls/firmware/json", fu_goodix_tls_firmware_json_func);
	g_test_add_func("/goodix-tls/firmware/single", fu_goodix_tls_firmware_single_func);
	g_test_add_func("/goodix-tls/firmware/patch", fu_goodix_tls_firmware_patch_func);
	g_test_add_func("/goodix-tls/firmware/patch-invalid",
			fu_goodix_tls_firmware_patch_invalid_func);
	g_test_add_func("/goodix-tls/firmware/multiple", fu_goodix_tls_firmware_multiple_func);
	g_test_add_func("/goodix-tls/firmware/invalid", fu_goodix_tls_firmware_invalid_func);
	g_test_add_func("/goodix-tls/device/wrapped-psk", fu_goodix_tls_device_wrapped_psk_func);
	g_test_add_func("/goodix-tls/device/no-quirk", fu_goodix_tls_device_no_quirk_func);
	g_test_add_func("/goodix-tls/device/bootloader", fu_goodix_tls_device_bootloader_func);
	g_test_add_func("/goodix-tls/device/runtime", fu_goodix_tls_device_runtime_func);
	return g_test_run();
}
