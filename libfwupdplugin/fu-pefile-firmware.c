/*
 * Copyright 2023 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define G_LOG_DOMAIN "FuFirmware"

#include "config.h"

#include "fu-byte-array.h"
#include "fu-bytes.h"
#include "fu-common.h"
#include "fu-composite-input-stream.h"
#include "fu-coswid-collection.h"
#include "fu-csv-firmware.h"
#include "fu-input-stream.h"
#include "fu-json-firmware.h"
#include "fu-linear-firmware.h"
#include "fu-partial-input-stream.h"
#include "fu-pefile-firmware.h"
#include "fu-pefile-struct.h"
#include "fu-pkcs7-private.h"
#include "fu-sbatlevel-section.h"
#include "fu-string.h"
#include "fu-x509-certificate.h"

/**
 * FuPefileFirmware:
 *
 * A PE file consists of a Microsoft MS-DOS stub, the PE signature, the COFF file header, and an
 * optional header, followed by section data.
 *
 * Documented:
 * https://learn.microsoft.com/en-gb/windows/win32/debug/pe-format
 */

typedef struct {
	gchar *authenticode_hash;
	guint16 subsystem_id;
	GPtrArray *certificates; /* element-type FuX509Certificate */
	gboolean certificates_incomplete;
	FuPeWinCertificateType certificate_type;
} FuPefileFirmwarePrivate;

G_DEFINE_TYPE_WITH_PRIVATE(FuPefileFirmware, fu_pefile_firmware, FU_TYPE_FIRMWARE)
#define GET_PRIVATE(o) (fu_pefile_firmware_get_instance_private(o))

#define FU_PEFILE_SECTION_ID_STRTAB_SIZE 16

#define FU_PEFILE_FIRMWARE_SYMBOLS_MAX 1000000

#define FU_PEFILE_FIRMWARE_CERTIFICATES_MAX 32

/* EFI_CERT_TYPE_PKCS7_GUID */
#define FU_PEFILE_FIRMWARE_CERT_TYPE_PKCS7_GUID "4aafd29d-68df-49ee-8aa9-347d375665a7"

static void
fu_pefile_firmware_export(FuFirmware *firmware,
			  FuFirmwareExportFlags flags,
			  FwupdJsonObject *json_object)
{
	FuPefileFirmware *self = FU_PEFILE_FIRMWARE(firmware);
	FuPefileFirmwarePrivate *priv = GET_PRIVATE(self);
	const gchar *subsystem_str = fu_coff_subsystem_to_string(priv->subsystem_id);
	if (priv->authenticode_hash != NULL)
		fwupd_json_object_add_string(json_object,
					     "authenticode_hash",
					     priv->authenticode_hash);
	if (subsystem_str != NULL)
		fwupd_json_object_add_string(json_object, "subsystem", subsystem_str);
	for (guint i = 0; i < priv->certificates->len; i++) {
		FuX509Certificate *crt = g_ptr_array_index(priv->certificates, i);
		g_autofree gchar *key = g_strdup_printf("certificate_%02u", i);
		const gchar *subject = fu_x509_certificate_get_subject(crt);
		if (subject != NULL)
			fwupd_json_object_add_string(json_object, key, subject);
	}
}

static gboolean
fu_pefile_firmware_validate(FuFirmware *firmware,
			    FuInputStream *stream,
			    gsize offset,
			    GError **error)
{
	return fu_struct_pe_dos_header_validate_stream(stream, offset, error);
}

typedef struct {
	gsize offset;
	gsize size;
	gchar *name;
} FuPefileFirmwareRegion;

static void
fu_pefile_firmware_add_region(GPtrArray *regions, const gchar *name, gsize offset, gsize size)
{
	FuPefileFirmwareRegion *r = g_new0(FuPefileFirmwareRegion, 1);
	r->name = g_strdup(name);
	r->offset = offset;
	r->size = size;
	g_ptr_array_add(regions, r);
}

static void
fu_pefile_firmware_region_free(FuPefileFirmwareRegion *r)
{
	g_free(r->name);
	g_free(r);
}

static gint
fu_pefile_firmware_region_sort_cb(gconstpointer a, gconstpointer b)
{
	const FuPefileFirmwareRegion *r1 = *((const FuPefileFirmwareRegion **)a);
	const FuPefileFirmwareRegion *r2 = *((const FuPefileFirmwareRegion **)b);
	if (r1->offset < r2->offset)
		return -1;
	if (r1->offset > r2->offset)
		return 1;
	return 0;
}

