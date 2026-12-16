/*
 * Copyright 2026 Advanced Micro Devices Inc.
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later OR MIT
 */

#define G_LOG_DOMAIN "FuPldmFirmware"

#include "config.h"

#include "fu-byte-array.h"
#include "fu-common.h"
#include "fu-crc.h"
#include "fu-input-stream.h"
#include "fu-mem.h"
#include "fu-partial-input-stream.h"
#include "fu-pldm-firmware.h"
#include "fu-pldm-image.h"
#include "fu-pldm-struct.h"
#include "fu-string.h"

/**
 * FuPldmFirmware:
 *
 * A PLDM firmware update package, as defined by DMTF DSP0267.
 *
 * The package starts with a header (identified by a well-known UUID) that
 * describes the package version, a set of firmware device ID records (each
 * with a list of matching descriptors), and a component image information
 * area.  Each component image is exposed as a child #FuPldmImage located
 * at its `ComponentLocationOffset` within the package.
 *
 * See also: [class@FuPldmImage]
 */

/*
 * DSP0267 PackageHeaderFormatRevision values.  Each revision is a strict
 * superset of the previous one and adds extra fields/sections to the package:
 *  - 0x02 (1.1.x): Downstream Device Identification Area
 *  - 0x03 (1.2.x): per-component ComponentOpaqueData
 *  - 0x04 (1.3.x): ReferenceManifestLength/Data and trailing PackagePayloadChecksum
 */
#define FU_PLDM_FORMAT_REVISION_V1_0	      0x01
#define FU_PLDM_FORMAT_REVISION_DOWNSTREAM    0x02
#define FU_PLDM_FORMAT_REVISION_OPAQUE_DATA   0x03
#define FU_PLDM_FORMAT_REVISION_PAYLOAD_CKSUM 0x04

typedef struct {
	FuPldmDeviceUpdateOptionFlags update_option_flags;
	gchar *image_set_version;
	GPtrArray *descriptors; /* of FuPldmDescriptor */
} FuPldmDeviceRecord;

typedef struct {
	FuPldmDescriptorType type;
	GBytes *data;
} FuPldmDescriptor;

typedef struct {
	guint8 format_revision;
	guint16 component_bitmap_bit_length;
	GPtrArray *device_records; /* of FuPldmDeviceRecord */
} FuPldmFirmwarePrivate;

G_DEFINE_TYPE_WITH_PRIVATE(FuPldmFirmware, fu_pldm_firmware, FU_TYPE_FIRMWARE)
#define GET_PRIVATE(o) (fu_pldm_firmware_get_instance_private(o))

static void
fu_pldm_firmware_descriptor_free(FuPldmDescriptor *desc)
{
	if (desc->data != NULL)
		g_bytes_unref(desc->data);
	g_free(desc);
}

