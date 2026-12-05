/*
 * Copyright 2025 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define G_LOG_DOMAIN "FuEfiVariableAuthentication2"

#include "config.h"

#include "fu-byte-array.h"
#include "fu-common.h"
#include "fu-efi-struct.h"
#include "fu-efi-variable-authentication2.h"
#include "fu-input-stream.h"
#include "fu-mem.h"
#include "fu-partial-input-stream.h"
#include "fu-pkcs7.h"

/**
 * FuEfiVariableAuthentication2:
 *
 * A UEFI signature list typically found in the `KEKUpdate.bin` and `DBXUpdate.bin` files.
 *
 * See also: [class@FuFirmware]
 */

struct _FuEfiVariableAuthentication2 {
	FuEfiSignatureList parent_instance;
	GPtrArray *signers;
};

G_DEFINE_TYPE(FuEfiVariableAuthentication2,
	      fu_efi_variable_authentication2,
	      FU_TYPE_EFI_SIGNATURE_LIST)

/**
 * fu_efi_variable_authentication2_get_signers:
 * @self: A #FuEfiVariableAuthentication2
 *
 * Returns the certificates that signed the variable.
 *
 * Returns: (transfer full) (element-type FuX509Certificate): certificates
 **/
GPtrArray *
fu_efi_variable_authentication2_get_signers(FuEfiVariableAuthentication2 *self)
{
	g_return_val_if_fail(FU_IS_EFI_VARIABLE_AUTHENTICATION2(self), NULL);
	return g_ptr_array_ref(self->signers);
}

static void
fu_efi_variable_authentication2_export(FuFirmware *firmware,
				       FuFirmwareExportFlags flags,
				       FwupdJsonObject *json_object)
{
	FuEfiVariableAuthentication2 *self = FU_EFI_VARIABLE_AUTHENTICATION2(firmware);
	g_autoptr(FwupdJsonArray) json_signers = fwupd_json_array_new();

	for (guint i = 0; i < self->signers->len; i++) {
		FuFirmware *img = g_ptr_array_index(self->signers, i);
		g_autoptr(FwupdJsonObject) json_firmware = fwupd_json_object_new();
		fu_firmware_export(img, flags, json_firmware);
		fwupd_json_array_add_object(json_signers, json_firmware);
	}
	fwupd_json_object_add_array(json_object, "signers", json_signers);
}

static gboolean
fu_efi_variable_authentication2_validate(FuFirmware *firmware,
					 FuInputStream *stream,
					 gsize offset,
					 GError **error)
{
	return fu_struct_efi_variable_authentication2_validate_stream(stream, offset, error);
}

/* reads the ASN.1 header of a SEQUENCE, supporting any DER length form up to 4 bytes */
static gboolean
fu_efi_variable_authentication2_read_sequence_header(const guint8 *buf,
						     gsize bufsz,
						     gsize *hdrsz,
						     gsize *contentsz,
						     GError **error)
{
	guint8 tag = 0;
	guint8 len0 = 0;
	gsize sz = 0;

	if (!fu_memread_uint8_safe(buf, bufsz, 0x0, &tag, error))
		return FALSE;
	if (tag != 0x30) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "not ASN.1 SEQUENCE, got 0x%x",
			    tag);
		return FALSE;
	}
	if (!fu_memread_uint8_safe(buf, bufsz, 0x1, &len0, error))
		return FALSE;
	if ((len0 & 0x80) == 0) {
		*hdrsz = 2;
		*contentsz = len0;
		return TRUE;
	}
	if (len0 == 0x80 || (len0 & 0x7F) > 4) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "unsupported ASN.1 length 0x%x",
			    len0);
		return FALSE;
	}
	for (guint i = 0; i < (guint)(len0 & 0x7F); i++) {
		guint8 tmp = 0;
		if (!fu_memread_uint8_safe(buf, bufsz, 0x2 + i, &tmp, error))
			return FALSE;
		sz = (sz << 8) | tmp;
	}
	*hdrsz = 2 + (len0 & 0x7F);
	*contentsz = sz;
	return TRUE;
}

/* appends a DER definite length, using the minimum number of bytes */
static void
fu_efi_variable_authentication2_append_der_length(GByteArray *buf, gsize sz)
{
	guint8 nbytes = 0;
	if (sz < 0x80) {
		fu_byte_array_append_uint8(buf, (guint8)sz);
		return;
	}
	for (gsize tmp = sz; tmp != 0; tmp >>= 8)
		nbytes++;
	fu_byte_array_append_uint8(buf, 0x80 | nbytes);
	for (guint8 i = nbytes; i > 0; i--)
		fu_byte_array_append_uint8(buf, (guint8)(sz >> ((i - 1) * 8)));
}