static gboolean
fu_pefile_firmware_parse_section(FuPefileFirmware *self,
				 FuInputStream *stream,
				 guint idx,
				 gsize hdr_offset,
				 gsize strtab_offset,
				 GPtrArray *regions,
				 FuFirmwareParseFlags flags,
				 GError **error)
{
	g_autofree gchar *sect_id = NULL;
	g_autofree gchar *sect_id_tmp = NULL;
	g_autoptr(FuFirmware) img = NULL;
	g_autoptr(FuStructPeCoffSection) st = NULL;

	st = fu_struct_pe_coff_section_parse_stream(stream, hdr_offset, error);
	if (st == NULL) {
		g_prefix_error_literal(error, "failed to read section: ");
		return FALSE;
	}
	sect_id_tmp = fu_struct_pe_coff_section_get_name(st);
	if (sect_id_tmp == NULL) {
		sect_id = g_strdup_printf(".nul%04x", idx);
	} else if (sect_id_tmp[0] == '/') {
		guint64 str_idx = 0x0;
		guint8 buf[FU_PEFILE_SECTION_ID_STRTAB_SIZE] = {0};
		gsize read_offset;

		if (!fu_strtoull(sect_id_tmp + 1,
				 &str_idx,
				 0,
				 G_MAXUINT32,
				 FU_INTEGER_BASE_10,
				 error)) {
			g_prefix_error(error, "failed to parse section ID '%s': ", sect_id_tmp + 1);
			return FALSE;
		}

		/* calculate string table offset with overflow checking */
		read_offset = strtab_offset;
		if (!fu_size_checked_inc(&read_offset, str_idx, error)) {
			g_prefix_error(error, "string table offset overflow for section %u: ", idx);
			return FALSE;
		}
		if (!fu_input_stream_read_safe(stream,
					       buf,
					       sizeof(buf),
					       0x0,
					       read_offset, /* seek */
					       sizeof(buf),
					       error))
			return FALSE;
		sect_id = fu_strsafe((const gchar *)buf, sizeof(buf));
		if (sect_id == NULL) {
			g_set_error_literal(error,
					    FWUPD_ERROR,
					    FWUPD_ERROR_INVALID_DATA,
					    "no section name");
			return FALSE;
		}
	} else {
		sect_id = g_steal_pointer(&sect_id_tmp);
	}

	/* create new firmware */
	if (g_strcmp0(sect_id, ".sbom") == 0) {
		img = fu_coswid_collection_new();
	} else if (g_strcmp0(sect_id, ".sbat") == 0 || g_strcmp0(sect_id, ".sbata") == 0 ||
		   g_strcmp0(sect_id, ".sbatl") == 0) {
		img = fu_csv_firmware_new();
		fu_csv_firmware_add_column_id(FU_CSV_FIRMWARE(img), "$id");
		fu_csv_firmware_add_column_id(FU_CSV_FIRMWARE(img), "$version_raw");
		fu_csv_firmware_add_column_id(FU_CSV_FIRMWARE(img), "vendor_name");
		fu_csv_firmware_add_column_id(FU_CSV_FIRMWARE(img), "vendor_package_name");
		fu_csv_firmware_add_column_id(FU_CSV_FIRMWARE(img), "$version");
		fu_csv_firmware_add_column_id(FU_CSV_FIRMWARE(img), "vendor_url");
		fu_csv_firmware_set_write_column_ids(FU_CSV_FIRMWARE(img), FALSE);
	} else if (g_strcmp0(sect_id, ".sbatlevel") == 0) {
		img = fu_sbatlevel_section_new();
	} else if (g_strcmp0(sect_id, ".pkgnote") == 0) {
		img = fu_json_firmware_new();
	} else {
		img = fu_firmware_new();
	}
	fu_firmware_set_id(img, sect_id);
	fu_firmware_set_idx(img, idx);

	/* add data */
	if (fu_struct_pe_coff_section_get_virtual_size(st) > 0) {
		guint32 sect_offset = fu_struct_pe_coff_section_get_pointer_to_raw_data(st);
		guint32 sect_size = fu_struct_pe_coff_section_get_virtual_size(st);
		g_autoptr(FuInputStream) img_stream = NULL;

		/* use the raw data size if the section is compressed */
		if (fu_struct_pe_coff_section_get_virtual_size(st) >
		    fu_struct_pe_coff_section_get_size_of_raw_data(st)) {
			g_debug("virtual size 0x%x bigger than raw data, truncating to 0x%x",
				sect_size,
				fu_struct_pe_coff_section_get_size_of_raw_data(st));
			sect_size = fu_struct_pe_coff_section_get_size_of_raw_data(st);
		}

		fu_firmware_set_offset(img, sect_offset);
		img_stream = fu_partial_input_stream_new(stream, sect_offset, sect_size, error);
		if (img_stream == NULL) {
			g_prefix_error_literal(error, "failed to cut raw PE data: ");
			return FALSE;
		}
		if (!fu_firmware_parse_stream(img, img_stream, 0x0, flags, error)) {
			g_prefix_error(error, "failed to parse raw data %s: ", sect_id);
			return FALSE;
		}

		/* add region for Authenticode checksum */
		fu_pefile_firmware_add_region(regions,
					      sect_id,
					      sect_offset,
					      fu_struct_pe_coff_section_get_size_of_raw_data(st));
	}

	/* add image */
	if (!fu_firmware_add_image(FU_FIRMWARE(self), img, error)) {
		g_prefix_error(error, "failed to add %s: ", sect_id);
		return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_pefile_firmware_parse_certificate(FuPefileFirmware *self,
				     FuInputStream *stream,
				     gsize offset,
				     gsize length,
				     FuFirmwareParseFlags flags,
				     GError **error)
{
	FuPefileFirmwarePrivate *priv = GET_PRIVATE(self);
	gsize dersz = 0;
	g_autoptr(GByteArray) hdr = NULL;
	g_autoptr(FuInputStream) partial_stream = NULL;
	g_autoptr(FuPkcs7) pkcs7 = fu_pkcs7_new();
	g_autoptr(GPtrArray) imgs = NULL;

	/* dwLength can include the zero padding to the next quadword. The DER itself
	 * can end in zero, so use the outer SEQUENCE to find where padding starts. */
	hdr = fu_input_stream_read_byte_array(stream,
					      offset,
					      MIN(length, FU_PKCS7_SEQUENCE_HEADER_SIZE_MAX),
					      NULL,
					      error);
	if (hdr == NULL || !fu_pkcs7_get_sequence_size(hdr, NULL, &dersz, error))
		return FALSE;
	if (length != dersz && length != fu_common_align_up(dersz, FU_FIRMWARE_ALIGNMENT_8)) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "invalid WIN_CERTIFICATE payload size 0x%x for PKCS#7 size 0x%x",
			    (guint)length,
			    (guint)dersz);
		return FALSE;
	}
	for (gsize i = dersz; i < length; i++) {
		guint8 tmp = 0;
		if (!fu_input_stream_read_u8(stream, offset + i, &tmp, error))
			return FALSE;
		if (tmp != 0x00) {
			g_set_error_literal(error,
					    FWUPD_ERROR,
					    FWUPD_ERROR_INVALID_DATA,
					    "nonzero WIN_CERTIFICATE padding");
			return FALSE;
		}
	}
	partial_stream = fu_partial_input_stream_new(stream, offset, dersz, error);
	if (partial_stream == NULL)
		return FALSE;
	if (!fu_firmware_parse_stream(FU_FIRMWARE(pkcs7), partial_stream, 0x0, flags, error))
		return FALSE;
	imgs = fu_firmware_get_images(FU_FIRMWARE(pkcs7));
	for (guint i = 0; i < imgs->len; i++) {
		FuFirmware *img = g_ptr_array_index(imgs, i);
		if (priv->certificates->len >= FU_PEFILE_FIRMWARE_CERTIFICATES_MAX) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "too many certificates, limit is %u",
				    (guint)FU_PEFILE_FIRMWARE_CERTIFICATES_MAX);
			return FALSE;
		}
		g_ptr_array_add(priv->certificates, g_object_ref(img));
	}

	/* success */
	return TRUE;
}

