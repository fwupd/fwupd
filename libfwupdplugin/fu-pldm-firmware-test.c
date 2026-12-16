/*
 * Copyright 2026 Advanced Micro Devices Inc.
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later OR MIT
 */

#include "config.h"

#include <fwupdplugin.h>

#define FU_PLDM_TEST_PAYLOAD	"PAYLOAD!"
#define FU_PLDM_TEST_PAYLOAD_SZ 8

static GBytes *
fu_pldm_firmware_test_build_package(guint8 format_revision, const gchar *pkg_version)
{
	g_autoptr(FuFirmware) firmware = fu_pldm_firmware_new();
	g_autoptr(FuFirmware) img = fu_pldm_image_new();
	g_autoptr(GBytes) payload =
	    g_bytes_new_static(FU_PLDM_TEST_PAYLOAD, FU_PLDM_TEST_PAYLOAD_SZ);
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GError) error = NULL;
	gboolean ret;

	fu_pldm_firmware_set_format_revision(FU_PLDM_FIRMWARE(firmware), format_revision);
	fu_firmware_set_version(firmware, pkg_version);

	fu_firmware_set_idx(img, 0x0001);
	fu_firmware_set_version(img, "comp1");
	fu_firmware_set_bytes(img, payload);
	fu_pldm_image_set_classification(FU_PLDM_IMAGE(img),
					 FU_PLDM_COMPONENT_CLASSIFICATION_FIRMWARE);
	fu_pldm_image_set_comparison_stamp(FU_PLDM_IMAGE(img), G_MAXUINT32);
	ret = fu_firmware_add_image(firmware, img, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	blob = fu_firmware_write(firmware, &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob);
	return g_steal_pointer(&blob);
}

static void
fu_pldm_firmware_parse_func(void)
{
	gboolean ret;
	g_autoptr(FuFirmware) firmware = fu_pldm_firmware_new();
	g_autoptr(FuFirmware) img = NULL;
	g_autoptr(GBytes) blob = fu_pldm_firmware_test_build_package(0x01, "1.0");
	g_autoptr(GBytes) img_blob = NULL;
	g_autoptr(GError) error = NULL;

	ret = fu_firmware_parse_bytes(firmware, blob, 0x0, FU_FIRMWARE_PARSE_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* package version string */
	g_assert_cmpstr(fu_firmware_get_version(firmware), ==, "1.0");
	g_assert_cmpuint(fu_pldm_firmware_get_format_revision(FU_PLDM_FIRMWARE(firmware)),
			 ==,
			 0x01);

	/* one component image, exposed as a child FuPldmImage */
	img = fu_firmware_get_image_by_idx(firmware, 0x1, &error);
	g_assert_no_error(error);
	g_assert_nonnull(img);
	g_assert_true(FU_IS_PLDM_IMAGE(img));
	g_assert_cmpstr(fu_firmware_get_version(img), ==, "comp1");
	g_assert_cmpuint(fu_pldm_image_get_classification(FU_PLDM_IMAGE(img)),
			 ==,
			 FU_PLDM_COMPONENT_CLASSIFICATION_FIRMWARE);
	g_assert_cmpuint(fu_pldm_image_get_comparison_stamp(FU_PLDM_IMAGE(img)), ==, G_MAXUINT32);
	img_blob = fu_firmware_get_bytes(img, &error);
	g_assert_no_error(error);
	g_assert_nonnull(img_blob);
	g_assert_cmpuint(g_bytes_get_size(img_blob), ==, FU_PLDM_TEST_PAYLOAD_SZ);
}

static void
fu_pldm_firmware_bad_checksum_func(void)
{
	gboolean ret;
	g_autoptr(FuFirmware) firmware1 = fu_pldm_firmware_new();
	g_autoptr(FuFirmware) firmware2 = fu_pldm_firmware_new();
	g_autoptr(GBytes) blob_orig = fu_pldm_firmware_test_build_package(0x01, "1.0");
	g_autoptr(GByteArray) buf = g_byte_array_new();
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GError) error = NULL;

	fu_byte_array_append_bytes(buf, blob_orig);
	/* corrupt a byte covered by the header checksum */
	buf->data[36] = 'X';
	blob = g_bytes_new(buf->data, buf->len);

	/* rejected without the flag */
	ret = fu_firmware_parse_bytes(firmware1, blob, 0x0, FU_FIRMWARE_PARSE_FLAG_NONE, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA);
	g_assert_false(ret);
	g_clear_error(&error);

	/* accepted when the checksum is ignored */
	ret = fu_firmware_parse_bytes(firmware2,
				      blob,
				      0x0,
				      FU_FIRMWARE_PARSE_FLAG_IGNORE_CHECKSUM,
				      &error);
	g_assert_no_error(error);
	g_assert_true(ret);
}

static void
fu_pldm_firmware_bad_magic_func(void)
{
	gboolean ret;
	g_autoptr(FuFirmware) firmware = fu_pldm_firmware_new();
	g_autoptr(GBytes) blob_orig = fu_pldm_firmware_test_build_package(0x01, "1.0");
	g_autoptr(GByteArray) buf = g_byte_array_new();
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GError) error = NULL;

	fu_byte_array_append_bytes(buf, blob_orig);
	/* corrupt the PackageHeaderIdentifier UUID */
	buf->data[0] = 0x00;
	blob = g_bytes_new(buf->data, buf->len);

	ret = fu_firmware_parse_bytes(firmware, blob, 0x0, FU_FIRMWARE_PARSE_FLAG_NONE, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE);
	g_assert_false(ret);
}