static void
fu_pldm_firmware_device_record_free(FuPldmDeviceRecord *rec)
{
	g_free(rec->image_set_version);
	if (rec->descriptors != NULL)
		g_ptr_array_unref(rec->descriptors);
	g_free(rec);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(FuPldmDescriptor, fu_pldm_firmware_descriptor_free)
G_DEFINE_AUTOPTR_CLEANUP_FUNC(FuPldmDeviceRecord, fu_pldm_firmware_device_record_free)

/**
 * fu_pldm_firmware_get_format_revision:
 * @self: a #FuPldmFirmware
 *
 * Gets the DSP0267 package header format revision.
 *
 * Returns: integer value
 *
 * Since: 2027.1
 **/
guint8
fu_pldm_firmware_get_format_revision(FuPldmFirmware *self)
{
	FuPldmFirmwarePrivate *priv = GET_PRIVATE(self);
	g_return_val_if_fail(FU_IS_PLDM_FIRMWARE(self), 0);
	return priv->format_revision;
}

/**
 * fu_pldm_firmware_set_format_revision:
 * @self: a #FuPldmFirmware
 * @format_revision: integer value
 *
 * Sets the DSP0267 package header format revision.
 *
 * Since: 2027.1
 **/
void
fu_pldm_firmware_set_format_revision(FuPldmFirmware *self, guint8 format_revision)
{
	FuPldmFirmwarePrivate *priv = GET_PRIVATE(self);
	g_return_if_fail(FU_IS_PLDM_FIRMWARE(self));
	priv->format_revision = format_revision;
}

static void
fu_pldm_firmware_export_descriptor(FuPldmDescriptor *desc, FwupdJsonObject *json_desc)
{
	const gchar *type_name = fu_pldm_descriptor_type_to_string(desc->type);
	const guint8 *buf = g_bytes_get_data(desc->data, NULL);
	gsize bufsz = g_bytes_get_size(desc->data);

	fwupd_json_object_add_integer(json_desc, "type", desc->type);
	if (type_name != NULL)
		fwupd_json_object_add_string(json_desc, "type_name", type_name);

	/* decode known descriptor data by type (little-endian for numeric IDs per DSP0267 5.2) */
	switch (desc->type) {
	case FU_PLDM_DESCRIPTOR_TYPE_PCI_VENDOR_ID:
	case FU_PLDM_DESCRIPTOR_TYPE_PCI_DEVICE_ID:
	case FU_PLDM_DESCRIPTOR_TYPE_PCI_SUBSYSTEM_VENDOR_ID:
	case FU_PLDM_DESCRIPTOR_TYPE_PCI_SUBSYSTEM_ID:
		if (bufsz == sizeof(guint16)) {
			guint16 val = 0;
			if (fu_memread_uint16_safe(buf, bufsz, 0x0, &val, G_LITTLE_ENDIAN, NULL))
				fwupd_json_object_add_integer(json_desc, "value", val);
		}
		break;
	case FU_PLDM_DESCRIPTOR_TYPE_PCI_REVISION_ID:
		if (bufsz == sizeof(guint8))
			fwupd_json_object_add_integer(json_desc, "value", buf[0]);
		break;
	case FU_PLDM_DESCRIPTOR_TYPE_IANA_ENTERPRISE_ID:
		if (bufsz == sizeof(guint32)) {
			guint32 val = 0;
			if (fu_memread_uint32_safe(buf, bufsz, 0x0, &val, G_LITTLE_ENDIAN, NULL))
				fwupd_json_object_add_integer(json_desc, "value", val);
		}
		break;
	case FU_PLDM_DESCRIPTOR_TYPE_PNP_VENDOR_ID:
		if (bufsz == 3) {
			g_autofree gchar *val = fu_strsafe((const gchar *)buf, bufsz);
			if (val != NULL)
				fwupd_json_object_add_string(json_desc, "value", val);
		}
		break;
	case FU_PLDM_DESCRIPTOR_TYPE_ACPI_VENDOR_ID:
	case FU_PLDM_DESCRIPTOR_TYPE_PNP_PRODUCT_ID:
	case FU_PLDM_DESCRIPTOR_TYPE_ACPI_PRODUCT_ID:
		if (bufsz == 4) {
			g_autofree gchar *val = fu_strsafe((const gchar *)buf, bufsz);
			if (val != NULL)
				fwupd_json_object_add_string(json_desc, "value", val);
		}
		break;
	default:
		break;
	}
}

static void
fu_pldm_firmware_export(FuFirmware *firmware,
			FuFirmwareExportFlags flags,
			FwupdJsonObject *json_object)
{
	FuPldmFirmware *self = FU_PLDM_FIRMWARE(firmware);
	FuPldmFirmwarePrivate *priv = GET_PRIVATE(self);

	fwupd_json_object_add_integer(json_object, "format_revision", priv->format_revision);
	fwupd_json_object_add_integer(json_object,
				      "component_bitmap_bit_length",
				      priv->component_bitmap_bit_length);

	/* export device records */
	if (priv->device_records != NULL && priv->device_records->len > 0) {
		g_autoptr(FwupdJsonArray) json_recs = fwupd_json_array_new();
		for (guint i = 0; i < priv->device_records->len; i++) {
			FuPldmDeviceRecord *rec = g_ptr_array_index(priv->device_records, i);
			g_autoptr(FwupdJsonArray) json_descs = fwupd_json_array_new();
			g_autoptr(FwupdJsonObject) json_rec = fwupd_json_object_new();

			if (rec->image_set_version != NULL) {
				fwupd_json_object_add_string(json_rec,
							     "image_set_version",
							     rec->image_set_version);
			}
			fwupd_json_object_add_integer(json_rec,
						      "update_option_flags",
						      rec->update_option_flags);

			/* export descriptors */
			for (guint j = 0; j < rec->descriptors->len; j++) {
				FuPldmDescriptor *desc = g_ptr_array_index(rec->descriptors, j);
				g_autoptr(FwupdJsonObject) json_desc = fwupd_json_object_new();
				fu_pldm_firmware_export_descriptor(desc, json_desc);
				fwupd_json_array_add_object(json_descs, json_desc);
			}
			if (fwupd_json_array_get_size(json_descs) > 0)
				fwupd_json_object_add_array(json_rec, "descriptor", json_descs);
			fwupd_json_array_add_object(json_recs, json_rec);
		}
		fwupd_json_object_add_array(json_object, "device_record", json_recs);
	}
}

static gboolean
fu_pldm_firmware_is_header_identifier_guid(const gchar *guid)
{
	/*
	 * DSP0267 assigns a distinct PackageHeaderIdentifier UUID to each revision of
	 * the package format (stored big-endian on the wire).  Accept every revision we
	 * know about so newer packages are not rejected by the magic check.
	 */
	const gchar *header_identifiers[] = {
	    "f018878c-cb7d-4943-9800-a02f059aca02", /* 1.0.x */
	    "1244d264-8d7d-4718-a030-fc8a56587d5a", /* 1.1.x */
	    "3119ce2f-e80a-4a99-af6d-46f8b121f6bf", /* 1.2.x */
	    "7b291c99-6db6-4208-801b-02026e463c78", /* 1.3.0 */
	};
	for (guint i = 0; i < G_N_ELEMENTS(header_identifiers); i++) {
		if (g_strcmp0(guid, header_identifiers[i]) == 0)
			return TRUE;
	}
	return FALSE;
}

static const gchar *
fu_pldm_firmware_header_identifier_for_revision(guint8 format_revision)
{
	if (format_revision == FU_PLDM_FORMAT_REVISION_DOWNSTREAM)
		return "1244d264-8d7d-4718-a030-fc8a56587d5a";
	if (format_revision == FU_PLDM_FORMAT_REVISION_OPAQUE_DATA)
		return "3119ce2f-e80a-4a99-af6d-46f8b121f6bf";
	if (format_revision >= FU_PLDM_FORMAT_REVISION_PAYLOAD_CKSUM)
		return "7b291c99-6db6-4208-801b-02026e463c78";
	return "f018878c-cb7d-4943-9800-a02f059aca02";
}

static gboolean
fu_pldm_firmware_check_format_revision(guint8 format_revision, GError **error)
{
	if (format_revision < FU_PLDM_FORMAT_REVISION_V1_0 ||
	    format_revision > FU_PLDM_FORMAT_REVISION_PAYLOAD_CKSUM) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "unsupported format revision 0x%x",
			    format_revision);
		return FALSE;
	}
	return TRUE;
}

static gboolean
fu_pldm_firmware_validate(FuFirmware *firmware, FuInputStream *stream, gsize offset, GError **error)
{
	fwupd_guid_t identifier = {0};
	g_autofree gchar *identifier_str = NULL;

	if (!fu_input_stream_read_safe(stream,
				       (guint8 *)&identifier,
				       sizeof(identifier),
				       0x0, /* dst_offset */
				       offset + FU_STRUCT_PLDM_HEADER_OFFSET_IDENTIFIER,
				       sizeof(identifier),
				       error))
		return FALSE;
	identifier_str = fwupd_guid_to_string(&identifier, FWUPD_GUID_FLAG_NONE);
	if (!fu_pldm_firmware_is_header_identifier_guid(identifier_str)) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_FILE,
				    "not a supported DSP0267 PLDM firmware package");
		return FALSE;
	}
	return TRUE;
}

