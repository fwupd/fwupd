/*
 * Copyright 2026 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include <fwupdplugin.h>

#include "fu-acpi-sbom-entry.h"

struct _FuAcpiSbomEntry {
	FuFirmware parent_instance;
	guint8 hdrver;
	FuUswidPayloadCompression compression;
	FuUswidPayloadFormat format;
	gchar *source;
};

G_DEFINE_TYPE(FuAcpiSbomEntry, fu_acpi_sbom_entry, FU_TYPE_FIRMWARE)

#define FU_ACPI_SBOM_FIRMWARE_MINIMUM_HDRVER 4

FuUswidPayloadFormat
fu_acpi_sbom_entry_get_format(FuAcpiSbomEntry *self)
{
	return self->format;
}

FuUswidPayloadCompression
fu_acpi_sbom_entry_get_compression(FuAcpiSbomEntry *self)
{
	return self->compression;
}

static void
fu_acpi_sbom_entry_export(FuFirmware *firmware,
			  FuFirmwareExportFlags flags,
			  FwupdJsonObject *json_object)
{
	FuAcpiSbomEntry *self = FU_ACPI_SBOM_ENTRY(firmware);
	const gchar *format_str = fu_uswid_payload_format_to_string(self->format);
	if (self->hdrver != 0)
		fwupd_json_object_add_integer(json_object, "hdrver", self->hdrver);
	if (self->compression != FU_USWID_PAYLOAD_COMPRESSION_NONE) {
		const gchar *compression_str =
		    fu_uswid_payload_compression_to_string(self->compression);
		if (compression_str != NULL)
			fwupd_json_object_add_string(json_object, "compression", compression_str);
	}
	if (format_str != NULL)
		fwupd_json_object_add_string(json_object, "format", format_str);
	if (self->source != NULL)
		fwupd_json_object_add_string(json_object, "source", self->source);
}

static gboolean
fu_acpi_sbom_entry_build(FuFirmware *firmware, FwupdJsonObject *json_object, GError **error)
{
	FuAcpiSbomEntry *self = FU_ACPI_SBOM_ENTRY(firmware);
	const gchar *str;
	gint64 tmp = G_MAXINT64;

	/* optional hdrver */
	if (!fwupd_json_object_get_integer_with_default(json_object,
							"hdrver",
							&tmp,
							G_MAXINT64,
							error))
		return FALSE;
	if (tmp != G_MAXINT64 && tmp <= G_MAXUINT8)
		self->hdrver = tmp;

	/* simple properties */
	str = fwupd_json_object_get_string(json_object, "format", error);
	if (str == NULL)
		return FALSE;
	self->format = fu_uswid_payload_format_from_string(str);

	/* optional */
	if (!fwupd_json_object_get_string_optional(json_object, "compression", &str, error))
		return FALSE;
	if (str != NULL) {
		self->compression = fu_uswid_payload_compression_from_string(str);
		if (self->compression == FU_USWID_PAYLOAD_COMPRESSION_NONE) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "invalid compression type %s",
				    str);
			return FALSE;
		}
	} else {
		self->compression = FU_USWID_PAYLOAD_COMPRESSION_NONE;
	}

	/* source */
	if (!fwupd_json_object_get_string_optional(json_object, "source", &str, error))
		return FALSE;
	if (str != NULL) {
		if (!fwupd_guid_is_valid(str)) {
			g_set_error_literal(error,
					    FWUPD_ERROR,
					    FWUPD_ERROR_INVALID_DATA,
					    "invalid source, expected a valid GUID");
			return FALSE;
		}
		g_set_str(&self->source, str);
	}

	/* success */
	return TRUE;
}