/* a WIN_CERTIFICATE_UEFI_GUID wrapper, where only PKCS#7 signed data is supported */
static gboolean
fu_pefile_firmware_parse_win_certificate_efi_guid(FuPefileFirmware *self,
						  FuInputStream *stream,
						  gsize offset,
						  gsize length,
						  FuFirmwareParseFlags flags,
						  GError **error)
{
	g_autofree gchar *cert_type = NULL;
	g_autoptr(FuStructPeWinCertificateUefiGuid) st_guid = NULL;

	if (length < FU_STRUCT_PE_WIN_CERTIFICATE_UEFI_GUID_SIZE) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "invalid WIN_CERTIFICATE_UEFI_GUID length 0x%x",
			    (guint)length);
		return FALSE;
	}
	st_guid = fu_struct_pe_win_certificate_uefi_guid_parse_stream(stream, offset, error);
	if (st_guid == NULL)
		return FALSE;
	cert_type =
	    fwupd_guid_to_string(fu_struct_pe_win_certificate_uefi_guid_get_cert_type(st_guid),
				 FWUPD_GUID_FLAG_MIXED_ENDIAN);
	if (g_strcmp0(cert_type, FU_PEFILE_FIRMWARE_CERT_TYPE_PKCS7_GUID) != 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "WIN_CERTIFICATE_UEFI_GUID type %s not supported",
			    cert_type);
		return FALSE;
	}
	return fu_pefile_firmware_parse_certificate(
	    self,
	    stream,
	    offset + FU_STRUCT_PE_WIN_CERTIFICATE_UEFI_GUID_SIZE,
	    length - FU_STRUCT_PE_WIN_CERTIFICATE_UEFI_GUID_SIZE,
	    flags,
	    error);
}

/* the WIN_CERTIFICATE data is either PKCS#7 signed data, or a WIN_CERTIFICATE_UEFI_GUID wrapper */
static gboolean
fu_pefile_firmware_parse_win_certificate(FuPefileFirmware *self,
					 FuInputStream *stream,
					 FuStructPeWinCertificate *st,
					 gsize offset,
					 gsize length,
					 FuFirmwareParseFlags flags,
					 GError **error)
{
	FuPeWinCertificateType certificate_type =
	    fu_struct_pe_win_certificate_get_certificate_type(st);

	if (certificate_type == FU_PE_WIN_CERTIFICATE_TYPE_PKCS_SIGNED_DATA) {
		return fu_pefile_firmware_parse_certificate(
		    self,
		    stream,
		    offset + FU_STRUCT_PE_WIN_CERTIFICATE_SIZE,
		    length - FU_STRUCT_PE_WIN_CERTIFICATE_SIZE,
		    flags,
		    error);
	}
	if (certificate_type == FU_PE_WIN_CERTIFICATE_TYPE_EFI_GUID) {
		return fu_pefile_firmware_parse_win_certificate_efi_guid(self,
									 stream,
									 offset,
									 length,
									 flags,
									 error);
	}
	g_set_error(error,
		    FWUPD_ERROR,
		    FWUPD_ERROR_NOT_SUPPORTED,
		    "WIN_CERTIFICATE type %s [0x%x] not supported",
		    fu_pe_win_certificate_type_to_string(certificate_type),
		    certificate_type);
	return FALSE;
}