/* read a PLDM version string; strings that cannot be decoded are returned as empty */
static gchar *
fu_pldm_firmware_read_version(FuPldmFirmware *self,
			      FuInputStream *stream,
			      FuPldmStringType kind,
			      gsize offset,
			      guint8 length,
			      GError **error)
{
	g_autoptr(GBytes) bytes = NULL;
	const guint8 *data;
	gsize data_len;

	if (length == 0)
		return g_strdup("");
	bytes = fu_input_stream_read_bytes(stream, offset, length, NULL, error);
	if (bytes == NULL)
		return NULL;
	data = g_bytes_get_data(bytes, &data_len);

	/* UTF-16 is converted, using the BOM if the byte order is not specified */
	if (kind == FU_PLDM_STRING_TYPE_UTF16 || kind == FU_PLDM_STRING_TYPE_UTF16_LE ||
	    kind == FU_PLDM_STRING_TYPE_UTF16_BE) {
		FuEndianType endian = G_BIG_ENDIAN;
		g_autofree gchar *str = NULL;
		g_autoptr(GBytes) bytes_utf16 = NULL;
		g_autoptr(GError) error_local = NULL;

		if (kind == FU_PLDM_STRING_TYPE_UTF16_LE)
			endian = G_LITTLE_ENDIAN;
		if (kind == FU_PLDM_STRING_TYPE_UTF16 && data_len >= 2) {
			if (data[0] == 0xFF && data[1] == 0xFE) {
				endian = G_LITTLE_ENDIAN;
				bytes_utf16 = g_bytes_new_from_bytes(bytes, 2, data_len - 2);
			} else if (data[0] == 0xFE && data[1] == 0xFF) {
				bytes_utf16 = g_bytes_new_from_bytes(bytes, 2, data_len - 2);
			}
		}
		if (bytes_utf16 == NULL)
			bytes_utf16 = g_bytes_ref(bytes);
		if (g_bytes_get_size(bytes_utf16) % 2 != 0) {
			g_debug("ignoring UTF-16 version string with odd length %u",
				(guint)g_bytes_get_size(bytes_utf16));
			return g_strdup("");
		}
		str = fu_utf16_to_utf8_bytes(bytes_utf16, endian, &error_local);
		if (str == NULL) {
			g_debug("ignoring invalid UTF-16 version string: %s", error_local->message);
			return g_strdup("");
		}
		return g_steal_pointer(&str);
	}

	/* not fatal: we just cannot represent the string as UTF-8 */
	if (kind != FU_PLDM_STRING_TYPE_ASCII && kind != FU_PLDM_STRING_TYPE_UTF8)
		return g_strdup("");

	/* check if valid UTF-8, return empty string if not */
	if (!g_utf8_validate((const gchar *)data, data_len, NULL))
		return g_strdup("");

	return g_strndup((const gchar *)data, data_len);
}

/* the CRC-32 at @csum_offset covers every byte that precedes it */
static gboolean
fu_pldm_firmware_verify_header_checksum(FuPldmFirmware *self,
					FuInputStream *stream,
					gsize csum_offset,
					GError **error)
{
	guint32 crc_actual;
	guint32 crc_expected = 0;
	g_autoptr(GBytes) blob = NULL;

	if (csum_offset < sizeof(guint32)) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "package header size too small for checksum");
		return FALSE;
	}
	blob = fu_input_stream_read_bytes(stream, 0x0, csum_offset, NULL, error);
	if (blob == NULL)
		return FALSE;
	crc_actual = fu_crc32_bytes(FU_CRC_KIND_B32_STANDARD, blob);
	if (!fu_input_stream_read_u32(stream, csum_offset, &crc_expected, G_LITTLE_ENDIAN, error))
		return FALSE;
	if (crc_actual != crc_expected) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "package header checksum invalid, got 0x%08x, expected 0x%08x",
			    crc_actual,
			    crc_expected);
		return FALSE;
	}
	return TRUE;
}

/*
 * DSP0267 1.3.0 adds a PackagePayloadChecksum in the last four bytes of the
 * header; it is the CRC-32 of the package payload that follows the header.
 */
static gboolean
fu_pldm_firmware_verify_payload_checksum(FuPldmFirmware *self,
					 FuInputStream *stream,
					 gsize header_size,
					 GError **error)
{
	guint32 crc_actual;
	guint32 crc_expected = 0;
	gsize streamsz = 0;
	g_autoptr(GBytes) blob = NULL;

	if (!fu_input_stream_size(stream, &streamsz, error))
		return FALSE;
	if (streamsz < header_size) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "stream size 0x%x smaller than header size 0x%x",
			    (guint)streamsz,
			    (guint)header_size);
		return FALSE;
	}
	if (streamsz > header_size) {
		blob = fu_input_stream_read_bytes(stream,
						  header_size,
						  streamsz - header_size,
						  NULL,
						  error);
		if (blob == NULL)
			return FALSE;
		crc_actual = fu_crc32_bytes(FU_CRC_KIND_B32_STANDARD, blob);
	} else {
		crc_actual = 0x0;
	}
	if (!fu_input_stream_read_u32(stream,
				      header_size - sizeof(guint32),
				      &crc_expected,
				      G_LITTLE_ENDIAN,
				      error))
		return FALSE;
	if (crc_actual != crc_expected) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "package payload checksum invalid, got 0x%08x, expected 0x%08x",
			    crc_actual,
			    crc_expected);
		return FALSE;
	}
	return TRUE;
}

