/*
 * Copyright 2017 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include <fwupdplugin.h>

#include "fu-context-private.h"
#include "fu-efi-common.h"
#include "fu-efi-lz77-decompressor.h"
#include "fu-efi-signature-private.h"
#include "fu-efi-x509-signature-private.h"

static void
fu_efi_x509_signature_func(void)
{
	gboolean ret;
	g_autoptr(FuContext) ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_QUIRKS);
	g_autoptr(FuEfiX509Signature) sig = fu_efi_x509_signature_new();
	g_autoptr(FuEfiX509Device) device = fu_efi_x509_device_new(ctx, sig);
	g_autoptr(GError) error = NULL;

	fu_firmware_set_id(FU_FIRMWARE(sig), "0000000000000000000000000000000000000000");
	fu_efi_x509_signature_set_issuer(sig, "C=UK,O=fwupd,CN=fwupd root CA 2012");
	fu_efi_x509_signature_set_subject(sig, "C=UK,O=Hughski Ltd.,CN=Hughski Ltd. KEK CA 2012");

	/* get issuer */
	g_assert_cmpstr(fu_efi_x509_signature_get_issuer(sig),
			==,
			"C=UK,O=fwupd,CN=fwupd root CA 2012");
	g_assert_cmpstr(fu_efi_x509_signature_get_subject(sig),
			==,
			"C=UK,O=Hughski Ltd.,CN=Hughski Ltd. KEK CA 2012");
	g_assert_cmpstr(fu_efi_x509_signature_get_subject_name(sig), ==, "Hughski KEK CA");
	g_assert_cmpstr(fu_efi_x509_signature_get_subject_vendor(sig), ==, "Hughski");
	g_assert_cmpint(fu_firmware_get_version_raw(FU_FIRMWARE(sig)), ==, 2012);
	g_assert_cmpstr(fu_firmware_get_version(FU_FIRMWARE(sig)), ==, "2012");

	/* create a device from the certificate */
	ret = fu_device_probe(FU_DEVICE(device), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpint(fu_device_get_version_raw(FU_DEVICE(device)), ==, 2012);
	g_assert_cmpstr(fu_device_get_version(FU_DEVICE(device)), ==, "2012");
	g_assert_cmpstr(fu_device_get_name(FU_DEVICE(device)), ==, "KEK CA");
	g_assert_cmpstr(fu_device_get_vendor(FU_DEVICE(device)), ==, "Hughski");
	g_assert_true(fu_device_has_instance_id(FU_DEVICE(device),
						"UEFI\\VENDOR_Hughski&NAME_Hughski-KEK-CA",
						FU_DEVICE_INSTANCE_FLAG_VISIBLE));
	g_assert_true(
	    fu_device_has_instance_id(FU_DEVICE(device),
				      "UEFI\\CRT_0000000000000000000000000000000000000000",
				      FU_DEVICE_INSTANCE_FLAG_VISIBLE));
}