/* the attribute certificate table is a list of 8-byte aligned WIN_CERTIFICATE entries */
static gboolean
fu_pefile_firmware_parse_certificates(FuPefileFirmware *self,
				      FuInputStream *stream,
				      gsize offset,
				      gsize size,
				      FuFirmwareParseFlags flags,
				      GError **error)
{
	gsize offset_end = offset;

	if (!fu_size_checked_inc(&offset_end, size, error))
		return FALSE;
	while (offset + FU_STRUCT_PE_WIN_CERTIFICATE_SIZE <= offset_end) {
		gsize length;
		g_autoptr(FuStructPeWinCertificate) st = NULL;

		st = fu_struct_pe_win_certificate_parse_stream(stream, offset, error);
		if (st == NULL)
			return FALSE;
		length = fu_struct_pe_win_certificate_get_length(st);
		if (length < FU_STRUCT_PE_WIN_CERTIFICATE_SIZE || length > offset_end - offset) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "invalid WIN_CERTIFICATE length 0x%x",
				    (guint)length);
			return FALSE;
		}
		if (!fu_pefile_firmware_parse_win_certificate(self,
							      stream,
							      st,
							      offset,
							      length,
							      flags,
							      error))
			return FALSE;
		if (!fu_size_checked_inc(&offset, fu_common_align_up(length, 3), error))
			return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_pefile_firmware_parse(FuFirmware *firmware,
			 FuInputStream *stream,
			 FuFirmwareParseFlags flags,
			 GError **error)
{
	FuPefileFirmware *self = FU_PEFILE_FIRMWARE(firmware);
	FuPefileFirmwarePrivate *priv = GET_PRIVATE(self);
	guint32 cert_table_offset = 0;
	guint32 cert_table_sz = 0;
	gsize offset = 0;
	gsize region_end;
	gsize streamsz = 0;
	gsize strtab_offset;
	gsize subsystem_offset;
	gsize symbols_sz_safe = 0;
	guint32 nr_sections;
	guint32 nr_symbols;
	guint64 symbols_sz;
	g_autoptr(FuStructPeCoffFileHeader) st_coff = NULL;
	g_autoptr(FuStructPeDosHeader) st_doshdr = NULL;
	g_autoptr(GPtrArray) regions = NULL;
	g_autoptr(FuInputStream) composite_stream = fu_composite_input_stream_new();

	/* get size */
	if (!fu_input_stream_size(stream, &streamsz, error))
		return FALSE;

	/* parse the DOS header to get the COFF header */
	st_doshdr = fu_struct_pe_dos_header_parse_stream(stream, offset, error);
	if (st_doshdr == NULL) {
		g_prefix_error_literal(error, "failed to read DOS header: ");
		return FALSE;
	}
	if (!fu_size_checked_inc(&offset, fu_struct_pe_dos_header_get_lfanew(st_doshdr), error))
		return FALSE;
	st_coff = fu_struct_pe_coff_file_header_parse_stream(stream, offset, error);
	if (st_coff == NULL) {
		g_prefix_error_literal(error, "failed to read COFF header: ");
		return FALSE;
	}
	if (!fu_size_checked_inc(&offset, st_coff->buf->len, error)) {
		g_prefix_error_literal(error, "header offset overflow: ");
		return FALSE;
	}

	regions = g_ptr_array_new_with_free_func((GDestroyNotify)fu_pefile_firmware_region_free);

	/* 1st Authenticode region */
	region_end = offset;
	if (!fu_size_checked_inc(&region_end,
				 FU_STRUCT_PE_COFF_OPTIONAL_HEADER64_OFFSET_CHECKSUM,
				 error))
		return FALSE;
	fu_pefile_firmware_add_region(regions, "pre-cksum", 0x0, region_end);

	/* 2nd Authenticode region */
	subsystem_offset = offset;
	if (!fu_size_checked_inc(&subsystem_offset,
				 FU_STRUCT_PE_COFF_OPTIONAL_HEADER64_OFFSET_SUBSYSTEM,
				 error))
		return FALSE;
	if (!fu_input_stream_read_safe(stream,
				       (guint8 *)&priv->subsystem_id,
				       sizeof(priv->subsystem_id),
				       0x0,
				       subsystem_offset, /* seek */
				       sizeof(priv->subsystem_id),
				       error))
		return FALSE;
	fu_pefile_firmware_add_region(
	    regions,
	    "chksum->cert-table",
	    subsystem_offset,
	    FU_STRUCT_PE_COFF_OPTIONAL_HEADER64_OFFSET_CERTIFICATE_TABLE -
		FU_STRUCT_PE_COFF_OPTIONAL_HEADER64_OFFSET_SUBSYSTEM); /* end */

	/* verify optional extra header */
	if (fu_struct_pe_coff_file_header_get_size_of_optional_header(st_coff) > 0) {
		g_autoptr(FuStructPeCoffOptionalHeader64) st_opt =
		    fu_struct_pe_coff_optional_header64_parse_stream(stream, offset, error);
		if (st_opt == NULL) {
			g_prefix_error_literal(error, "failed to read optional header: ");
			return FALSE;
		}

		/* 3rd Authenticode region */
		if (fu_struct_pe_coff_optional_header64_get_size_of_headers(st_opt) > 0) {
			gsize debug_table_offset = offset;
			gsize size_of_headers =
			    fu_struct_pe_coff_optional_header64_get_size_of_headers(st_opt);

			if (!fu_size_checked_inc(
				&debug_table_offset,
				FU_STRUCT_PE_COFF_OPTIONAL_HEADER64_OFFSET_DEBUG_TABLE,
				error))
				return FALSE;

			if (size_of_headers < debug_table_offset) {
				g_set_error(error,
					    FWUPD_ERROR,
					    FWUPD_ERROR_INVALID_DATA,
					    "header size too small: 0x%x < 0x%x",
					    (guint)size_of_headers,
					    (guint)debug_table_offset);
				return FALSE;
			}

			fu_pefile_firmware_add_region(regions,
						      "cert-table->end-of-headers",
						      debug_table_offset,
						      size_of_headers - debug_table_offset);
		}

		/* 4th Authenticode region */
		cert_table_offset =
		    fu_struct_pe_coff_optional_header64_get_certificate_table(st_opt);
		cert_table_sz =
		    fu_struct_pe_coff_optional_header64_get_size_of_certificate_table(st_opt);

		if (!fu_size_checked_inc(
			&offset,
			fu_struct_pe_coff_file_header_get_size_of_optional_header(st_coff),
			error))
			return FALSE;
	}

	/* read number of sections */
	nr_sections = fu_struct_pe_coff_file_header_get_number_of_sections(st_coff);
	if (nr_sections == 0) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_FILE,
				    "invalid number of sections");
		return FALSE;
	}
	strtab_offset = fu_struct_pe_coff_file_header_get_pointer_to_symbol_table(st_coff);

	nr_symbols = fu_struct_pe_coff_file_header_get_number_of_symbols(st_coff);
	if (nr_symbols > FU_PEFILE_FIRMWARE_SYMBOLS_MAX) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "excessive number of symbols: %u",
			    nr_symbols);
		return FALSE;
	}
	symbols_sz = (guint64)nr_symbols * FU_STRUCT_PE_COFF_SYMBOL_SIZE;
	if (!fu_size_from_uint64(symbols_sz, &symbols_sz_safe, error))
		return FALSE;
	if (!fu_size_checked_inc(&strtab_offset, symbols_sz_safe, error))
		return FALSE;

	/* read out each section */
	for (guint idx = 0; idx < nr_sections; idx++) {
		if (!fu_pefile_firmware_parse_section(self,
						      stream,
						      idx,
						      offset,
						      strtab_offset,
						      regions,
						      flags,
						      error)) {
			g_prefix_error(error, "failed to read section 0x%x: ", idx);
			return FALSE;
		}
		if (!fu_size_checked_inc(&offset, FU_STRUCT_PE_COFF_SECTION_SIZE, error)) {
			g_prefix_error(error, "section %u offset overflow: ", idx);
			return FALSE;
		}
	}

	/* make sure ordered by address */
	g_ptr_array_sort(regions, fu_pefile_firmware_region_sort_cb);

	/* for the data at the end of the image */
	if (regions->len > 0) {
		FuPefileFirmwareRegion *r = g_ptr_array_index(regions, regions->len - 1);
		gsize offset_end = r->offset;
		gsize end_with_cert;

		/* check for overflow when calculating region end */
		if (!fu_size_checked_inc(&offset_end, r->size, error))
			return FALSE;

		/* sanity check */
		if (offset_end > streamsz) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "section extends beyond file boundary: 0x%x > 0x%x",
				    (guint)offset_end,
				    (guint)streamsz);
			return FALSE;
		}

		/* check for overflow when adding certificate table size */
		end_with_cert = offset_end;
		if (!fu_size_checked_inc(&end_with_cert, cert_table_sz, error))
			return FALSE;

		if (end_with_cert > streamsz) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "certificate table extends beyond file: 0x%x + 0x%x > 0x%x",
				    (guint)offset_end,
				    cert_table_sz,
				    (guint)streamsz);
			return FALSE;
		}
		fu_pefile_firmware_add_region(regions,
					      "tabledata->cert-table",
					      offset_end,
					      streamsz - end_with_cert);
	}

	/* calculate the checksum we would find in the dbx */
	for (guint i = 0; i < regions->len; i++) {
		FuPefileFirmwareRegion *r = g_ptr_array_index(regions, i);
		g_autoptr(FuInputStream) partial_stream = NULL;

		if (r->size == 0)
			continue;
		g_debug("authenticode region %s: 0x%04x -> 0x%04x [0x%04x]",
			r->name,
			(guint)r->offset,
			(guint)(r->offset + r->size),
			(guint)r->size);
		partial_stream = fu_partial_input_stream_new(stream, r->offset, r->size, error);
		if (partial_stream == NULL) {
			g_prefix_error_literal(error, "failed to cut Authenticode region: ");
			return FALSE;
		}
		if (!fu_composite_input_stream_add_partial_stream(
			FU_COMPOSITE_INPUT_STREAM(composite_stream),
			FU_PARTIAL_INPUT_STREAM(partial_stream),
			error))
			return FALSE;
	}
	priv->authenticode_hash =
	    fu_input_stream_compute_checksum(composite_stream, G_CHECKSUM_SHA256, error);
	if (priv->authenticode_hash == NULL)
		return FALSE;

	/* the X.509 certificates used to sign the image, which are optional as the image may not
	 * be signed, or we may not have support for parsing PKCS#7 -- this is recorded so that an
	 * unsigned image can be distinguished from one where the signature was not understood */
	g_ptr_array_set_size(priv->certificates, 0);
	priv->certificates_incomplete = FALSE;
	if (cert_table_offset != 0 && cert_table_sz != 0) {
		g_autoptr(GError) error_local = NULL;
		if (!fu_pefile_firmware_parse_certificates(self,
							   stream,
							   cert_table_offset,
							   cert_table_sz,
							   flags,
							   &error_local)) {
			g_debug("ignoring certificate table: %s", error_local->message);
			g_ptr_array_set_size(priv->certificates, 0);
			priv->certificates_incomplete = TRUE;
		}
	}

	/* success */
	return TRUE;
}

