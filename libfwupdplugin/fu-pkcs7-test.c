/*
 * Copyright 2025 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include <fwupdplugin.h>

/* a DER-encoded PKCS#7 "certs-only" bundle containing a single self-signed
 * certificate with the subject "O=fwupd,CN=fwupd self test" */
static const gchar *pkcs7_base64 =
    "MIIB2AYJKoZIhvcNAQcCoIIByTCCAcUCAQExADALBgkqhkiG9w0BBwGgggGtMIIBqTCCAU+gAwIB"
    "AgIUOQhiAg/jDGylZNsIa/pOrbR5bGIwCgYIKoZIzj0EAwIwKjEOMAwGA1UECgwFZnd1cGQxGDAW"
    "BgNVBAMMD2Z3dXBkIHNlbGYgdGVzdDAeFw0yNjEwMDgxMDI2NTVaFw0zNjEwMDUxMDI2NTVaMCox"
    "DjAMBgNVBAoMBWZ3dXBkMRgwFgYDVQQDDA9md3VwZCBzZWxmIHRlc3QwWTATBgcqhkjOPQIBBggq"
    "hkjOPQMBBwNCAAQmSifCEFzH0NiXwuIs6moG+rcW4Sh9O9LRRe6hjSAhcf2KVVRUBOzGVmndAvHjl"
    "LmRtddxhVTAPIuc/9sNgu9lo1MwUTAdBgNVHQ4EFgQUh0XTPgd66Q3/MVI2nbVfc3nEx2gwHwYDVR"
    "0jBBgwFoAUh0XTPgd66Q3/MVI2nbVfc3nEx2gwDwYDVR0TAQH/BAUwAwEB/zAKBggqhkjOPQQDAgN"
    "IADBFAiAoC7DeCwq9g9L11SjhUFKYQNrOzS4ftyT2OYe2RsQ+/AIhALlYqbFpKvok7RWpvVfudhhd"
    "CmrTof/LLV92c+518YJ9MQA=";

static void
fu_pkcs7_func(void)
{
	gboolean ret;
	gsize bufsz = 0;
	g_autofree guint8 *buf = NULL;
	g_autoptr(FuFirmware) img = NULL;
	g_autoptr(FuPkcs7) pkcs7 = fu_pkcs7_new();
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GError) error = NULL;

	buf = g_base64_decode(pkcs7_base64, &bufsz);
	g_assert_nonnull(buf);
	blob = g_bytes_new_take(g_steal_pointer(&buf), bufsz);

	ret = fu_firmware_parse_bytes(FU_FIRMWARE(pkcs7),
				      blob,
				      0x0,
				      FU_FIRMWARE_PARSE_FLAG_NONE,
				      &error);
	if (!ret && g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED)) {
		g_test_skip("no GnuTLS support");
		return;
	}
	g_assert_no_error(error);
	g_assert_true(ret);

	/* the bundle has a single embedded X.509 certificate */
	img = fu_firmware_get_image_by_idx(FU_FIRMWARE(pkcs7), 0x0, &error);
	g_assert_no_error(error);
	g_assert_nonnull(img);
	g_assert_true(FU_IS_X509_CERTIFICATE(img));
	g_assert_nonnull(
	    g_strstr_len(fu_x509_certificate_get_subject(FU_X509_CERTIFICATE(img)), -1, "fwupd"));
}

/* a certs-only PKCS#7 bundle containing a single self-signed certificate */
static GBytes *
fu_pkcs7_test_bundle_new(const gchar *subject)
{
	gboolean ret;
	g_autoptr(FuPkcs7) pkcs7 = fu_pkcs7_new();
	g_autoptr(FuX509Certificate) crt = fu_x509_certificate_new();
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GError) error = NULL;

	fu_x509_certificate_set_subject(crt, subject);
	ret = fu_firmware_add_image(FU_FIRMWARE(pkcs7), FU_FIRMWARE(crt), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	blob = fu_firmware_write(FU_FIRMWARE(pkcs7), &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob);
	return g_steal_pointer(&blob);
}

static void
fu_pkcs7_write_func(void)
{
	gboolean ret;
	g_autoptr(FuFirmware) img = NULL;
	g_autoptr(FuPkcs7) pkcs7 = fu_pkcs7_new();
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GError) error = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("no GnuTLS support");
	return;
