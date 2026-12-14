/*
 * Copyright 2025 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include <fwupdplugin.h>

static void
fu_x509_certificate_func(void)
{
	gboolean ret;
	g_autofree gchar *str = NULL;
	g_autoptr(FuX509Certificate) cert = fu_x509_certificate_new();
	g_autoptr(FuX509Certificate) cert2 = fu_x509_certificate_new();
	g_autoptr(FuX509Certificate) cert3 = fu_x509_certificate_new();
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GBytes) blob2 = NULL;
	g_autoptr(GDateTime) activation_time = NULL;
	g_autoptr(GError) error = NULL;

	/* trivial setters and getters */
	fu_x509_certificate_set_issuer(cert, "O=fwupd,CN=issuer");
	fu_x509_certificate_set_subject(cert, "O=fwupd,CN=subject");
	g_assert_cmpstr(fu_x509_certificate_get_issuer(cert), ==, "O=fwupd,CN=issuer");
	g_assert_cmpstr(fu_x509_certificate_get_subject(cert), ==, "O=fwupd,CN=subject");

	/* the export vfunc dumps the issuer and subject */
	str = fu_firmware_to_string(FU_FIRMWARE(cert));
	g_assert_nonnull(str);
	g_assert_nonnull(g_strstr_len(str, -1, "O=fwupd,CN=subject"));

	/* write out a self-signed certificate, then parse it back in */
	fu_x509_certificate_set_subject(cert, "O=fwupd");
	fu_x509_certificate_set_activation_time(cert, 1600000000);
	blob = fu_firmware_write(FU_FIRMWARE(cert), &error);
	if (blob == NULL && g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED)) {
		g_test_skip("no GnuTLS support");
		return;
	}
	g_assert_no_error(error);
	g_assert_nonnull(blob);

	ret = fu_firmware_parse_bytes(FU_FIRMWARE(cert2),
				      blob,
				      0x0,
				      FU_FIRMWARE_PARSE_FLAG_NONE,
				      &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* self-signed, so the issuer matches the subject */
	g_assert_nonnull(g_strstr_len(fu_x509_certificate_get_subject(cert2), -1, "fwupd"));
	g_assert_nonnull(g_strstr_len(fu_x509_certificate_get_issuer(cert2), -1, "fwupd"));

	/* the activation time survives the round trip */
	activation_time = fu_x509_certificate_get_activation_time(cert2);
	g_assert_nonnull(activation_time);
	g_assert_cmpint(g_date_time_to_unix(activation_time), ==, 1600000000);

	/* the key ID is used as the firmware ID */
	g_assert_nonnull(fu_firmware_get_id(FU_FIRMWARE(cert2)));

	/* writing again does not create a new key */
	blob2 = fu_firmware_write(FU_FIRMWARE(cert), &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob2);
	ret = fu_firmware_parse_bytes(FU_FIRMWARE(cert3),
				      blob2,
				      0x0,
				      FU_FIRMWARE_PARSE_FLAG_NONE,
				      &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpstr(fu_firmware_get_id(FU_FIRMWARE(cert2)),
			==,
			fu_firmware_get_id(FU_FIRMWARE(cert3)));
}

static void
fu_x509_certificate_issuer_func(void)
{
	gboolean ret;
	g_autoptr(FuX509Certificate) ca = fu_x509_certificate_new();
	g_autoptr(FuX509Certificate) ca_imposter = fu_x509_certificate_new();
	g_autoptr(FuX509Certificate) ca_parsed = fu_x509_certificate_new();
	g_autoptr(FuX509Certificate) ca_imposter_parsed = fu_x509_certificate_new();
	g_autoptr(FuX509Certificate) crt = fu_x509_certificate_new();
	g_autoptr(FuX509Certificate) crt_parsed = fu_x509_certificate_new();
	g_autoptr(GBytes) blob_ca = NULL;
	g_autoptr(GBytes) blob_ca_imposter = NULL;
	g_autoptr(GBytes) blob_crt = NULL;
	g_autoptr(GError) error = NULL;

	/* a CA, another CA with the same subject but a different key, and a certificate issued by
	 * the first CA */
	fu_x509_certificate_set_subject(ca, "O=fwupd,CN=CA");
	fu_x509_certificate_set_subject(ca_imposter, "O=fwupd,CN=CA");
	fu_x509_certificate_set_subject(crt, "O=fwupd,CN=leaf");
	fu_x509_certificate_set_issuer_certificate(crt, ca);
	blob_crt = fu_firmware_write(FU_FIRMWARE(crt), &error);
	if (blob_crt == NULL && g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED)) {
		g_test_skip("no GnuTLS support");
		return;
	}
	g_assert_no_error(error);
	g_assert_nonnull(blob_crt);
	blob_ca = fu_firmware_write(FU_FIRMWARE(ca), &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob_ca);
	blob_ca_imposter = fu_firmware_write(FU_FIRMWARE(ca_imposter), &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob_ca_imposter);

	/* verifying needs the DER data */
	ret = fu_firmware_parse_bytes(FU_FIRMWARE(crt_parsed),
				      blob_crt,
				      0x0,
				      FU_FIRMWARE_PARSE_FLAG_NONE,
				      &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_nonnull(g_strstr_len(fu_x509_certificate_get_issuer(crt_parsed), -1, "CA"));
	ret = fu_firmware_parse_bytes(FU_FIRMWARE(ca_parsed),
				      blob_ca,
				      0x0,
				      FU_FIRMWARE_PARSE_FLAG_NONE,
				      &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_firmware_parse_bytes(FU_FIRMWARE(ca_imposter_parsed),
				      blob_ca_imposter,
				      0x0,
				      FU_FIRMWARE_PARSE_FLAG_NONE,
				      &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* only verifies using the key of the real CA */
	ret = fu_x509_certificate_verify_issuer(crt_parsed, ca_parsed, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_x509_certificate_verify_issuer(crt_parsed, ca_imposter_parsed, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA);
	g_assert_false(ret);
}

static void
fu_x509_certificate_parse_invalid_func(void)
{
	gboolean ret;
	g_autoptr(FuX509Certificate) cert = fu_x509_certificate_new();
	g_autoptr(GBytes) blob = g_bytes_new_static("notacert", 8);
	g_autoptr(GError) error = NULL;

	ret = fu_firmware_parse_bytes(FU_FIRMWARE(cert),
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
	g_test_add_func("/fwupd/x509-certificate", fu_x509_certificate_func);
	g_test_add_func("/fwupd/x509-certificate/issuer", fu_x509_certificate_issuer_func);
	g_test_add_func("/fwupd/x509-certificate/parse-invalid",
			fu_x509_certificate_parse_invalid_func);
	return g_test_run();
}