typedef struct {
	GByteArray *buf;
	gchar *id;
	gsize offset;
	gsize bufsz_aligned;
} FuPefileSection;

static void
fu_pefile_firmware_section_free(FuPefileSection *section)
{
	if (section->buf != NULL)
		g_byte_array_unref(section->buf);
	g_free(section->id);
	g_free(section);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(FuPefileSection, fu_pefile_firmware_section_free)

/* a single WIN_CERTIFICATE containing a certs-only PKCS#7 bundle, padded to 8 bytes */
static GByteArray *
fu_pefile_firmware_write_certificates(FuPefileFirmware *self, GError **error)
{
	FuPefileFirmwarePrivate *priv = GET_PRIVATE(self);
	g_autoptr(FuPkcs7) pkcs7 = fu_pkcs7_new();
	g_autoptr(FuStructPeWinCertificate) st = fu_struct_pe_win_certificate_new();
	g_autoptr(GByteArray) buf = NULL;

	if (priv->certificates->len > FU_PEFILE_FIRMWARE_CERTIFICATES_MAX) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "too many certificates, limit is %u",
			    (guint)FU_PEFILE_FIRMWARE_CERTIFICATES_MAX);
		return NULL;
	}
	for (guint i = 0; i < priv->certificates->len; i++) {
		FuFirmware *crt = g_ptr_array_index(priv->certificates, i);
		if (!fu_firmware_add_image(FU_FIRMWARE(pkcs7), crt, error))
			return NULL;
	}
	buf = fu_firmware_write_array(FU_FIRMWARE(pkcs7), error);
	if (buf == NULL)
		return NULL;
	fu_struct_pe_win_certificate_set_certificate_type(st, priv->certificate_type);

	/* WIN_CERTIFICATE_UEFI_GUID has EFI_CERT_TYPE_PKCS7_GUID before the signed data */
	if (priv->certificate_type == FU_PE_WIN_CERTIFICATE_TYPE_EFI_GUID) {
		fwupd_guid_t guid = {0x0};
		if (!fwupd_guid_from_string(FU_PEFILE_FIRMWARE_CERT_TYPE_PKCS7_GUID,
					    &guid,
					    FWUPD_GUID_FLAG_MIXED_ENDIAN,
					    error))
			return NULL;
		g_byte_array_append(st->buf, (const guint8 *)&guid, sizeof(guid));
	}
	fu_struct_pe_win_certificate_set_length(st, st->buf->len + buf->len);
	fu_byte_array_append_array(st->buf, buf);

	/* leave the alignment padding outside dwLength */
	fu_byte_array_set_size(st->buf, fu_common_align_up(st->buf->len, 3), 0x0);
	return g_steal_pointer(&st->buf);
}