#endif

	/* write a bundle and parse it back */
	blob = fu_pkcs7_test_bundle_new("O=Test,CN=Test Bootloader");
	ret = fu_firmware_parse_bytes(FU_FIRMWARE(pkcs7),
				      blob,
				      0x0,
				      FU_FIRMWARE_PARSE_FLAG_NONE,
				      &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	img = fu_firmware_get_image_by_idx(FU_FIRMWARE(pkcs7), 0x0, &error);
	g_assert_no_error(error);
	g_assert_nonnull(img);
	g_assert_true(FU_IS_X509_CERTIFICATE(img));
	g_assert_nonnull(g_strstr_len(fu_x509_certificate_get_subject(FU_X509_CERTIFICATE(img)),
				      -1,
				      "Test Bootloader"));
}

static void
fu_pkcs7_pefile_func(void)
{
	gboolean ret;
	FuX509Certificate *crt;
	g_autoptr(FuFirmware) img = fu_firmware_new();
	g_autoptr(FuFirmware) pefile = fu_pefile_firmware_new();
	g_autoptr(FuFirmware) pefile2 = fu_pefile_firmware_new();
	g_autoptr(FuFirmware) pefile3 = fu_pefile_firmware_new();
	g_autoptr(FuX509Certificate) crt_tmp = fu_x509_certificate_new();
	g_autoptr(GBytes) blob_img = g_bytes_new_static("hello world", 11);
	g_autoptr(GBytes) blob_pe = NULL;
	g_autoptr(GBytes) blob_pe2 = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) crts = NULL;
	g_autoptr(GPtrArray) crts2 = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("no GnuTLS support");
	return;