static gboolean
fu_pldm_firmware_parse_device_record(FuPldmFirmware *self,
				     FuInputStream *stream,
				     gsize *offset,
				     guint record_idx,
				     GError **error)
{
	FuPldmFirmwarePrivate *priv = GET_PRIVATE(self);
	gsize bitmap_sz = priv->component_bitmap_bit_length / 8;
	gsize desc_offset;
	gsize record_offset = *offset;
	gsize record_end = *offset;
	guint16 record_length;
	guint16 package_data_len;
	guint32 reference_manifest_len = 0;
	guint8 descriptor_count;
	FuPldmStringType ver_kind;
	guint8 ver_len;
	g_autofree gchar *version = NULL;
	g_autoptr(FuStructPldmDeviceIdRecord) st_rec = NULL;
	g_autoptr(FuPldmDeviceRecord) rec = g_new0(FuPldmDeviceRecord, 1);

	st_rec = fu_struct_pldm_device_id_record_parse_stream(stream, record_offset, error);
	if (st_rec == NULL)
		return FALSE;
	record_length = fu_struct_pldm_device_id_record_get_record_length(st_rec);
	if (record_length < st_rec->buf->len) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "device ID record %u length 0x%x too small",
			    record_idx,
			    record_length);
		return FALSE;
	}
	if (!fu_size_checked_inc(&record_end, record_length, error)) {
		g_prefix_error(error, "record %u offset overflow: ", record_idx);
		return FALSE;
	}

	/* store record metadata */
	rec->update_option_flags =
	    fu_struct_pldm_device_id_record_get_device_update_option_flags(st_rec);
	rec->descriptors =
	    g_ptr_array_new_with_free_func((GDestroyNotify)fu_pldm_firmware_descriptor_free);

	/* advance past fixed device ID record header */
	package_data_len = fu_struct_pldm_device_id_record_get_package_data_length(st_rec);
	desc_offset = record_offset;
	if (!fu_size_checked_inc(&desc_offset, st_rec->buf->len, error))
		return FALSE;

	/* DSP0267 1.3.0 adds ReferenceManifestLength (uint32) right after PackageDataLength */
	if (priv->format_revision >= FU_PLDM_FORMAT_REVISION_PAYLOAD_CKSUM) {
		if (!fu_input_stream_read_u32(stream,
					      desc_offset,
					      &reference_manifest_len,
					      G_LITTLE_ENDIAN,
					      error))
			return FALSE;
		if (!fu_size_checked_inc(&desc_offset, sizeof(guint32), error))
			return FALSE;
	}

	/* skip bitmap and read version string */
	if (!fu_size_checked_inc(&desc_offset, bitmap_sz, error))
		return FALSE;
	ver_kind = fu_struct_pldm_device_id_record_get_version_string_type(st_rec);
	ver_len = fu_struct_pldm_device_id_record_get_version_string_length(st_rec);
	if (desc_offset > record_end || ver_len > record_end - desc_offset) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "record %u version string exceeds record length 0x%x",
			    record_idx,
			    record_length);
		return FALSE;
	}
	version =
	    fu_pldm_firmware_read_version(self, stream, ver_kind, desc_offset, ver_len, error);
	if (version == NULL)
		return FALSE;
	if (version[0] != '\0')
		rec->image_set_version = g_steal_pointer(&version);
	if (!fu_size_checked_inc(&desc_offset, ver_len, error))
		return FALSE;

	/* parse and store descriptors */
	descriptor_count = fu_struct_pldm_device_id_record_get_descriptor_count(st_rec);
	for (guint j = 0; j < descriptor_count; j++) {
		FuPldmDescriptorType desc_type;
		guint16 desc_len;
		g_autoptr(FuPldmDescriptor) desc = g_new0(FuPldmDescriptor, 1);
		g_autoptr(FuStructPldmDescriptor) st_desc = NULL;
		g_autoptr(GBytes) desc_data = NULL;

		if (desc_offset > record_end ||
		    FU_STRUCT_PLDM_DESCRIPTOR_SIZE > record_end - desc_offset) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "record %u descriptor %u header exceeds record length 0x%x",
				    record_idx,
				    j,
				    record_length);
			return FALSE;
		}
		st_desc = fu_struct_pldm_descriptor_parse_stream(stream, desc_offset, error);
		if (st_desc == NULL) {
			g_prefix_error(error, "record %u descriptor %u: ", record_idx, j);
			return FALSE;
		}
		desc_type = fu_struct_pldm_descriptor_get_descriptor_type(st_desc);
		desc_len = fu_struct_pldm_descriptor_get_descriptor_length(st_desc);
		if (!fu_size_checked_inc(&desc_offset, st_desc->buf->len, error))
			return FALSE;

		/* descriptor data must lie inside this record */
		if (desc_offset > record_end || desc_len > record_end - desc_offset) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "record %u descriptor %u exceeds record length 0x%x",
				    record_idx,
				    j,
				    record_length);
			return FALSE;
		}

		/* read descriptor data */
		if (desc_len > 0) {
			desc_data =
			    fu_input_stream_read_bytes(stream, desc_offset, desc_len, NULL, error);
			if (desc_data == NULL)
				return FALSE;
		} else {
			desc_data = g_bytes_new(NULL, 0);
		}

		desc->type = desc_type;
		desc->data = g_steal_pointer(&desc_data);
		g_ptr_array_add(rec->descriptors, g_steal_pointer(&desc));

		if (!fu_size_checked_inc(&desc_offset, desc_len, error))
			return FALSE;
	}

	/* skip FirmwareDevicePackageData and optional ReferenceManifestData */
	if (desc_offset > record_end || package_data_len > record_end - desc_offset) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "record %u package data exceeds record length 0x%x",
			    record_idx,
			    record_length);
		return FALSE;
	}
	if (!fu_size_checked_inc(&desc_offset, package_data_len, error))
		return FALSE;
	if (desc_offset > record_end || reference_manifest_len > record_end - desc_offset) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "record %u reference manifest exceeds record length 0x%x",
			    record_idx,
			    record_length);
		return FALSE;
	}

	/* store the record and advance using the authoritative record length */
	g_ptr_array_add(priv->device_records, g_steal_pointer(&rec));
	*offset = record_end;
	return TRUE;
}

static gboolean
fu_pldm_firmware_parse_device_records(FuPldmFirmware *self,
				      FuInputStream *stream,
				      gsize *offset,
				      GError **error)
{
	guint8 record_count = 0;

	if (!fu_input_stream_read_u8(stream, *offset, &record_count, error))
		return FALSE;
	if (!fu_size_checked_inc(offset, sizeof(guint8), error))
		return FALSE;

	for (guint i = 0; i < record_count; i++) {
		if (!fu_pldm_firmware_parse_device_record(self, stream, offset, i, error))
			return FALSE;
	}

	/* success */
	return TRUE;
}

/*
 * The downstream device identification area (DSP0267 1.1.x and later) sits
 * between the firmware device records and the component image information area.
 * Each record is self-describing via its length, so skip the whole area to
 * reach the components.
 */