static GByteArray *
fu_pefile_firmware_write(FuFirmware *firmware, GError **error)
{
	FuPefileFirmware *self = FU_PEFILE_FIRMWARE(firmware);
	FuPefileFirmwarePrivate *priv = GET_PRIVATE(self);
	gsize offset = 0;
	g_autoptr(GPtrArray) imgs = fu_firmware_get_images(firmware);
	g_autoptr(FuStructPeDosHeader) st = fu_struct_pe_dos_header_new();
	g_autoptr(FuStructPeCoffFileHeader) st_hdr = fu_struct_pe_coff_file_header_new();
	g_autoptr(FuStructPeCoffOptionalHeader64) st_opt =
	    fu_struct_pe_coff_optional_header64_new();
	gsize strtab_sz = 0;
	g_autoptr(GByteArray) cert_table = NULL;
	g_autoptr(GByteArray) strtab = g_byte_array_new();
	g_autoptr(GPtrArray) sections =
	    g_ptr_array_new_with_free_func((GDestroyNotify)fu_pefile_firmware_section_free);

	/* calculate the offset for each of the sections */
	if (!fu_size_checked_inc(&offset, st->buf->len, error))
		return NULL;
	if (!fu_size_checked_inc(&offset, st_hdr->buf->len, error))
		return NULL;
	if (!fu_size_checked_inc(&offset, st_opt->buf->len, error))
		return NULL;
	if (!fu_size_checked_inc_product(&offset, FU_STRUCT_PE_COFF_SECTION_SIZE, imgs->len, error))
		return NULL;
	for (guint i = 0; i < imgs->len; i++) {
		g_autoptr(FuPefileSection) section = g_new0(FuPefileSection, 1);
		FuFirmware *img = g_ptr_array_index(imgs, i);

		section->offset = offset;
		section->buf = fu_firmware_write_array(img, error);
		if (section->buf == NULL)
			return NULL;
		if (section->buf->len == 0) {
			g_debug("skipping zero length section %u", i);
			continue;
		}
		/* the spec explicitly requires a "NUL-terminated UTF-8 string" */
		if (g_strcmp0(fu_firmware_get_id(img), ".pkgnote") == 0)
			fu_byte_array_append_uint8(section->buf, 0);
		section->id = g_strdup(fu_firmware_get_id(img));
		section->bufsz_aligned = fu_common_align_up(section->buf->len, 4);
		if (!fu_size_checked_inc(&offset, section->bufsz_aligned, error))
			return NULL;
		if (section->id != NULL && strlen(section->id) > 8) {
			if (!fu_size_checked_inc(&strtab_sz,
						 FU_PEFILE_SECTION_ID_STRTAB_SIZE,
						 error))
				return NULL;
		}
		g_ptr_array_add(sections, g_steal_pointer(&section));
	}

	/* export_table -> architecture_table */
	fu_struct_pe_coff_optional_header64_set_number_of_rva_and_sizes(st_opt, 7);

	/* attribute certificate table comes after the string table, 8-byte aligned */
	if (priv->certificates->len > 0) {
		gsize cert_table_offset = offset;
		if (!fu_size_checked_inc(&cert_table_offset, strtab_sz, error))
			return NULL;
		cert_table_offset = fu_common_align_up(cert_table_offset, 3);
		cert_table = fu_pefile_firmware_write_certificates(self, error);
		if (cert_table == NULL)
			return NULL;
		if (cert_table_offset > G_MAXUINT32 || cert_table->len > G_MAXUINT32) {
			g_set_error_literal(error,
					    FWUPD_ERROR,
					    FWUPD_ERROR_INVALID_DATA,
					    "certificate table offset too large");
			return NULL;
		}
		fu_struct_pe_coff_optional_header64_set_certificate_table(st_opt,
									  cert_table_offset);
		fu_struct_pe_coff_optional_header64_set_size_of_certificate_table(st_opt,
										  cert_table->len);
	}

	/* COFF file header */
	fu_struct_pe_coff_file_header_set_size_of_optional_header(st_hdr, st_opt->buf->len);
	fu_struct_pe_coff_file_header_set_number_of_sections(st_hdr, sections->len);
	fu_struct_pe_coff_file_header_set_pointer_to_symbol_table(st_hdr, offset);
	fu_byte_array_append_array(st->buf, st_hdr->buf);
	fu_byte_array_append_array(st->buf, st_opt->buf);

	/* add sections */
	for (guint i = 0; i < sections->len; i++) {
		FuPefileSection *section = g_ptr_array_index(sections, i);
		g_autoptr(FuStructPeCoffSection) st_sect = fu_struct_pe_coff_section_new();

		fu_struct_pe_coff_section_set_size_of_raw_data(st_sect, section->buf->len);
		fu_struct_pe_coff_section_set_virtual_address(st_sect, 0x0);
		fu_struct_pe_coff_section_set_virtual_size(st_sect, section->bufsz_aligned);
		fu_struct_pe_coff_section_set_pointer_to_raw_data(st_sect, section->offset);

		/* set the name directly, or add to the string table */
		if (section->id == NULL) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "image %u has no ID",
				    i);
			return NULL;
		}
		if (strlen(section->id) <= 8) {
			if (!fu_struct_pe_coff_section_set_name(st_sect, section->id, error))
				return NULL;
		} else {
			g_autofree gchar *name_tmp = g_strdup_printf("/%u", strtab->len);
			g_autoptr(GByteArray) strtab_buf = g_byte_array_new();

			if (!fu_struct_pe_coff_section_set_name(st_sect, name_tmp, error))
				return NULL;

			/* create a byte buffer of exactly the correct chunk size */
			g_byte_array_append(strtab_buf,
					    (const guint8 *)section->id,
					    strlen(section->id));
			if (strtab_buf->len > FU_PEFILE_SECTION_ID_STRTAB_SIZE) {
				g_set_error(error,
					    FWUPD_ERROR,
					    FWUPD_ERROR_INVALID_DATA,
					    "image ID %s is too long",
					    section->id);
				return NULL;
			}
			fu_byte_array_set_size(strtab_buf, FU_PEFILE_SECTION_ID_STRTAB_SIZE, 0x0);
			g_byte_array_append(strtab, strtab_buf->data, strtab_buf->len);
		}
		fu_byte_array_append_array(st->buf, st_sect->buf);
	}

	/* add the section data itself */
	for (guint i = 0; i < sections->len; i++) {
		FuPefileSection *section = g_ptr_array_index(sections, i);
		fu_byte_array_set_size(section->buf, section->bufsz_aligned, 0xFF);
		fu_byte_array_append_array(st->buf, section->buf);
	}

	/* string table */
	g_byte_array_append(st->buf, strtab->data, strtab->len);

	/* attribute certificate table comes last */
	if (cert_table != NULL) {
		fu_byte_array_set_size(st->buf, fu_common_align_up(st->buf->len, 3), 0x0);
		fu_byte_array_append_array(st->buf, cert_table);
	}

	/* success */
	return g_steal_pointer(&st->buf);
}