#ifdef HAVE_GNUTLS
static void
fu_efi_variable_authentication2_func(void)
{
	FuFirmware *signer;
	gboolean ret;
	g_autofree gchar *fn = NULL;
	g_autofree gchar *str = NULL;
	g_autoptr(FuFirmware) efi_x509 = NULL;
	g_autoptr(FuFirmware) firmware = g_object_new(FU_TYPE_EFI_VARIABLE_AUTHENTICATION2, NULL);
	g_autoptr(GError) error = NULL;
	g_autoptr(GFile) file = NULL;
	g_autoptr(GPtrArray) signers = NULL;

	/* parse file */
	fn = g_test_build_filename(G_TEST_DIST, "tests", "KEKUpdate.bin", NULL);
	if (!g_file_test(fn, G_FILE_TEST_EXISTS)) {
		g_test_skip("Missing KEKUpdate.bin");
		return;
	}
	file = g_file_new_for_path(fn);
	ret = fu_firmware_parse_file(firmware, file, FU_FIRMWARE_PARSE_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	str = fu_firmware_to_string(firmware);
	g_debug("%s", str);

	/* get EFI sig */
	efi_x509 = fu_firmware_get_image_by_id(firmware,
					       "dec64d7746d983db3774829a00bf829d9f19e9cf",
					       &error);
	g_assert_no_error(error);
	g_assert_nonnull(efi_x509);
	g_assert_cmpstr("C=US,O=Microsoft Corporation,CN=Microsoft RSA Devices Root CA 2021",
			==,
			fu_efi_x509_signature_get_issuer(FU_EFI_X509_SIGNATURE(efi_x509)));
	g_assert_cmpstr("C=US,O=Microsoft Corporation,CN=Microsoft Corporation KEK 2K CA 2023",
			==,
			fu_efi_x509_signature_get_subject(FU_EFI_X509_SIGNATURE(efi_x509)));

	/* get signer */
	signers =
	    fu_efi_variable_authentication2_get_signers(FU_EFI_VARIABLE_AUTHENTICATION2(firmware));
	g_assert_nonnull(signers);
	g_assert_cmpint(signers->len, ==, 1);

	signer = g_ptr_array_index(signers, 0);
	g_assert_cmpstr("CN=DO NOT TRUST - AMI Test PK",
			==,
			fu_x509_certificate_get_issuer(FU_X509_CERTIFICATE(signer)));
	g_assert_cmpstr("CN=DO NOT TRUST - AMI Test PK",
			==,
			fu_x509_certificate_get_subject(FU_X509_CERTIFICATE(signer)));
}

static void
fu_efi_test_der_append_tlv(GByteArray *buf, guint8 tag, const guint8 *data, gsize datasz)
{
	fu_byte_array_append_uint8(buf, tag);
	if (datasz < 0x80) {
		fu_byte_array_append_uint8(buf, (guint8)datasz);
	} else if (datasz <= G_MAXUINT8) {
		fu_byte_array_append_uint8(buf, 0x81);
		fu_byte_array_append_uint8(buf, (guint8)datasz);
	} else if (datasz <= G_MAXUINT16) {
		fu_byte_array_append_uint8(buf, 0x82);
		fu_byte_array_append_uint16(buf, (guint16)datasz, G_BIG_ENDIAN);
	} else {
		/* three byte length */
		fu_byte_array_append_uint8(buf, 0x83);
		fu_byte_array_append_uint8(buf, (guint8)(datasz >> 16));
		fu_byte_array_append_uint16(buf, (guint16)datasz, G_BIG_ENDIAN);
	}
	g_byte_array_append(buf, data, datasz);
}

static void
fu_efi_test_der_append_rdn(GByteArray *buf,
			   const guint8 *oid,
			   gsize oidsz,
			   guint8 val_tag,
			   const gchar *val)
{
	g_autoptr(GByteArray) atv = g_byte_array_new();
	g_autoptr(GByteArray) rdn = g_byte_array_new();

	fu_efi_test_der_append_tlv(atv, 0x06, oid, oidsz);
	fu_efi_test_der_append_tlv(atv, val_tag, (const guint8 *)val, strlen(val));
	fu_efi_test_der_append_tlv(rdn, 0x30, atv->data, atv->len);
	fu_efi_test_der_append_tlv(buf, 0x31, rdn->data, rdn->len);
}

/*
 * Build a minimal DER X.509 v3 certificate in memory using composite MLDSA87-ECDSA-P384-SHA512
 * (OID 1.3.6.1.5.5.7.6.49). We only need a certificate with a large (~7.5KB) public key and
 * signature to exercise the parser, and a certificate generator able to emit this algorithm is
 * not generally available (GnuTLS has no composite ML-DSA support at the time of writing), so
 * construct the DER structure directly rather than checking a binary blob into git.
 */
static GBytes *
fu_efi_test_composite_cert_new(void)
{
	/* 1.3.6.1.5.5.7.6.49 (id-MLDSA87-ECDSA-P384-SHA512) */
	const guint8 oid_composite[] = {0x2b, 0x06, 0x01, 0x05, 0x05, 0x07, 0x06, 0x31};
	const guint8 oid_country[] = {0x55, 0x04, 0x06};
	const guint8 oid_org[] = {0x55, 0x04, 0x0a};
	const guint8 oid_cn[] = {0x55, 0x04, 0x03};
	const guint8 ver_v3[] = {0xa0, 0x03, 0x02, 0x01, 0x02};
	const guint8 serial[] = {0x02, 0x01, 0x01};
	const gchar *not_before = "261204000000Z";
	const gchar *not_after = "371231235959Z";
	g_autoptr(GByteArray) alg_id = g_byte_array_new();
	g_autoptr(GByteArray) alg_body = g_byte_array_new();
	g_autoptr(GByteArray) cert = g_byte_array_new();
	g_autoptr(GByteArray) cert_body = g_byte_array_new();
	g_autoptr(GByteArray) name = g_byte_array_new();
	g_autoptr(GByteArray) name_body = g_byte_array_new();
	g_autoptr(GByteArray) pubkey = g_byte_array_new();
	g_autoptr(GByteArray) sigval = g_byte_array_new();
	g_autoptr(GByteArray) spki = g_byte_array_new();
	g_autoptr(GByteArray) tbs = g_byte_array_new();
	g_autoptr(GByteArray) validity = g_byte_array_new();

	/* AlgorithmIdentifier */
	fu_efi_test_der_append_tlv(alg_body, 0x06, oid_composite, sizeof(oid_composite));
	fu_efi_test_der_append_tlv(alg_id, 0x30, alg_body->data, alg_body->len);

	/* subject and issuer name: C=US, O=fwupd, CN=Composite PQC Test CA */
	fu_efi_test_der_append_rdn(name_body, oid_country, sizeof(oid_country), 0x13, "US");
	fu_efi_test_der_append_rdn(name_body, oid_org, sizeof(oid_org), 0x0c, "fwupd");
	fu_efi_test_der_append_rdn(name_body,
				   oid_cn,
				   sizeof(oid_cn),
				   0x0c,
				   "Composite PQC Test CA");
	fu_efi_test_der_append_tlv(name, 0x30, name_body->data, name_body->len);

	/* validity */
	fu_efi_test_der_append_tlv(validity, 0x17, (const guint8 *)not_before, strlen(not_before));
	fu_efi_test_der_append_tlv(validity, 0x17, (const guint8 *)not_after, strlen(not_after));

	/* SubjectPublicKeyInfo: ~2.7KB (ML-DSA-87 2592B + ECDSA P-384 97B), 0 unused bits */
	fu_byte_array_set_size(pubkey, 1 + 2689, 0x42);
	pubkey->data[0] = 0x00;
	fu_byte_array_append_array(spki, alg_id);
	fu_efi_test_der_append_tlv(spki, 0x03, pubkey->data, pubkey->len);

	/* TBSCertificate */
	g_byte_array_append(tbs, ver_v3, sizeof(ver_v3));
	g_byte_array_append(tbs, serial, sizeof(serial));
	fu_byte_array_append_array(tbs, alg_id);
	fu_byte_array_append_array(tbs, name);
	fu_efi_test_der_append_tlv(tbs, 0x30, validity->data, validity->len);
	fu_byte_array_append_array(tbs, name);
	fu_efi_test_der_append_tlv(tbs, 0x30, spki->data, spki->len);

	/* signatureValue: ~4.7KB (ML-DSA-87 4627B + ECDSA P-384 ~96B), 0 unused bits */
	fu_byte_array_set_size(sigval, 1 + 4723, 0x24);
	sigval->data[0] = 0x00;

	/* certificate */
	fu_efi_test_der_append_tlv(cert_body, 0x30, tbs->data, tbs->len);
	fu_byte_array_append_array(cert_body, alg_id);
	fu_efi_test_der_append_tlv(cert_body, 0x03, sigval->data, sigval->len);
	fu_efi_test_der_append_tlv(cert, 0x30, cert_body->data, cert_body->len);
	return g_bytes_new(cert->data, cert->len);
}

/* a bare SignedData, i.e. without the ContentInfo wrapper, as found in authenticated variables */
static GByteArray *
fu_efi_test_signed_data_new(GBytes *blob_cert, guint n_certs)
{
	const guint8 ver[] = {0x02, 0x01, 0x01};
	const guint8 empty_set[] = {0x31, 0x00};
	const guint8 encap[] =
	    {0x30, 0x0b, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07, 0x01};
	g_autoptr(GByteArray) body = g_byte_array_new();
	g_autoptr(GByteArray) certs = g_byte_array_new();
	GByteArray *signed_data = g_byte_array_new();

	for (guint i = 0; i < n_certs; i++) {
		g_byte_array_append(certs,
				    g_bytes_get_data(blob_cert, NULL),
				    g_bytes_get_size(blob_cert));
	}
	g_byte_array_append(body, ver, sizeof(ver));
	g_byte_array_append(body, empty_set, sizeof(empty_set));
	g_byte_array_append(body, encap, sizeof(encap));
	fu_efi_test_der_append_tlv(body, 0xA0, certs->data, certs->len);
	g_byte_array_append(body, empty_set, sizeof(empty_set));
	fu_efi_test_der_append_tlv(signed_data, 0x30, body->data, body->len);
	return signed_data;
}

static void
fu_efi_variable_authentication2_pqc_check(guint n_certs)
{
	gboolean ret;
	g_autoptr(FuEfiSignature) sig = fu_efi_signature_new(FU_EFI_SIGNATURE_KIND_X509);
	g_autoptr(FuFirmware) firmware = g_object_new(FU_TYPE_EFI_VARIABLE_AUTHENTICATION2, NULL);
	g_autoptr(FuFirmware) siglist = fu_efi_signature_list_new();
	g_autoptr(GByteArray) buf = g_byte_array_new();
	g_autoptr(GByteArray) signed_data = NULL;
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GBytes) blob_cert = fu_efi_test_composite_cert_new();
	g_autoptr(GBytes) blob_siglist = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) imgs = NULL;
	g_autoptr(GPtrArray) signers = NULL;

	/* the signature list being updated is a single PQC certificate */
	fu_firmware_set_bytes(FU_FIRMWARE(sig), blob_cert);
	ret = fu_firmware_add_image(siglist, FU_FIRMWARE(sig), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	blob_siglist = fu_firmware_write(siglist, &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob_siglist);

	/* EFI_TIME + WIN_CERTIFICATE + SignedData + EFI_SIGNATURE_LIST */
	signed_data = fu_efi_test_signed_data_new(blob_cert, n_certs);
	fu_byte_array_set_size(buf, FU_STRUCT_EFI_TIME_SIZE, 0x00);
	fu_byte_array_append_uint32(buf, 24 + signed_data->len, G_LITTLE_ENDIAN);
	fu_byte_array_append_uint16(buf, 0x0200, G_LITTLE_ENDIAN);
	fu_byte_array_append_uint16(buf, 0x0EF1, G_LITTLE_ENDIAN);
	g_byte_array_append(buf,
			    (const guint8 *)FU_STRUCT_EFI_WIN_CERTIFICATE_DEFAULT_GUID,
			    sizeof(fwupd_guid_t));
	fu_byte_array_append_array(buf, signed_data);
	fu_byte_array_append_bytes(buf, blob_siglist);
	blob = g_bytes_new(buf->data, buf->len);

	ret = fu_firmware_parse_bytes(firmware, blob, 0x0, FU_FIRMWARE_PARSE_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	signers =
	    fu_efi_variable_authentication2_get_signers(FU_EFI_VARIABLE_AUTHENTICATION2(firmware));
	g_assert_nonnull(signers);
	g_assert_cmpint(signers->len, ==, n_certs);
	imgs = fu_firmware_get_images(firmware);
	g_assert_cmpint(imgs->len, ==, 1);
}

static void
fu_efi_variable_authentication2_pqc_func(void)
{
	/* ~22KB, ASN.1 length encoded with two bytes */
	fu_efi_variable_authentication2_pqc_check(3);
}

static void
fu_efi_variable_authentication2_pqc_large_func(void)
{
	/* ~90KB, ASN.1 length no longer fits in two bytes */
	fu_efi_variable_authentication2_pqc_check(12);
}

static void
fu_efi_x509_certificate_composite_func(void)
{
	gboolean ret;
	g_autoptr(FuX509Certificate) cert = fu_x509_certificate_new();
	g_autoptr(GBytes) blob = fu_efi_test_composite_cert_new();
	g_autoptr(GError) error = NULL;

	/* MLDSA87-ECDSA-P384-SHA512, OID 1.3.6.1.5.5.7.6.49, unknown to GnuTLS */
	ret = fu_firmware_parse_bytes(FU_FIRMWARE(cert),
				      blob,
				      0x0,
				      FU_FIRMWARE_PARSE_FLAG_NONE,
				      &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpstr(fu_x509_certificate_get_subject(cert),
			==,
			"C=US,O=fwupd,CN=Composite PQC Test CA");
	g_assert_nonnull(fu_firmware_get_id(FU_FIRMWARE(cert)));
}
#endif

static void
fu_efi_signature_list_func(void)
{
	FuEfiX509Signature *sig;
	gboolean ret;
	g_autoptr(FuEfiX509Signature) sig2022 = fu_efi_x509_signature_new();
	g_autoptr(FuEfiX509Signature) sig2023 = fu_efi_x509_signature_new();
	g_autoptr(FuEfiX509Signature) sig2024 = fu_efi_x509_signature_new();
	g_autoptr(FuFirmware) siglist = fu_efi_signature_list_new();
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) sigs_newest = NULL;

	fu_efi_x509_signature_set_subject(sig2022, "C=UK,O=Hughski,CN=Hughski Ltd. KEK CA 2022");
	fu_efi_x509_signature_set_subject(sig2023, "C=UK,O=Hughski,CN=Hughski Ltd. KEK CA 2023");
	fu_efi_x509_signature_set_subject(sig2024, "C=UK,O=Hughski,CN=Hughski Ltd. KEK CA 2024");

	/* 2022 -> 2024 -> 2023 */
	ret = fu_firmware_add_image(siglist, FU_FIRMWARE(sig2022), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_firmware_add_image(siglist, FU_FIRMWARE(sig2024), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_firmware_add_image(siglist, FU_FIRMWARE(sig2023), &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* only one */
	sigs_newest = fu_efi_signature_list_get_newest(FU_EFI_SIGNATURE_LIST(siglist));
	g_assert_cmpint(sigs_newest->len, ==, 1);
	sig = g_ptr_array_index(sigs_newest, 0);
	g_assert_cmpint(fu_firmware_get_version_raw(FU_FIRMWARE(sig)), ==, 2024);

	/* a blocked newest entry falls back to the next newest */
	fu_firmware_add_flag(FU_FIRMWARE(sig2024), FU_FIRMWARE_FLAG_IS_BLOCKED);
	g_clear_pointer(&sigs_newest, g_ptr_array_unref);
	sigs_newest = fu_efi_signature_list_get_newest(FU_EFI_SIGNATURE_LIST(siglist));
	g_assert_cmpint(sigs_newest->len, ==, 1);
	sig = g_ptr_array_index(sigs_newest, 0);
	g_assert_cmpint(fu_firmware_get_version_raw(FU_FIRMWARE(sig)), ==, 2023);
}

static void
fu_efi_signature_list_external_func(void)
{
	gboolean ret;
	g_autoptr(FuFirmware) siglist = fu_efi_signature_list_new();
	g_autoptr(FuEfiSignature) sig = fu_efi_signature_new(FU_EFI_SIGNATURE_KIND_EXTERNAL);
	g_autoptr(FuEfiX509Signature) sig_x509 = fu_efi_x509_signature_new();
	g_autoptr(GError) error = NULL;

	/* no sigs */
	g_assert_false(fu_efi_signature_list_is_external(FU_EFI_SIGNATURE_LIST(siglist)));

	/* only 1 external */
	ret = fu_firmware_add_image(siglist, FU_FIRMWARE(sig), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_true(fu_efi_signature_list_is_external(FU_EFI_SIGNATURE_LIST(siglist)));

	/* 1 external, 1 certificate */
	ret = fu_firmware_add_image(siglist, FU_FIRMWARE(sig_x509), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_false(fu_efi_signature_list_is_external(FU_EFI_SIGNATURE_LIST(siglist)));
}

static void
fu_efi_signature_list_svn_func(void)
{
	gboolean ret;
	FuEfiSignature *sig;
	const gchar *hex =
	    /* EFI_SIGNATURE_LIST header: EFI_CERT_SHA256_GUID, list_size, header_size, size */
	    "2616c4c14c509240aca941f936934328"
	    "7c000000"
	    "00000000"
	    "30000000"
	    /* Windows Bootmgr SVN 12.0 */
	    "bd9afa775903324dbd6028f4e78f784b"
	    "01612b139dd5598843ab1c185c3cb2eb9200000c000000000000000000000000"
	    /* real SHA256 hash */
	    "bd9afa775903324dbd6028f4e78f784b"
	    "418ad44c79e3fddd6a0574b24fcf0fb8fee4b3ff2be635d21a5c0852bdea635c";
	g_autoptr(FuFirmware) siglist = fu_efi_signature_list_new();
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GBytes) blob2 = NULL;
	g_autoptr(GPtrArray) sigs = NULL;
	g_autoptr(GError) error = NULL;

	blob = fu_bytes_from_string(hex, &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob);
	ret = fu_firmware_parse_bytes(siglist, blob, 0x0, FU_FIRMWARE_PARSE_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	sigs = fu_firmware_get_images(siglist);
	g_assert_cmpint(sigs->len, ==, 2);

	/* SVN */
	sig = g_ptr_array_index(sigs, 0);
	g_assert_cmpint(fu_efi_signature_get_kind(sig), ==, FU_EFI_SIGNATURE_KIND_SVN);
	g_assert_cmpint(fu_firmware_get_version_raw(FU_FIRMWARE(sig)), ==, 0xC0000);
	g_assert_cmpstr(fu_firmware_get_version(FU_FIRMWARE(sig)), ==, "12.0");

	/* real hash */
	sig = g_ptr_array_index(sigs, 1);
	g_assert_cmpint(fu_efi_signature_get_kind(sig), ==, FU_EFI_SIGNATURE_KIND_SHA256);

	/* write back exactly the same data */
	blob2 = fu_firmware_write(siglist, &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob2);
	g_assert_true(g_bytes_equal(blob, blob2));
}

static void
fu_efi_signature_list_svn_build_func(void)
{
	g_autofree gchar *checksum = NULL;
	g_autoptr(FuFirmware) siglist = NULL;
	g_autoptr(GPtrArray) sigs = NULL;
	g_autoptr(GPtrArray) sigs_newest = NULL;
	g_autoptr(GError) error = NULL;
	const gchar *json = "{"
			    "  \"gtype\": \"FuEfiSignatureList\","
			    "  \"firmware\": [{"
			    "    \"gtype\": \"FuEfiSignature\","
			    "    \"kind\": \"svn\","
			    "    \"owner\": \"77fa9abd-0359-4d32-bd60-28f4e78f784b\","
			    "    \"svn_guid\": \"9d132b61-59d5-4388-ab1c-185c3cb2eb92\","
			    "    \"version_raw\": 786432"
			    "  }]"
			    "}";

	/* a built SVN has no payload bytes, so the checksum has to be generated */
	siglist = fu_firmware_new_from_json(json, &error);
	g_assert_no_error(error);
	g_assert_nonnull(siglist);
	sigs = fu_firmware_get_images(siglist);
	g_assert_cmpint(sigs->len, ==, 1);
	checksum = fu_firmware_get_checksum(g_ptr_array_index(sigs, 0), G_CHECKSUM_SHA256, &error);
	g_assert_no_error(error);
	g_assert_nonnull(checksum);
	sigs_newest = fu_efi_signature_list_get_newest(FU_EFI_SIGNATURE_LIST(siglist));
	g_assert_cmpint(sigs_newest->len, ==, 1);
}

static void
fu_efi_lz77_decompressor_func(void)
{
	gboolean ret;
	g_autofree gchar *csum_legacy = NULL;
	g_autofree gchar *csum_tiano = NULL;
	g_autofree gchar *filename_legacy = NULL;
	g_autofree gchar *filename_tiano = NULL;
	g_autoptr(FuFirmware) lz77_decompressor_legacy = fu_efi_lz77_decompressor_new();
	g_autoptr(FuFirmware) lz77_decompressor_tiano = fu_efi_lz77_decompressor_new();
	g_autoptr(GBytes) blob_legacy2 = NULL;
	g_autoptr(GBytes) blob_legacy = NULL;
	g_autoptr(GBytes) blob_tiano2 = NULL;
	g_autoptr(GBytes) blob_tiano = NULL;
	g_autoptr(GError) error = NULL;

	filename_tiano = g_test_build_filename(G_TEST_DIST, "tests", "efi-lz77-tiano.bin", NULL);
	if (!g_file_test(filename_tiano, G_FILE_TEST_EXISTS)) {
		g_test_skip("Missing efi-lz77-tiano.bin");
		return;
	}
	blob_tiano = fu_bytes_get_contents(filename_tiano, &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob_tiano);
	g_assert_cmpint(g_bytes_get_size(blob_tiano), ==, 144);
	ret = fu_firmware_parse_bytes(lz77_decompressor_tiano,
				      blob_tiano,
				      0x0,
				      FU_FIRMWARE_PARSE_FLAG_NONE,
				      &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	blob_tiano2 = fu_firmware_get_bytes(lz77_decompressor_tiano, &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob_tiano2);
	g_assert_cmpint(g_bytes_get_size(blob_tiano2), ==, 276);
	csum_tiano = g_compute_checksum_for_bytes(G_CHECKSUM_SHA1, blob_tiano2);
	g_assert_cmpstr(csum_tiano, ==, "40f7fbaff684a6bcf67c81b3079422c2529741e1");

	filename_legacy = g_test_build_filename(G_TEST_DIST, "tests", "efi-lz77-legacy.bin", NULL);
	if (!g_file_test(filename_tiano, G_FILE_TEST_EXISTS)) {
		g_test_skip("Missing efi-lz77-legacy.bin");
		return;
	}
	blob_legacy = fu_bytes_get_contents(filename_legacy, &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob_legacy);
	g_assert_cmpint(g_bytes_get_size(blob_legacy), ==, 144);
	ret = fu_firmware_parse_bytes(lz77_decompressor_legacy,
				      blob_tiano,
				      0x0,
				      FU_FIRMWARE_PARSE_FLAG_NONE,
				      &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	blob_legacy2 = fu_firmware_get_bytes(lz77_decompressor_legacy, &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob_legacy2);
	g_assert_cmpint(g_bytes_get_size(blob_legacy2), ==, 276);
	csum_legacy = g_compute_checksum_for_bytes(G_CHECKSUM_SHA1, blob_legacy2);
	g_assert_cmpstr(csum_legacy, ==, "40f7fbaff684a6bcf67c81b3079422c2529741e1");
}

static void
fu_efi_load_option_path_func(void)
{
	const gchar *tmp;
	gboolean ret;
	g_autofree gchar *blobstr = NULL;
	g_autoptr(FuEfiDevicePathList) devpathlist = fu_efi_device_path_list_new();
	g_autoptr(FuEfiLoadOption) loadopt = fu_efi_load_option_new();
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GError) error = NULL;

	g_assert_cmpint(fu_efi_load_option_get_kind(loadopt), ==, FU_EFI_LOAD_OPTION_KIND_UNKNOWN);
	fu_efi_load_option_set_metadata(loadopt, FU_EFI_LOAD_OPTION_METADATA_PATH, "/foo");
	g_assert_cmpint(fu_efi_load_option_get_kind(loadopt), ==, FU_EFI_LOAD_OPTION_KIND_PATH);

	tmp = fu_efi_load_option_get_metadata(loadopt, FU_EFI_LOAD_OPTION_METADATA_PATH, &error);
	g_assert_no_error(error);
	g_assert_cmpstr(tmp, ==, "/foo");

	fu_firmware_set_id(FU_FIRMWARE(loadopt), "id");
	ret = fu_firmware_add_image(FU_FIRMWARE(loadopt), FU_FIRMWARE(devpathlist), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	blob = fu_firmware_write(FU_FIRMWARE(loadopt), &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob);
	blobstr = fu_bytes_to_string(blob);
	g_assert_cmpstr(blobstr, ==, "0100000004006900640000007fff04005c002f0066006f006f000000");
}

static void
fu_efi_load_option_hive_func(void)
{
	gboolean ret;
	g_autofree gchar *blobstr = NULL;
	g_autoptr(FuEfiDevicePathList) devpathlist = fu_efi_device_path_list_new();
	g_autoptr(FuEfiLoadOption) loadopt = fu_efi_load_option_new();
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GError) error = NULL;

	g_assert_cmpint(fu_efi_load_option_get_kind(loadopt), ==, FU_EFI_LOAD_OPTION_KIND_UNKNOWN);
	fu_efi_load_option_set_metadata(loadopt, FU_EFI_LOAD_OPTION_METADATA_PATH, "/foo");
	fu_efi_load_option_set_metadata(loadopt, FU_EFI_LOAD_OPTION_METADATA_CMDLINE, "noacpi");
	g_assert_cmpint(fu_efi_load_option_get_kind(loadopt), ==, FU_EFI_LOAD_OPTION_KIND_HIVE);

	fu_firmware_set_id(FU_FIRMWARE(loadopt), "id");
	ret = fu_firmware_add_image(FU_FIRMWARE(loadopt), FU_FIRMWARE(devpathlist), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	blob = fu_firmware_write(FU_FIRMWARE(loadopt), &error);
	g_assert_no_error(error);
	g_assert_nonnull(blob);
	g_assert_cmpint(g_bytes_get_size(blob), ==, 512);
	blobstr = fu_bytes_to_string(blob);

	/* get rid of extra NUL butes */
	blobstr[120] = '\0';
	g_assert_cmpstr(blobstr,
			==,
			"0100000004006900640000007fff04004849564501020b0f4a6ea20405000000706174685c"
			"2f666f6f0706000000636d646c696e656e6f6163706900");
}

static void
fu_efi_load_option_func(void)
{
	g_autoptr(FuContext) ctx = fu_context_new();
	FuEfivars *efivars = fu_context_get_efivars(ctx);

	/* the sysfs path is needed to read the boot entries */
	fu_path_store_load_defaults(fu_context_get_path_store(ctx));

	/* load actual data from the hardware */

	/*
	 * 0000 = Linux-Firmware-Updater
	 * 0001 = Fedora
	 * 0002 = Windows Boot Manager
	 */
	for (guint16 i = 0; i < 3; i++) {
		g_autoptr(GError) error = NULL;
		g_autoptr(FuEfiLoadOption) load_option =
		    fu_efivars_get_boot_entry(efivars, i, &error);
		g_autoptr(GBytes) fw = NULL;
		g_autofree gchar *str = NULL;

		if (load_option == NULL) {
			g_debug("failed: %s", error->message);
			continue;
		}
		str = fu_firmware_to_string(FU_FIRMWARE(load_option));
		g_debug("%s", str);
		fw = fu_firmware_write(FU_FIRMWARE(load_option), &error);
		g_assert_no_error(error);
		g_assert_nonnull(fw);
	}
}

static void
fu_efi_timestamp_roundtrip_func(void)
{
	gboolean ret;
	g_autoptr(FuStructEfiTime) st_src = fu_struct_efi_time_new();
	g_autoptr(FuStructEfiTime) st_dst = fu_struct_efi_time_new();
	gint64 tmp = 0;
	g_autoptr(FwupdJsonObject) json_object = fwupd_json_object_new();
	g_autoptr(GError) error = NULL;

	fu_struct_efi_time_set_year(st_src, 2024);
	fu_struct_efi_time_set_month(st_src, 6);
	fu_struct_efi_time_set_day(st_src, 15);
	fu_struct_efi_time_set_hour(st_src, 10);
	fu_struct_efi_time_set_minute(st_src, 30);
	fu_struct_efi_time_set_second(st_src, 45);

	/* export to JSON */
	fu_efi_timestamp_export(st_src, json_object);
	ret = fwupd_json_object_get_integer(json_object, "year", &tmp, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpint(tmp, ==, 2024);
	ret = fwupd_json_object_get_integer(json_object, "month", &tmp, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpint(tmp, ==, 6);
	ret = fwupd_json_object_get_integer(json_object, "day", &tmp, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpint(tmp, ==, 15);
	ret = fwupd_json_object_get_integer(json_object, "hour", &tmp, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpint(tmp, ==, 10);
	ret = fwupd_json_object_get_integer(json_object, "minute", &tmp, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpint(tmp, ==, 30);
	ret = fwupd_json_object_get_integer(json_object, "second", &tmp, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpint(tmp, ==, 45);

	/* build from the exported JSON */
	ret = fu_efi_timestamp_build(st_dst, json_object, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	g_assert_cmpint(fu_struct_efi_time_get_year(st_dst), ==, 2024);
	g_assert_cmpint(fu_struct_efi_time_get_month(st_dst), ==, 6);
	g_assert_cmpint(fu_struct_efi_time_get_day(st_dst), ==, 15);
	g_assert_cmpint(fu_struct_efi_time_get_hour(st_dst), ==, 10);
	g_assert_cmpint(fu_struct_efi_time_get_minute(st_dst), ==, 30);
	g_assert_cmpint(fu_struct_efi_time_get_second(st_dst), ==, 45);
}

static void
fu_efi_timestamp_export_zero_func(void)
{
	g_autoptr(FuStructEfiTime) st = fu_struct_efi_time_new();
	g_autoptr(FwupdJsonObject) json_object = fwupd_json_object_new();

	/* all-zero fields are omitted */
	fu_efi_timestamp_export(st, json_object);
	g_assert_cmpint(fwupd_json_object_get_size(json_object), ==, 0);
}

int
main(int argc, char **argv)
{
	(void)g_setenv("G_TEST_SRCDIR", SRCDIR, FALSE);
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/fwupd/efi/load-option", fu_efi_load_option_func);
	g_test_add_func("/fwupd/efi/load-option/path", fu_efi_load_option_path_func);
	g_test_add_func("/fwupd/efi/load-option/hive", fu_efi_load_option_hive_func);
	g_test_add_func("/fwupd/efi/x509-signature", fu_efi_x509_signature_func);
	g_test_add_func("/fwupd/efi/signature-list", fu_efi_signature_list_func);
	g_test_add_func("/fwupd/efi/signature-list/external", fu_efi_signature_list_external_func);
	g_test_add_func("/fwupd/efi/signature-list/svn", fu_efi_signature_list_svn_func);
	g_test_add_func("/fwupd/efi/signature-list/svn/build",
			fu_efi_signature_list_svn_build_func);
#ifdef HAVE_GNUTLS
	g_test_add_func("/fwupd/efi/variable-authentication2",
			fu_efi_variable_authentication2_func);
	g_test_add_func("/fwupd/efi/variable-authentication2/pqc",
			fu_efi_variable_authentication2_pqc_func);
	g_test_add_func("/fwupd/efi/variable-authentication2/pqc-large",
			fu_efi_variable_authentication2_pqc_large_func);
	g_test_add_func("/fwupd/efi/x509-certificate/composite",
			fu_efi_x509_certificate_composite_func);
#endif
	g_test_add_func("/fwupd/efi/lz77/decompressor", fu_efi_lz77_decompressor_func);
	g_test_add_func("/fwupd/efi/timestamp/roundtrip", fu_efi_timestamp_roundtrip_func);
	g_test_add_func("/fwupd/efi/timestamp/export-zero", fu_efi_timestamp_export_zero_func);
	return g_test_run();
}