static gboolean
fu_pldm_firmware_parse_downstream_records(FuPldmFirmware *self,
					  FuInputStream *stream,
					  gsize *offset,
					  GError **error)
{
	guint8 record_count = 0;

	if (!fu_input_stream_read_u8(stream, *offset, &record_count, error))
		return FALSE;
	if (!fu_size_checked_inc(offset, sizeof(guint8), error))
		return FALSE;

	for (guint i = 0; i < record_count; i++) {
		guint16 record_length = 0;

		if (!fu_input_stream_read_u16(stream,
					      *offset,
					      &record_length,
					      G_LITTLE_ENDIAN,
					      error))
			return FALSE;
		if (record_length < sizeof(guint16)) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "downstream device record %u length 0x%x too small",
				    i,
				    record_length);
			return FALSE;
		}
		if (!fu_size_checked_inc(offset, record_length, error)) {
			g_prefix_error(error, "downstream record %u offset overflow: ", i);
			return FALSE;
		}
	}

	/* success */
	return TRUE;
}

static gboolean
fu_pldm_firmware_parse_components(FuPldmFirmware *self,
				  FuInputStream *stream,
				  gsize *offset,
				  gsize header_size,
				  GError **error)
{
	FuPldmFirmwarePrivate *priv = GET_PRIVATE(self);
	guint16 component_count = 0;

	if (!fu_input_stream_read_u16(stream, *offset, &component_count, G_LITTLE_ENDIAN, error))
		return FALSE;
	if (!fu_size_checked_inc(offset, sizeof(guint16), error))
		return FALSE;
	if (component_count > priv->component_bitmap_bit_length) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "%u components do not fit in a component bitmap of %u bits",
			    component_count,
			    priv->component_bitmap_bit_length);
		return FALSE;
	}

	for (guint i = 0; i < component_count; i++) {
		guint32 loc;
		guint32 sz;
		FuPldmStringType ver_kind;
		guint8 ver_len;
		g_autofree gchar *version = NULL;
		g_autoptr(FuStructPldmComponent) st_comp = NULL;
		g_autoptr(FuFirmware) img = fu_pldm_image_new();
		g_autoptr(FuInputStream) partial = NULL;

		st_comp = fu_struct_pldm_component_parse_stream(stream, *offset, error);
		if (st_comp == NULL)
			return FALSE;
		if (!fu_size_checked_inc(offset, st_comp->buf->len, error))
			return FALSE;

		/* the component version string trails the fixed structure */
		ver_kind = fu_struct_pldm_component_get_version_string_type(st_comp);
		ver_len = fu_struct_pldm_component_get_version_string_length(st_comp);
		version =
		    fu_pldm_firmware_read_version(self, stream, ver_kind, *offset, ver_len, error);
		if (version == NULL)
			return FALSE;
		if (!fu_size_checked_inc(offset, ver_len, error))
			return FALSE;

		/* optional per-component opaque data trails the version (1.2.x+) */
		if (priv->format_revision >= FU_PLDM_FORMAT_REVISION_OPAQUE_DATA) {
			guint32 opaque_len = 0;
			if (!fu_input_stream_read_u32(stream,
						      *offset,
						      &opaque_len,
						      G_LITTLE_ENDIAN,
						      error))
				return FALSE;
			if (!fu_size_checked_inc(offset, sizeof(guint32), error))
				return FALSE;
			if (!fu_size_checked_inc(offset, opaque_len, error))
				return FALSE;
		}

		/* store component metadata on FuPldmImage */
		fu_firmware_set_idx(img, fu_struct_pldm_component_get_identifier(st_comp));
		if (version[0] != '\0')
			fu_firmware_set_version(img, version);
		fu_pldm_image_set_classification(
		    FU_PLDM_IMAGE(img),
		    fu_struct_pldm_component_get_classification(st_comp));
		fu_pldm_image_set_comparison_stamp(
		    FU_PLDM_IMAGE(img),
		    fu_struct_pldm_component_get_comparison_stamp(st_comp));
		fu_pldm_image_set_options(FU_PLDM_IMAGE(img),
					  fu_struct_pldm_component_get_options(st_comp));
		fu_pldm_image_set_requested_activation_method(
		    FU_PLDM_IMAGE(img),
		    fu_struct_pldm_component_get_requested_activation_method(st_comp));

		/* the payload lives at ComponentLocationOffset within the package */
		loc = fu_struct_pldm_component_get_location_offset(st_comp);
		sz = fu_struct_pldm_component_get_size(st_comp);
		if (loc < header_size) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "component 0x%x location 0x%x is inside the package header",
				    i,
				    loc);
			return FALSE;
		}
		fu_firmware_set_addr(img, loc);
		fu_firmware_set_size(img, sz);
		partial = fu_partial_input_stream_new(stream, loc, sz, error);
		if (partial == NULL)
			return FALSE;
		if (!fu_firmware_set_stream(img, partial, error))
			return FALSE;
		if (!fu_firmware_add_image(FU_FIRMWARE(self), img, error))
			return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_pldm_firmware_parse(FuFirmware *firmware,
		       FuInputStream *stream,
		       FuFirmwareParseFlags flags,
		       GError **error)
{
	FuPldmFirmware *self = FU_PLDM_FIRMWARE(firmware);
	FuPldmFirmwarePrivate *priv = GET_PRIVATE(self);
	gsize offset;
	gsize streamsz = 0;
	gsize trailer_size = sizeof(guint32);
	guint16 header_size;
	fwupd_guid_t identifier_expected = {0};
	FuPldmStringType ver_kind;
	guint8 ver_len;
	g_autofree gchar *version = NULL;
	g_autoptr(FuStructPldmHeader) st_hdr = NULL;

	/* package header information */
	st_hdr = fu_struct_pldm_header_parse_stream(stream, 0x0, error);
	if (st_hdr == NULL)
		return FALSE;
	priv->format_revision = fu_struct_pldm_header_get_format_revision(st_hdr);
	if (!fu_pldm_firmware_check_format_revision(priv->format_revision, error))
		return FALSE;

	/* the identifier and the revision have to describe the same layout */
	if (!fwupd_guid_from_string(
		fu_pldm_firmware_header_identifier_for_revision(priv->format_revision),
		&identifier_expected,
		FWUPD_GUID_FLAG_NONE,
		error))
		return FALSE;
	if (memcmp(fu_struct_pldm_header_get_identifier(st_hdr),
		   &identifier_expected,
		   sizeof(identifier_expected)) != 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "package header identifier does not match format revision 0x%x",
			    priv->format_revision);
		return FALSE;
	}
	priv->component_bitmap_bit_length =
	    fu_struct_pldm_header_get_component_bitmap_bit_length(st_hdr);
	header_size = fu_struct_pldm_header_get_header_size(st_hdr);
	offset = st_hdr->buf->len;

	/* package version string trails the fixed header */
	ver_kind = fu_struct_pldm_header_get_version_string_type(st_hdr);
	ver_len = fu_struct_pldm_header_get_version_string_length(st_hdr);
	version = fu_pldm_firmware_read_version(self, stream, ver_kind, offset, ver_len, error);
	if (version == NULL)
		return FALSE;
	if (version[0] != '\0')
		fu_firmware_set_version(firmware, version);
	if (!fu_size_checked_inc(&offset, ver_len, error))
		return FALSE;

	/* the component bitmap length must be a multiple of 8 bits */
	if (priv->component_bitmap_bit_length % 8 != 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "component bitmap bit length 0x%x is not a multiple of 8",
			    priv->component_bitmap_bit_length);
		return FALSE;
	}

	/*
	 * Verify the header CRC-32.  From 1.3.x the last four header bytes hold a
	 * PackagePayloadChecksum, so the header checksum precedes it.
	 */
	if (priv->format_revision >= FU_PLDM_FORMAT_REVISION_PAYLOAD_CKSUM)
		trailer_size += sizeof(guint32);
	if (header_size < trailer_size) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "package header size 0x%x too small for checksums",
			    header_size);
		return FALSE;
	}

	/* the checksums have to exist, even if they are not being verified */
	if (!fu_input_stream_size(stream, &streamsz, error))
		return FALSE;
	if (header_size > streamsz) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "package header size 0x%x larger than package size 0x%x",
			    header_size,
			    (guint)streamsz);
		return FALSE;
	}
	if ((flags & FU_FIRMWARE_PARSE_FLAG_IGNORE_CHECKSUM) == 0) {
		if (priv->format_revision >= FU_PLDM_FORMAT_REVISION_PAYLOAD_CKSUM) {
			if (!fu_pldm_firmware_verify_payload_checksum(self,
								      stream,
								      header_size,
								      error))
				return FALSE;
		}
		if (!fu_pldm_firmware_verify_header_checksum(self,
							     stream,
							     header_size - trailer_size,
							     error))
			return FALSE;
	}

	/* firmware device identification area */
	if (!fu_pldm_firmware_parse_device_records(self, stream, &offset, error))
		return FALSE;

	/* downstream device identification area (1.1.x and later) */
	if (priv->format_revision >= FU_PLDM_FORMAT_REVISION_DOWNSTREAM) {
		if (!fu_pldm_firmware_parse_downstream_records(self, stream, &offset, error))
			return FALSE;
	}

	/* component image information area */
	if (!fu_pldm_firmware_parse_components(self, stream, &offset, header_size, error))
		return FALSE;

	/* the checksums are the only thing that follows the component area */
	if (offset + trailer_size != header_size) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "package header size 0x%x does not match parsed size 0x%x",
			    header_size,
			    (guint)(offset + trailer_size));
		return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_pldm_firmware_build(FuFirmware *firmware, FwupdJsonObject *json_object, GError **error)
{
	FuPldmFirmware *self = FU_PLDM_FIRMWARE(firmware);
	FuPldmFirmwarePrivate *priv = GET_PRIVATE(self);
	gint64 tmp = 0;

	if (!fwupd_json_object_get_integer_with_default(json_object,
							"format_revision",
							&tmp,
							FU_PLDM_FORMAT_REVISION_V1_0,
							error))
		return FALSE;
	if (tmp < FU_PLDM_FORMAT_REVISION_V1_0 || tmp > FU_PLDM_FORMAT_REVISION_PAYLOAD_CKSUM) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "unsupported format_revision: %" G_GINT64_FORMAT,
			    tmp);
		return FALSE;
	}
	priv->format_revision = tmp;

	/* success */
	return TRUE;
}