/*
 * UEFI §8.2.2 omits the PKCS#7 ContentInfo wrapper around SignedData in
 * EFI_VARIABLE_AUTHENTICATION_2, whereas gnutls_pkcs7_import() only accepts
 * ContentInfo-wrapped DER (and rejects BER indefinite-length encoding).
 *
 * with ContentInfo:
 *    30 82 05 90 -- SEQUENCE (1424 BYTES) -- ContentInfo
 *       06 09 -- OBJECT-IDENTIFIER (9 BYTES) -- ContentType
 *          2a 86 48 86 f7 0d 01 07 02 -- signedData [1.2.840.113549.1.7.2]
 *       a0 82 05 81 -- CONTEXT-SPECIFIC CONSTRUCTED TAG 0 (1409 BYTES) -- content
 *
 * without ContentInfo:
 *          30 82 05 7d -- SEQUENCE (1405 BYTES) -- SignedData
 *             02 01 01 -- INTEGER 1 -- Version
 *             31 0f -- SET (1 element) (15 BYTES) -- DigestAlgorithmIdentifiers
 *                30 0d -- SEQUENCE (13 BYTES) -- AlgorithmIdentifier
 *                   06 09 -- OBJECT-IDENTIFIER (9 BYTES) -- algorithm
 *                      60 86 48 01 65 03 04 02 01 -- sha256 [2.16.840.1.101.3.4.2.1]
 *                   05 00 -- NULL (0 BYTES) -- parameters
 */
static gboolean
fu_efi_variable_authentication2_add_content_info_prefix(GByteArray *buf, GError **error)
{
	gsize hdrsz = 0;
	gsize contentsz = 0;
	gsize signed_data_sz = 0;
	gsize explicit_sz = 0;
	const guint8 oid_signed_data[] =
	    {0x06, 0x09, 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x07, 0x02};
	g_autoptr(GByteArray) buf_prefix = g_byte_array_new();
	g_autoptr(GByteArray) buf_explicit = g_byte_array_new();

	/* check is ASN.1 SEQUENCE */
	if (!fu_efi_variable_authentication2_read_sequence_header(buf->data,
								  buf->len,
								  &hdrsz,
								  &contentsz,
								  error)) {
		g_prefix_error_literal(error, "not ASN.1 SEQUENCE: ");
		return FALSE;
	}

	/* this is wrapped in ContentInfo already? */
	if (fu_memcmp_safe(buf->data,
			   buf->len,
			   hdrsz,
			   oid_signed_data,
			   sizeof(oid_signed_data),
			   0x0,
			   sizeof(oid_signed_data),
			   NULL))
		return TRUE;

	/* total size of SignedData including its own header */
	signed_data_sz = hdrsz;
	if (!fu_size_checked_inc(&signed_data_sz, contentsz, error))
		return FALSE;
	if (signed_data_sz > buf->len) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "ASN.1 SEQUENCE length 0x%x exceeds buffer size 0x%x",
			    (guint)signed_data_sz,
			    buf->len);
		return FALSE;
	}

	/* add CONTEXT-SPECIFIC CONSTRUCTED TAG */
	fu_byte_array_append_uint8(buf_explicit, 0xA0);
	fu_efi_variable_authentication2_append_der_length(buf_explicit, signed_data_sz);
	explicit_sz = buf_explicit->len + signed_data_sz;

	/* add SEQUENCE */
	fu_byte_array_append_uint8(buf_prefix, 0x30);
	fu_efi_variable_authentication2_append_der_length(buf_prefix,
							  sizeof(oid_signed_data) + explicit_sz);

	/* add OBJECT-IDENTIFIER */
	g_byte_array_append(buf_prefix, oid_signed_data, sizeof(oid_signed_data));
	g_byte_array_append(buf_prefix, buf_explicit->data, buf_explicit->len);

	/* fix this up */
	g_byte_array_prepend(buf, buf_prefix->data, buf_prefix->len);
	return TRUE;
}

static gboolean
fu_efi_variable_authentication2_parse_pkcs7_certs(FuEfiVariableAuthentication2 *self,
						  GByteArray *buf,
						  GError **error)
{
	g_autoptr(FuPkcs7) pkcs7 = fu_pkcs7_new();
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GPtrArray) imgs = NULL;

	/* parse PKCS#7 blob */
	blob = g_bytes_new(buf->data, buf->len);
	if (!fu_firmware_parse_bytes(FU_FIRMWARE(pkcs7),
				     blob,
				     0x0,
				     FU_FIRMWARE_PARSE_FLAG_NONE,
				     error))
		return FALSE;

	/* add certificates that signed this variable */
	imgs = fu_firmware_get_images(FU_FIRMWARE(pkcs7));
	for (guint i = 0; i < imgs->len; i++) {
		FuFirmware *img = g_ptr_array_index(imgs, i);
		g_ptr_array_add(self->signers, g_object_ref(img));
	}

	/* success */
	return TRUE;
}