static gboolean
fu_acpi_sbom_entry_parse(FuFirmware *firmware,
			 FuInputStream *stream,
			 FuFirmwareParseFlags flags,
			 GError **error)
{
	FuAcpiSbomEntry *self = FU_ACPI_SBOM_ENTRY(firmware);
	guint16 hdrsz;
	guint32 payloadsz;
	gsize payloadsz_max;
	gsize streamsz = 0;
	g_autoptr(FuStructAcpiSbomEntry) st = NULL;
	g_autoptr(GBytes) blob_uncompressed = NULL;

	/* TODO: parse firmware into images */
	st = fu_struct_acpi_sbom_entry_parse_stream(stream, 0x0, error);
	if (st == NULL)
		return FALSE;

	/* hdrver */
	self->hdrver = fu_struct_acpi_sbom_entry_get_hdrver(st);
	if (self->hdrver < FU_ACPI_SBOM_FIRMWARE_MINIMUM_HDRVER) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "header version was unsupported");
		return FALSE;
	}

	/* source GUID, where all-zero means unset */
	if (self->hdrver >= 0x05) {
		const fwupd_guid_t *source = fu_struct_acpi_sbom_entry_get_source(st);
		g_autofree gchar *source_str =
		    fwupd_guid_to_string(source, FWUPD_GUID_FLAG_MIXED_ENDIAN);
		g_clear_pointer(&self->source, g_free);
		if (fwupd_guid_is_valid(source_str))
			self->source = g_steal_pointer(&source_str);
	}

	/* hdrsz+payloadsz */
	hdrsz = fu_struct_acpi_sbom_entry_get_hdrsz(st);
	if (hdrsz < st->buf->len) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "header size 0x%x is smaller than the fixed header",
			    hdrsz);
		return FALSE;
	}
	payloadsz = fu_struct_acpi_sbom_entry_get_payloadsz(st);
	if (payloadsz == 0x0) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "payload size is invalid");
		return FALSE;
	}
	if (payloadsz > fu_firmware_get_size_max(firmware)) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "payload size 0x%x exceeds max 0x%zx",
			    payloadsz,
			    fu_firmware_get_size_max(firmware));
		return FALSE;
	}
	if (!fu_input_stream_size(stream, &streamsz, error))
		return FALSE;
	if ((gsize)hdrsz + (gsize)payloadsz > streamsz) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "header size 0x%x and payload size 0x%x exceed stream size 0x%zx",
			    hdrsz,
			    payloadsz,
			    streamsz);
		return FALSE;
	}
	fu_firmware_set_size(firmware, hdrsz + payloadsz);
	self->compression = fu_struct_acpi_sbom_entry_get_compression(st);
	self->format = fu_struct_acpi_sbom_entry_get_format(st);

	/* limit inflated size to prevent decompression bombs */
	payloadsz_max = MIN((gsize)payloadsz * 64, 32 * FU_MB);

	/* zlib stream */
	if (self->compression == FU_USWID_PAYLOAD_COMPRESSION_ZLIB) {
		g_autoptr(FuInputStream) istream1 = NULL;
		g_autoptr(FuInputStream) istream2 = NULL;
		istream1 = fu_partial_input_stream_new(stream, hdrsz, payloadsz, error);
		if (istream1 == NULL) {
			g_prefix_error_literal(error, "failed to cut uSWID payload: ");
			return FALSE;
		}
		if (!g_seekable_seek(G_SEEKABLE(istream1), 0, G_SEEK_SET, NULL, error))
			return FALSE;
		istream2 = fu_compressor_stream_new_decompress(istream1,
							       FWUPD_COMPRESSOR_FORMAT_ZLIB,
							       error);
		if (istream2 == NULL)
			return FALSE;
		blob_uncompressed =
		    fu_input_stream_read_bytes(istream2, 0, payloadsz_max + 1, NULL, error);
		if (blob_uncompressed == NULL)
			return FALSE;
	} else if (self->compression == FU_USWID_PAYLOAD_COMPRESSION_LZMA) {
		g_autoptr(GBytes) payload_tmp = NULL;
		payload_tmp = fu_input_stream_read_bytes(stream, hdrsz, payloadsz, NULL, error);
		if (payload_tmp == NULL)
			return FALSE;
		blob_uncompressed = fu_lzma_decompress_bytes(payload_tmp, 16 * FU_MB, error);
		if (blob_uncompressed == NULL)
			return FALSE;
	} else if (self->compression == FU_USWID_PAYLOAD_COMPRESSION_NONE) {
		blob_uncompressed =
		    fu_input_stream_read_bytes(stream, hdrsz, payloadsz, NULL, error);
		if (blob_uncompressed == NULL)
			return FALSE;
	} else if (self->compression == FU_USWID_PAYLOAD_COMPRESSION_VENDOR) {
		g_debug("ignoring SBOM entry with vendor compression");
	} else {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "compression format 0x%x [%s] is not supported",
			    self->compression,
			    fu_uswid_payload_compression_to_string(self->compression));
		return FALSE;
	}

	/* optional payload */
	if (blob_uncompressed != NULL) {
		if (g_bytes_get_size(blob_uncompressed) > payloadsz_max) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "uncompressed payload exceeds max 0x%zx",
				    payloadsz_max);
			return FALSE;
		}
		fu_firmware_set_bytes(firmware, blob_uncompressed);
	}

	/* success */
	return TRUE;
}