/* versions are written as-is, so they have to fit in the 8-bit length field */
static gboolean
fu_pldm_firmware_check_version(const gchar *version,
			       gsize *length,
			       FuPldmStringType *kind,
			       GError **error)
{
	*length = 0;
	*kind = FU_PLDM_STRING_TYPE_ASCII;
	if (version == NULL)
		return TRUE;
	*length = strlen(version);
	if (*length > G_MAXUINT8) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "version string too long: %u bytes",
			    (guint)*length);
		return FALSE;
	}
	if (!g_str_is_ascii(version)) {
		if (!g_utf8_validate(version, *length, NULL)) {
			g_set_error_literal(error,
					    FWUPD_ERROR,
					    FWUPD_ERROR_INVALID_DATA,
					    "version string is not valid UTF-8");
			return FALSE;
		}
		*kind = FU_PLDM_STRING_TYPE_UTF8;
	}
	return TRUE;
}

static GByteArray *
fu_pldm_firmware_write(FuFirmware *firmware, GError **error)
{
	FuPldmFirmware *self = FU_PLDM_FIRMWARE(firmware);
	FuPldmFirmwarePrivate *priv = GET_PRIVATE(self);
	const gchar *pkg_ver = fu_firmware_get_version(firmware);
	gsize pkg_ver_len = 0;
	FuPldmStringType pkg_ver_kind = FU_PLDM_STRING_TYPE_ASCII;
	const guint8 vendor_id[] = {0x02, 0x10};
	fwupd_guid_t identifier = {0};
	guint32 crc;
	gsize header_size;
	gsize trailer_size = sizeof(guint32);
	gsize payload_offset;
	g_autoptr(FuStructPldmHeader) st_hdr = fu_struct_pldm_header_new();
	g_autoptr(FuStructPldmDeviceIdRecord) st_rec = fu_struct_pldm_device_id_record_new();
	g_autoptr(FuStructPldmDescriptor) st_desc = fu_struct_pldm_descriptor_new();
	g_autoptr(GByteArray) bitmap = g_byte_array_new();
	g_autoptr(GByteArray) buf = g_byte_array_new();
	g_autoptr(GByteArray) payloads = g_byte_array_new();
	g_autoptr(GPtrArray) images = fu_firmware_get_images(firmware);
	g_autoptr(GPtrArray) img_blobs =
	    g_ptr_array_new_with_free_func((GDestroyNotify)g_bytes_unref);

	if (!fu_pldm_firmware_check_format_revision(priv->format_revision, error))
		return NULL;
	if (!fu_pldm_firmware_check_version(pkg_ver, &pkg_ver_len, &pkg_ver_kind, error))
		return NULL;

	/* collect component payloads */
	for (guint i = 0; i < images->len; i++) {
		FuFirmware *img = g_ptr_array_index(images, i);
		g_autoptr(GBytes) blob = fu_firmware_write(img, error);
		if (blob == NULL)
			return NULL;
		g_ptr_array_add(img_blobs, g_steal_pointer(&blob));
	}

	/* the device record applies to every component */
	fu_byte_array_set_size(bitmap, MAX((images->len + 7) / 8, 1), 0x00);
	for (guint i = 0; i < images->len; i++)
		FU_BIT_SET(bitmap->data[i / 8], i % 8);
	if (bitmap->len * 8 > G_MAXUINT16) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "too many components: %u",
			    images->len);
		return NULL;
	}

	/* package header information */
	if (!fwupd_guid_from_string(
		fu_pldm_firmware_header_identifier_for_revision(priv->format_revision),
		&identifier,
		FWUPD_GUID_FLAG_NONE,
		error))
		return NULL;
	fu_struct_pldm_header_set_identifier(st_hdr, &identifier);
	fu_struct_pldm_header_set_format_revision(st_hdr, priv->format_revision);
	fu_struct_pldm_header_set_component_bitmap_bit_length(st_hdr, bitmap->len * 8);
	fu_struct_pldm_header_set_version_string_type(st_hdr, pkg_ver_kind);
	fu_struct_pldm_header_set_version_string_length(st_hdr, pkg_ver_len);
	g_byte_array_append(buf, st_hdr->buf->data, st_hdr->buf->len);
	if (pkg_ver_len > 0)
		g_byte_array_append(buf, (const guint8 *)pkg_ver, pkg_ver_len);

	/* firmware device identification area: one plausible record */
	fu_byte_array_append_uint8(buf, 0x01); /* DeviceIDRecordCount */
	fu_struct_pldm_device_id_record_set_descriptor_count(st_rec, 1);
	fu_struct_pldm_device_id_record_set_version_string_type(st_rec, FU_PLDM_STRING_TYPE_ASCII);
	fu_struct_pldm_device_id_record_set_version_string_length(st_rec, 3);
	fu_struct_pldm_descriptor_set_descriptor_type(st_desc,
						      FU_PLDM_DESCRIPTOR_TYPE_PCI_VENDOR_ID);
	fu_struct_pldm_descriptor_set_descriptor_length(st_desc, sizeof(vendor_id));
	{
		guint16 rec_len =
		    st_rec->buf->len + bitmap->len + 3 + st_desc->buf->len + sizeof(vendor_id);
		if (priv->format_revision >= FU_PLDM_FORMAT_REVISION_PAYLOAD_CKSUM)
			rec_len += sizeof(guint32); /* ReferenceManifestLength */
		fu_struct_pldm_device_id_record_set_record_length(st_rec, rec_len);
	}
	g_byte_array_append(buf, st_rec->buf->data, st_rec->buf->len);
	if (priv->format_revision >= FU_PLDM_FORMAT_REVISION_PAYLOAD_CKSUM)
		fu_byte_array_append_uint32(buf, 0, G_LITTLE_ENDIAN); /* ReferenceManifestLength */
	g_byte_array_append(buf, bitmap->data, bitmap->len);
	g_byte_array_append(buf, (const guint8 *)"dev", 3);
	g_byte_array_append(buf, st_desc->buf->data, st_desc->buf->len);
	g_byte_array_append(buf, vendor_id, sizeof(vendor_id));

	/* downstream device identification area (1.1.x+) */
	if (priv->format_revision >= FU_PLDM_FORMAT_REVISION_DOWNSTREAM)
		fu_byte_array_append_uint8(buf, 0x00); /* DownstreamDeviceIDRecordCount */

	/* calculate total header size before emitting component location offsets */
	if (priv->format_revision >= FU_PLDM_FORMAT_REVISION_PAYLOAD_CKSUM)
		trailer_size += sizeof(guint32);
	header_size = buf->len + sizeof(guint16) + trailer_size;
	for (guint i = 0; i < images->len; i++) {
		FuFirmware *img = g_ptr_array_index(images, i);
		gsize comp_ver_len = 0;
		FuPldmStringType comp_ver_kind = FU_PLDM_STRING_TYPE_ASCII;
		if (!fu_pldm_firmware_check_version(fu_firmware_get_version(img),
						    &comp_ver_len,
						    &comp_ver_kind,
						    error))
			return NULL;
		header_size += FU_STRUCT_PLDM_COMPONENT_SIZE + comp_ver_len;
		if (priv->format_revision >= FU_PLDM_FORMAT_REVISION_OPAQUE_DATA)
			header_size += sizeof(guint32); /* ComponentOpaqueDataLength */
	}
	if (header_size > G_MAXUINT16) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "PLDM header size 0x%x exceeds maximum",
			    (guint)header_size);
		return NULL;
	}

	/* component image information area */
	fu_byte_array_append_uint16(buf, images->len, G_LITTLE_ENDIAN);
	payload_offset = header_size;
	for (guint i = 0; i < images->len; i++) {
		FuFirmware *img = g_ptr_array_index(images, i);
		GBytes *blob = g_ptr_array_index(img_blobs, i);
		const gchar *comp_ver = fu_firmware_get_version(img);
		gsize comp_ver_len = 0;
		FuPldmStringType comp_ver_kind = FU_PLDM_STRING_TYPE_ASCII;
		gsize blob_sz = g_bytes_get_size(blob);
		g_autoptr(FuStructPldmComponent) st_comp = fu_struct_pldm_component_new();

		if (!fu_pldm_firmware_check_version(comp_ver, &comp_ver_len, &comp_ver_kind, error))
			return NULL;

		if (FU_IS_PLDM_IMAGE(img)) {
			FuPldmComponentOptions options =
			    fu_pldm_image_get_options(FU_PLDM_IMAGE(img));
			if (options & FU_PLDM_COMPONENT_OPTIONS_COMPONENT_OPAQUE_DATA) {
				g_set_error_literal(error,
						    FWUPD_ERROR,
						    FWUPD_ERROR_NOT_SUPPORTED,
						    "component opaque data is not supported");
				return NULL;
			}
			fu_struct_pldm_component_set_classification(
			    st_comp,
			    fu_pldm_image_get_classification(FU_PLDM_IMAGE(img)));
			fu_struct_pldm_component_set_comparison_stamp(
			    st_comp,
			    fu_pldm_image_get_comparison_stamp(FU_PLDM_IMAGE(img)));
			fu_struct_pldm_component_set_options(st_comp, options);
			fu_struct_pldm_component_set_requested_activation_method(
			    st_comp,
			    fu_pldm_image_get_requested_activation_method(FU_PLDM_IMAGE(img)));
		} else {
			fu_struct_pldm_component_set_classification(
			    st_comp,
			    FU_PLDM_COMPONENT_CLASSIFICATION_FIRMWARE);
			fu_struct_pldm_component_set_comparison_stamp(st_comp, G_MAXUINT32);
		}
		if (fu_firmware_get_idx(img) > G_MAXUINT16) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "component identifier 0x%" G_GINT64_MODIFIER
				    "x exceeds maximum",
				    fu_firmware_get_idx(img));
			return NULL;
		}
		fu_struct_pldm_component_set_identifier(st_comp, fu_firmware_get_idx(img));
		fu_struct_pldm_component_set_location_offset(st_comp, payload_offset);
		fu_struct_pldm_component_set_size(st_comp, blob_sz);
		fu_struct_pldm_component_set_version_string_type(st_comp, comp_ver_kind);
		fu_struct_pldm_component_set_version_string_length(st_comp, comp_ver_len);
		g_byte_array_append(buf, st_comp->buf->data, st_comp->buf->len);
		if (comp_ver_len > 0)
			g_byte_array_append(buf, (const guint8 *)comp_ver, comp_ver_len);
		if (priv->format_revision >= FU_PLDM_FORMAT_REVISION_OPAQUE_DATA) {
			fu_byte_array_append_uint32(buf,
						    0,
						    G_LITTLE_ENDIAN); /* ComponentOpaqueDataLength
								       */
		}
		fu_byte_array_append_bytes(payloads, blob);
		payload_offset += blob_sz;
	}

	/* patch final header_size before calculating PackageHeaderChecksum */
	fu_struct_pldm_header_set_header_size(st_hdr, header_size);
	if (!fu_memcpy_safe(buf->data,
			    buf->len,
			    0x0, /* dst */
			    st_hdr->buf->data,
			    st_hdr->buf->len,
			    0x0, /* src */
			    st_hdr->buf->len,
			    error))
		return NULL;

	/* PackageHeaderChecksum covers everything preceding it */
	crc = fu_crc32(FU_CRC_KIND_B32_STANDARD, buf->data, buf->len);
	fu_byte_array_append_uint32(buf, crc, G_LITTLE_ENDIAN);

	/* PackagePayloadChecksum (1.3.0+) covers the payload that follows the header */
	if (priv->format_revision >= FU_PLDM_FORMAT_REVISION_PAYLOAD_CKSUM) {
		crc = fu_crc32(FU_CRC_KIND_B32_STANDARD, payloads->data, payloads->len);
		fu_byte_array_append_uint32(buf, crc, G_LITTLE_ENDIAN);
	}

	/* append component payloads */
	g_byte_array_append(buf, payloads->data, payloads->len);
	return g_steal_pointer(&buf);
}