static gchar *
fu_pefile_firmware_get_checksum(FuFirmware *firmware, GChecksumType csum_kind, GError **error)
{
	FuPefileFirmware *self = FU_PEFILE_FIRMWARE(firmware);
	FuPefileFirmwarePrivate *priv = GET_PRIVATE(self);
	if (csum_kind != G_CHECKSUM_SHA256) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "Authenticode only supports SHA256");
		return NULL;
	}
	if (priv->authenticode_hash == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "Authenticode checksum not set");
		return NULL;
	}
	return g_strdup(priv->authenticode_hash);
}

/**
 * fu_pefile_firmware_get_certificates:
 * @self: a #FuPefileFirmware
 *
 * Gets the X.509 certificates included in the Authenticode signatures, typically the signer
 * certificate and any intermediate certificates.
 *
 * NOTE: nested signatures are not included, and no verification of the signature is performed.
 *
 * Returns: (transfer container) (element-type FuX509Certificate): certificates
 **/
GPtrArray *
fu_pefile_firmware_get_certificates(FuPefileFirmware *self)
{
	FuPefileFirmwarePrivate *priv = GET_PRIVATE(self);
	g_return_val_if_fail(FU_IS_PEFILE_FIRMWARE(self), NULL);
	return g_ptr_array_ref(priv->certificates);
}