#endif

	/* create a simple PE file with an attribute certificate table */
	fu_firmware_set_id(img, ".text");
	fu_firmware_set_bytes(img, blob_img);
	ret = fu_firmware_add_image(pefile, img, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	fu_x509_certificate_set_subject(crt_tmp, "O=Test,CN=Test Bootloader");
	fu_pefile_firmware_add_certificate(FU_PEFILE_FIRMWARE(pefile), crt_tmp);
	blob_pe = fu_firmware_write(pefile, &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob_pe);

	/* parse it back */
	ret = fu_firmware_parse_bytes(pefile2, blob_pe, 0x0, FU_FIRMWARE_PARSE_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_true(fu_pefile_firmware_get_certificates_complete(FU_PEFILE_FIRMWARE(pefile2)));
	crts = fu_pefile_firmware_get_certificates(FU_PEFILE_FIRMWARE(pefile2));
	g_assert_cmpint(crts->len, ==, 1);
	crt = g_ptr_array_index(crts, 0);
	g_assert_nonnull(g_strstr_len(fu_x509_certificate_get_subject(crt), -1, "Test Bootloader"));

	/* using a WIN_CERTIFICATE_UEFI_GUID wrapper */
	fu_pefile_firmware_set_certificate_type(FU_PEFILE_FIRMWARE(pefile),
						FU_PE_WIN_CERTIFICATE_TYPE_EFI_GUID);
	blob_pe2 = fu_firmware_write(pefile, &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob_pe2);
	ret = fu_firmware_parse_bytes(pefile3, blob_pe2, 0x0, FU_FIRMWARE_PARSE_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_true(fu_pefile_firmware_get_certificates_complete(FU_PEFILE_FIRMWARE(pefile3)));
	crts2 = fu_pefile_firmware_get_certificates(FU_PEFILE_FIRMWARE(pefile3));
	g_assert_cmpint(crts2->len, ==, 1);
}

static void
fu_pkcs7_pefile_padding_func(void)
{
	const struct {
		guint padding;
		guint8 value;
		gboolean valid;
	} map[] = {
	    {0, 0x00, TRUE},   /* dwLength excludes padding */
	    {4, 0x00, TRUE},   /* dwLength includes padding */
	    {4, 0x01, FALSE},  /* nonzero padding */
	    {3, 0x00, FALSE},  /* incomplete padding */
	    {12, 0x00, FALSE}, /* an extra quadword */
	};
	gsize dersz = 0;
	g_autofree guint8 *der = NULL;

#ifndef HAVE_GNUTLS
	g_test_skip("no GnuTLS support");
	return;
#endif

	/* the DER itself ends in 0x00 and needs four bytes of alignment padding */
	der = g_base64_decode(pkcs7_base64, &dersz);
	g_assert_cmpuint(dersz, ==, 476);
	for (guint i = 0; i < G_N_ELEMENTS(map); i++) {
		gboolean ret;
		gsize offset;
		gsize length = FU_STRUCT_PE_WIN_CERTIFICATE_SIZE + dersz + map[i].padding;
		g_autoptr(FuFirmware) img = fu_pefile_firmware_new();
		g_autoptr(FuStructPeDosHeader) st = fu_struct_pe_dos_header_new();
		g_autoptr(FuStructPeCoffFileHeader) st_hdr = fu_struct_pe_coff_file_header_new();
		g_autoptr(FuStructPeCoffOptionalHeader64) st_opt =
		    fu_struct_pe_coff_optional_header64_new();
		g_autoptr(FuStructPeCoffSection) st_sect = fu_struct_pe_coff_section_new();
		g_autoptr(FuStructPeWinCertificate) st_cert = fu_struct_pe_win_certificate_new();
		g_autoptr(GError) error = NULL;
		g_autoptr(GBytes) blob = NULL;
		g_autoptr(GPtrArray) crts = NULL;

		fu_struct_pe_win_certificate_set_length(st_cert, length);
		g_byte_array_append(st_cert->buf, der, dersz);
		fu_byte_array_set_size(st_cert->buf, length, map[i].value);
		fu_byte_array_align_up(st_cert->buf, FU_FIRMWARE_ALIGNMENT_8, 0x00);

		/* a minimal PE with one empty section and a single WIN_CERTIFICATE */
		fu_struct_pe_coff_file_header_set_number_of_sections(st_hdr, 1);
		fu_struct_pe_coff_file_header_set_size_of_optional_header(st_hdr, st_opt->buf->len);
		fu_byte_array_append_array(st->buf, st_hdr->buf);
		offset = st->buf->len + st_opt->buf->len + st_sect->buf->len;
		fu_struct_pe_coff_optional_header64_set_number_of_rva_and_sizes(st_opt, 7);
		fu_struct_pe_coff_optional_header64_set_certificate_table(st_opt, offset);
		fu_struct_pe_coff_optional_header64_set_size_of_certificate_table(
		    st_opt,
		    st_cert->buf->len);
		fu_byte_array_append_array(st->buf, st_opt->buf);
		fu_byte_array_append_array(st->buf, st_sect->buf);
		fu_byte_array_append_array(st->buf, st_cert->buf);

		blob = g_bytes_new(st->buf->data, st->buf->len);
		ret = fu_firmware_parse_bytes(img, blob, 0x0, FU_FIRMWARE_PARSE_FLAG_NONE, &error);
		g_assert_no_error(error);
		g_assert_true(ret);
		g_assert_cmpint(
		    fu_pefile_firmware_get_certificates_complete(FU_PEFILE_FIRMWARE(img)),
		    ==,
		    map[i].valid);
		crts = fu_pefile_firmware_get_certificates(FU_PEFILE_FIRMWARE(img));
		g_assert_cmpuint(crts->len, ==, map[i].valid ? 1 : 0);
	}
}

static void
fu_pkcs7_parse_invalid_func(void)
{
	gboolean ret;
	g_autoptr(FuPkcs7) pkcs7 = fu_pkcs7_new();
	g_autoptr(GBytes) blob = g_bytes_new_static("notapkcs7", 9);
	g_autoptr(GError) error = NULL;

	ret = fu_firmware_parse_bytes(FU_FIRMWARE(pkcs7),
				      blob,
				      0x0,
				      FU_FIRMWARE_PARSE_FLAG_NONE,
				      &error);
	if (!ret && g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED)) {
		g_test_skip("no GnuTLS support");
		return;
	}
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA);
	g_assert_false(ret);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/fwupd/pkcs7", fu_pkcs7_func);
	g_test_add_func("/fwupd/pkcs7/parse-invalid", fu_pkcs7_parse_invalid_func);
	g_test_add_func("/fwupd/pkcs7/write", fu_pkcs7_write_func);
	g_test_add_func("/fwupd/pkcs7/pefile", fu_pkcs7_pefile_func);
	g_test_add_func("/fwupd/pkcs7/pefile-padding", fu_pkcs7_pefile_padding_func);
	return g_test_run();
}