/* a DSP0267 1.3.0 package must parse, including ReferenceManifestLength, downstream, opaque and
 * payload checksum */
static void
fu_pldm_firmware_revision_func(void)
{
	gboolean ret;
	g_autoptr(FuFirmware) firmware = fu_pldm_firmware_new();
	g_autoptr(FuFirmware) img = NULL;
	g_autoptr(GBytes) blob = fu_pldm_firmware_test_build_package(0x04, "1.3");
	g_autoptr(GError) error = NULL;

	ret = fu_firmware_parse_bytes(firmware, blob, 0x0, FU_FIRMWARE_PARSE_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpstr(fu_firmware_get_version(firmware), ==, "1.3");
	g_assert_cmpuint(fu_pldm_firmware_get_format_revision(FU_PLDM_FIRMWARE(firmware)),
			 ==,
			 0x04);

	img = fu_firmware_get_image_by_idx(firmware, 0x1, &error);
	g_assert_no_error(error);
	g_assert_nonnull(img);
	g_assert_cmpstr(fu_firmware_get_version(img), ==, "comp1");
}

static void
fu_pldm_firmware_bad_record_length_func(void)
{
	gboolean ret;
	g_autoptr(FuFirmware) firmware = fu_pldm_firmware_new();
	g_autoptr(GBytes) blob_orig = fu_pldm_firmware_test_build_package(0x01, "1.0");
	g_autoptr(GByteArray) buf = g_byte_array_new();
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GError) error = NULL;

	fu_byte_array_append_bytes(buf, blob_orig);
	/* truncate the device ID record_length below the fixed header size (offset 36 + 3 + 1 = 40)
	 */
	buf->data[40] = 0x02;
	buf->data[41] = 0x00;
	blob = g_bytes_new(buf->data, buf->len);

	ret = fu_firmware_parse_bytes(firmware,
				      blob,
				      0x0,
				      FU_FIRMWARE_PARSE_FLAG_IGNORE_CHECKSUM,
				      &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA);
	g_assert_false(ret);
}

static void
fu_pldm_firmware_revision_mismatch_func(void)
{
	gboolean ret;
	g_autoptr(FuFirmware) firmware = fu_pldm_firmware_new();
	g_autoptr(GBytes) blob_orig = fu_pldm_firmware_test_build_package(0x01, "1.0");
	g_autoptr(GByteArray) buf = g_byte_array_new();
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GError) error = NULL;

	/* the 1.0 identifier with the 1.1 PackageHeaderFormatRevision */
	fu_byte_array_append_bytes(buf, blob_orig);
	buf->data[16] = 0x02;
	blob = g_bytes_new(buf->data, buf->len);

	ret = fu_firmware_parse_bytes(firmware,
				      blob,
				      0x0,
				      FU_FIRMWARE_PARSE_FLAG_IGNORE_CHECKSUM,
				      &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA);
	g_assert_false(ret);
}

static void
fu_pldm_firmware_utf16_version_func(void)
{
	struct {
		FuPldmStringType kind;
		const gchar *version;
	} items[] = {
	    {FU_PLDM_STRING_TYPE_UTF16_LE, "\xe4\x89\x81"}, /* U+4241 */
	    {FU_PLDM_STRING_TYPE_UTF16_BE, "\xe4\x85\x82"}, /* U+4142 */
	    {FU_PLDM_STRING_TYPE_UTF16, "\xe4\x85\x82"},    /* no BOM, so big endian */
	};
	g_autoptr(GBytes) blob_orig = fu_pldm_firmware_test_build_package(0x01, "AB");

	for (guint i = 0; i < G_N_ELEMENTS(items); i++) {
		gboolean ret;
		g_autoptr(FuFirmware) firmware = fu_pldm_firmware_new();
		g_autoptr(GByteArray) buf = g_byte_array_new();
		g_autoptr(GBytes) blob = NULL;
		g_autoptr(GError) error = NULL;

		/* PackageVersionStringType */
		fu_byte_array_append_bytes(buf, blob_orig);
		buf->data[34] = items[i].kind;
		blob = g_bytes_new(buf->data, buf->len);

		ret = fu_firmware_parse_bytes(firmware,
					      blob,
					      0x0,
					      FU_FIRMWARE_PARSE_FLAG_IGNORE_CHECKSUM,
					      &error);
		g_assert_no_error(error);
		g_assert_true(ret);
		g_assert_cmpstr(fu_firmware_get_version(firmware), ==, items[i].version);
	}
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/fwupd/pldm-firmware/parse", fu_pldm_firmware_parse_func);
	g_test_add_func("/fwupd/pldm-firmware/bad-checksum", fu_pldm_firmware_bad_checksum_func);
	g_test_add_func("/fwupd/pldm-firmware/bad-magic", fu_pldm_firmware_bad_magic_func);
	g_test_add_func("/fwupd/pldm-firmware/revision", fu_pldm_firmware_revision_func);
	g_test_add_func("/fwupd/pldm-firmware/bad-record-length",
			fu_pldm_firmware_bad_record_length_func);
	g_test_add_func("/fwupd/pldm-firmware/revision-mismatch",
			fu_pldm_firmware_revision_mismatch_func);
	g_test_add_func("/fwupd/pldm-firmware/utf16-version", fu_pldm_firmware_utf16_version_func);
	return g_test_run();
}