/**
 * fu_pefile_firmware_get_certificates_complete:
 * @self: a #FuPefileFirmware
 *
 * Gets if the attribute certificate table was fully parsed, which is used to distinguish an
 * unsigned image from a signed image using an unsupported WIN_CERTIFICATE type.
 *
 * Returns: %TRUE if fu_pefile_firmware_get_certificates() includes all the certificates
 **/
gboolean
fu_pefile_firmware_get_certificates_complete(FuPefileFirmware *self)
{
	FuPefileFirmwarePrivate *priv = GET_PRIVATE(self);
	g_return_val_if_fail(FU_IS_PEFILE_FIRMWARE(self), FALSE);
	return !priv->certificates_incomplete;
}

/**
 * fu_pefile_firmware_set_certificate_type:
 * @self: a #FuPefileFirmware
 * @certificate_type: a #FuPeWinCertificateType, e.g. %FU_PE_WIN_CERTIFICATE_TYPE_EFI_GUID
 *
 * Sets the WIN_CERTIFICATE type used when writing the Authenticode certificates. For
 * %FU_PE_WIN_CERTIFICATE_TYPE_EFI_GUID the PKCS#7 data is wrapped in a WIN_CERTIFICATE_UEFI_GUID.
 *
 * The default is %FU_PE_WIN_CERTIFICATE_TYPE_PKCS_SIGNED_DATA.
 **/
void
fu_pefile_firmware_set_certificate_type(FuPefileFirmware *self,
					FuPeWinCertificateType certificate_type)
{
	FuPefileFirmwarePrivate *priv = GET_PRIVATE(self);
	g_return_if_fail(FU_IS_PEFILE_FIRMWARE(self));
	priv->certificate_type = certificate_type;
}

/**
 * fu_pefile_firmware_add_certificate:
 * @self: a #FuPefileFirmware
 * @crt: a #FuX509Certificate
 *
 * Adds an X.509 certificate to be included in the Authenticode signature when writing.
 *
 * NOTE: the image is not actually signed, the certificates are written as a certs-only PKCS#7
 * bundle.
 **/
void
fu_pefile_firmware_add_certificate(FuPefileFirmware *self, FuX509Certificate *crt)
{
	FuPefileFirmwarePrivate *priv = GET_PRIVATE(self);
	g_return_if_fail(FU_IS_PEFILE_FIRMWARE(self));
	g_return_if_fail(FU_IS_X509_CERTIFICATE(crt));
	g_ptr_array_add(priv->certificates, g_object_ref(crt));
}

static void
fu_pefile_firmware_init(FuPefileFirmware *self)
{
	FuPefileFirmwarePrivate *priv = GET_PRIVATE(self);
	priv->certificates = g_ptr_array_new_with_free_func((GDestroyNotify)g_object_unref);
	priv->certificate_type = FU_PE_WIN_CERTIFICATE_TYPE_PKCS_SIGNED_DATA;
}

static void
fu_pefile_firmware_finalize(GObject *object)
{
	FuPefileFirmware *self = FU_PEFILE_FIRMWARE(object);
	FuPefileFirmwarePrivate *priv = GET_PRIVATE(self);
	g_free(priv->authenticode_hash);
	g_ptr_array_unref(priv->certificates);
	G_OBJECT_CLASS(fu_pefile_firmware_parent_class)->finalize(object);
}

static void
fu_pefile_firmware_class_init(FuPefileFirmwareClass *klass)
{
	FuFirmwareClass *firmware_class = FU_FIRMWARE_CLASS(klass);
	GObjectClass *object_class = G_OBJECT_CLASS(klass);
	object_class->finalize = fu_pefile_firmware_finalize;
	firmware_class->validate = fu_pefile_firmware_validate;
	firmware_class->parse = fu_pefile_firmware_parse;
	firmware_class->write = fu_pefile_firmware_write;
	firmware_class->export = fu_pefile_firmware_export;
	firmware_class->get_checksum = fu_pefile_firmware_get_checksum;
	fu_firmware_add_image_gtype(firmware_class, FU_TYPE_FIRMWARE);
	fu_firmware_add_image_gtype(firmware_class, FU_TYPE_CSV_FIRMWARE);
	fu_firmware_add_image_gtype(firmware_class, FU_TYPE_SBATLEVEL_SECTION);
	fu_firmware_add_image_gtype(firmware_class, FU_TYPE_JSON_FIRMWARE);
	fu_firmware_add_image_gtype(firmware_class, FU_TYPE_COSWID_COLLECTION);
	fu_firmware_set_images_max(firmware_class, 100);
	fu_firmware_set_size_max(firmware_class, 256 * FU_MB);
}

/**
 * fu_pefile_firmware_new:
 *
 * Creates a new #FuPefileFirmware
 **/
FuFirmware *
fu_pefile_firmware_new(void)
{
	return FU_FIRMWARE(g_object_new(FU_TYPE_PEFILE_FIRMWARE, NULL));
}