static GByteArray *
fu_acpi_sbom_entry_write(FuFirmware *firmware, GError **error)
{
	FuAcpiSbomEntry *self = FU_ACPI_SBOM_ENTRY(firmware);
	g_autoptr(FuStructAcpiSbomEntry) st = fu_struct_acpi_sbom_entry_new();
	g_autoptr(GBytes) blob_uncompressed = NULL;
	g_autoptr(GBytes) blob_compressed = NULL;

	/* sanity check */
	if (self->hdrver > FU_STRUCT_USWID_DEFAULT_HDRVER) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "no idea how to write header format 0x%02x",
			    self->hdrver);
		return NULL;
	}

	if (self->source != NULL) {
		fwupd_guid_t source = {0};
		if (!fwupd_guid_from_string(self->source,
					    &source,
					    FWUPD_GUID_FLAG_MIXED_ENDIAN,
					    error))
			return NULL;
		fu_struct_acpi_sbom_entry_set_source(st, &source);
	}

	/* generate early so we know the size */
	blob_uncompressed = fu_firmware_get_bytes(firmware, error);
	if (blob_uncompressed == NULL)
		return NULL;

	/* compression format */
	if (self->compression == FU_USWID_PAYLOAD_COMPRESSION_ZLIB) {
		g_autoptr(FuInputStream) istream1 = NULL;
		g_autoptr(FuInputStream) istream2 = NULL;

		istream1 =
		    FWUPD_INPUT_STREAM(fwupd_memory_input_stream_new_from_bytes(blob_uncompressed));
		istream2 = fu_compressor_stream_new_compress(istream1,
							     FWUPD_COMPRESSOR_FORMAT_ZLIB,
							     error);
		if (istream2 == NULL)
			return NULL;
		blob_compressed = fu_input_stream_read_bytes(istream2, 0, G_MAXSIZE, NULL, error);
		if (blob_compressed == NULL)
			return NULL;
	} else if (self->compression == FU_USWID_PAYLOAD_COMPRESSION_LZMA) {
		blob_compressed = fu_lzma_compress_bytes(blob_uncompressed, error);
		if (blob_compressed == NULL)
			return NULL;
	} else {
		blob_compressed = g_bytes_ref(blob_uncompressed);
	}

	/* pack */
	fu_struct_acpi_sbom_entry_set_hdrver(st, self->hdrver);
	fu_struct_acpi_sbom_entry_set_payloadsz(st, g_bytes_get_size(blob_compressed));
	fu_struct_acpi_sbom_entry_set_compression(st, self->compression);
	fu_struct_acpi_sbom_entry_set_format(st, self->format);
	fu_struct_acpi_sbom_entry_set_hdrsz(st, st->buf->len);

	/* success */
	fu_byte_array_append_bytes(st->buf, blob_compressed);
	return g_steal_pointer(&st->buf);
}

static void
fu_acpi_sbom_entry_init(FuAcpiSbomEntry *self)
{
	self->hdrver = FU_STRUCT_ACPI_SBOM_ENTRY_DEFAULT_HDRVER;
}

static void
fu_acpi_sbom_entry_finalize(GObject *object)
{
	FuAcpiSbomEntry *self = FU_ACPI_SBOM_ENTRY(object);
	g_free(self->source);
	G_OBJECT_CLASS(fu_acpi_sbom_entry_parent_class)->finalize(object);
}

static void
fu_acpi_sbom_entry_class_init(FuAcpiSbomEntryClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS(klass);
	FuFirmwareClass *firmware_class = FU_FIRMWARE_CLASS(klass);
	object_class->finalize = fu_acpi_sbom_entry_finalize;
	firmware_class->parse = fu_acpi_sbom_entry_parse;
	firmware_class->write = fu_acpi_sbom_entry_write;
	firmware_class->build = fu_acpi_sbom_entry_build;
	firmware_class->export = fu_acpi_sbom_entry_export;
	fu_firmware_set_images_max(firmware_class, 2000);
	fu_firmware_set_size_max(firmware_class, 16 * FU_MB);
	fu_firmware_add_image_gtype(firmware_class, FU_TYPE_FIRMWARE);
}

FuFirmware *
fu_acpi_sbom_entry_new(void)
{
	return FU_FIRMWARE(g_object_new(FU_TYPE_ACPI_SBOM_ENTRY, NULL));
}