static void
fu_pldm_firmware_init(FuPldmFirmware *self)
{
	FuPldmFirmwarePrivate *priv = GET_PRIVATE(self);
	priv->format_revision = FU_PLDM_FORMAT_REVISION_V1_0;
	priv->component_bitmap_bit_length = 8;
	priv->device_records =
	    g_ptr_array_new_with_free_func((GDestroyNotify)fu_pldm_firmware_device_record_free);
	fu_firmware_add_flag(FU_FIRMWARE(self), FU_FIRMWARE_FLAG_HAS_CHECKSUM);
}

static void
fu_pldm_firmware_finalize(GObject *object)
{
	FuPldmFirmware *self = FU_PLDM_FIRMWARE(object);
	FuPldmFirmwarePrivate *priv = GET_PRIVATE(self);
	g_ptr_array_unref(priv->device_records);
	G_OBJECT_CLASS(fu_pldm_firmware_parent_class)->finalize(object);
}

static void
fu_pldm_firmware_class_init(FuPldmFirmwareClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS(klass);
	FuFirmwareClass *firmware_class = FU_FIRMWARE_CLASS(klass);
	object_class->finalize = fu_pldm_firmware_finalize;
	fu_firmware_add_image_gtype(firmware_class, FU_TYPE_PLDM_IMAGE);
	firmware_class->validate = fu_pldm_firmware_validate;
	firmware_class->parse = fu_pldm_firmware_parse;
	firmware_class->build = fu_pldm_firmware_build;
	firmware_class->write = fu_pldm_firmware_write;
	firmware_class->export = fu_pldm_firmware_export;
	fu_firmware_set_size_max(firmware_class, 128 * FU_MB);
}

/**
 * fu_pldm_firmware_new:
 *
 * Creates a new #FuPldmFirmware.
 *
 * Returns: (transfer full): a #FuFirmware
 *
 * Since: 2027.1
 **/
FuFirmware *
fu_pldm_firmware_new(void)
{
	return FU_FIRMWARE(g_object_new(FU_TYPE_PLDM_FIRMWARE, NULL));
}