static gboolean
fu_efi_variable_authentication2_parse(FuFirmware *firmware,
				      FuInputStream *stream,
				      FuFirmwareParseFlags flags,
				      GError **error)
{
	FuEfiVariableAuthentication2 *self = FU_EFI_VARIABLE_AUTHENTICATION2(firmware);
	gsize offset = FU_STRUCT_EFI_TIME_SIZE;
	g_autoptr(FuStructEfiVariableAuthentication2) st = NULL;
	g_autoptr(FuStructEfiWinCertificate) st_wincert = NULL;
	g_autoptr(FuInputStream) partial_stream = NULL;
	gboolean offset_tmp = 0;

	st = fu_struct_efi_variable_authentication2_parse_stream(stream, 0x0, error);
	if (st == NULL)
		return FALSE;

	/* parse the EFI_SIGNATURE_LIST blob past the EFI_TIME + WIN_CERTIFICATE */
	st_wincert = fu_struct_efi_variable_authentication2_get_auth_info(st);
	if (fu_struct_efi_win_certificate_get_length(st_wincert) > st_wincert->buf->len) {
		g_autoptr(GByteArray) buf = NULL;
		buf = fu_input_stream_read_byte_array(
		    stream,
		    offset + st_wincert->buf->len + offset_tmp,
		    fu_struct_efi_win_certificate_get_length(st_wincert) - st_wincert->buf->len,
		    NULL,
		    error);
		if (buf == NULL)
			return FALSE;
		if (!fu_efi_variable_authentication2_add_content_info_prefix(buf, error))
			return FALSE;
		if (!fu_efi_variable_authentication2_parse_pkcs7_certs(self, buf, error))
			return FALSE;
	}

	if (!fu_size_checked_inc(&offset,
				 fu_struct_efi_win_certificate_get_length(st_wincert),
				 error))
		return FALSE;
	partial_stream = fu_partial_input_stream_new(stream, offset, G_MAXSIZE, error);
	if (partial_stream == NULL)
		return FALSE;
	return FU_FIRMWARE_CLASS(fu_efi_variable_authentication2_parent_class)
	    ->parse(firmware, partial_stream, flags, error);
}

static GByteArray *
fu_efi_variable_authentication2_write(FuFirmware *firmware, GError **error)
{
	g_autoptr(FuStructEfiVariableAuthentication2) st =
	    fu_struct_efi_variable_authentication2_new();
	g_autoptr(GByteArray) buf = NULL;

	/* append EFI_SIGNATURE_LIST */
	buf =
	    FU_FIRMWARE_CLASS(fu_efi_variable_authentication2_parent_class)->write(firmware, error);
	if (buf == NULL)
		return NULL;
	fu_byte_array_append_array(st->buf, buf);

	/* success */
	return g_steal_pointer(&st->buf);
}

static void
fu_efi_variable_authentication2_add_magic(FuFirmware *firmware)
{
	fu_firmware_add_magic(firmware,
			      (const guint8 *)FU_STRUCT_EFI_WIN_CERTIFICATE_DEFAULT_GUID,
			      sizeof(fwupd_guid_t),
			      FU_STRUCT_EFI_VARIABLE_AUTHENTICATION2_OFFSET_AUTH_INFO +
				  FU_STRUCT_EFI_WIN_CERTIFICATE_OFFSET_GUID);
}

static void
fu_efi_variable_authentication2_init(FuEfiVariableAuthentication2 *self)
{
	fu_firmware_add_flag(FU_FIRMWARE(self), FU_FIRMWARE_FLAG_ALWAYS_SEARCH);
	self->signers = g_ptr_array_new_with_free_func((GDestroyNotify)g_object_unref);
}

static void
fu_efi_variable_authentication2_finalize(GObject *obj)
{
	FuEfiVariableAuthentication2 *self = FU_EFI_VARIABLE_AUTHENTICATION2(obj);
	g_ptr_array_unref(self->signers);
	G_OBJECT_CLASS(fu_efi_variable_authentication2_parent_class)->finalize(obj);
}

static void
fu_efi_variable_authentication2_class_init(FuEfiVariableAuthentication2Class *klass)
{
	FuFirmwareClass *firmware_class = FU_FIRMWARE_CLASS(klass);
	GObjectClass *object_class = G_OBJECT_CLASS(klass);
	object_class->finalize = fu_efi_variable_authentication2_finalize;
	firmware_class->validate = fu_efi_variable_authentication2_validate;
	firmware_class->parse = fu_efi_variable_authentication2_parse;
	firmware_class->export = fu_efi_variable_authentication2_export;
	firmware_class->write = fu_efi_variable_authentication2_write;
	firmware_class->add_magic = fu_efi_variable_authentication2_add_magic;
	fu_firmware_add_image_gtype(firmware_class, FU_TYPE_EFI_SIGNATURE_LIST);
}
