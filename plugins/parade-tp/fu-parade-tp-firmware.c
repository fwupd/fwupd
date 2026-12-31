/*
 * Copyright 2026 Ruvim Piholyuk <ruvim.piholyuk@paradetech.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include <fwupdplugin.h>

#include <inttypes.h>

#include "fu-parade-tp-common.h"
#include "fu-parade-tp-firmware.h"
#include "fu-parade-tp-image.h"
#include "fu-parade-tp-struct.h"

struct _FuParadeTpFirmware {
	FuFirmware parent_instance;
};

G_DEFINE_TYPE(FuParadeTpFirmware, fu_parade_tp_firmware, FU_TYPE_FIRMWARE)

static gboolean
fu_parade_tp_firmware_validate(FuFirmware *firmware,
			       FuInputStream *stream,
			       gsize offset,
			       GError **error)
{
	return fu_struct_parade_tp_multibin_hdr_validate_stream(stream, offset, error);
}

static gboolean
fu_parade_tp_firmware_check_file_id(FuParadeTpFirmware *self,
				    guint idx,
				    guint16 ttpid,
				    guint8 file_id,
				    GError **error)
{
	g_autoptr(GPtrArray) imgs = fu_firmware_get_images(FU_FIRMWARE(self));

	for (guint i = 0; i < imgs->len; i++) {
		FuFirmware *img = g_ptr_array_index(imgs, i);
		if (fu_parade_tp_image_get_ttpid(FU_PARADE_TP_IMAGE(img)) == ttpid &&
		    fu_firmware_get_idx(img) == file_id) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_FILE,
				    "entry %u: file ID %u is already used for TTPID 0x%04x",
				    idx,
				    file_id,
				    ttpid);
			return FALSE;
		}
	}

	return TRUE;
}

static gboolean
fu_parade_tp_firmware_parse_entry(FuParadeTpFirmware *self,
				  FuInputStream *stream,
				  guint idx,
				  FuFirmwareParseFlags flags,
				  GError **error)
{
	FuFirmware *firmware = FU_FIRMWARE(self);
	const gchar *image_type_str;
	const guint8 *checksum_buf;
	gsize checksum_bufsz = 0;
	gsize offset = FU_STRUCT_PARADE_TP_MULTIBIN_HDR_SIZE +
		       ((gsize)idx * FU_STRUCT_PARADE_TP_MULTIBIN_ENTRY_SIZE);
	guint8 file_id;
	guint8 image_type;
	g_autofree gchar *checksum_actual = NULL;
	g_autofree gchar *checksum_expected = NULL;
	g_autoptr(FuFirmware) img = fu_parade_tp_image_new();
	g_autoptr(FuInputStream) stream_img = NULL;
	g_autoptr(FuStructParadeTpMultibinEntry) st = NULL;
	g_autoptr(GByteArray) checksum_array = g_byte_array_new();

	st = fu_struct_parade_tp_multibin_entry_parse_stream(stream, offset, error);
	if (st == NULL)
		return FALSE;

	file_id = fu_struct_parade_tp_multibin_entry_get_file_id(st);
	image_type = fu_struct_parade_tp_multibin_entry_get_image_type(st);
	image_type_str = fu_parade_tp_image_type_to_string(image_type);
	if (image_type_str == NULL) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "entry %u has unknown image type 0x%02x",
			    idx,
			    image_type);
		return FALSE;
	}
	g_debug("entry %u: %s, TTPID 0x%04x, file ID %u, options 0x%02x, size 0x%x at 0x%x",
		idx,
		image_type_str,
		fu_struct_parade_tp_multibin_entry_get_ttpid(st),
		file_id,
		fu_struct_parade_tp_multibin_entry_get_image_options(st),
		fu_struct_parade_tp_multibin_entry_get_image_size(st),
		fu_struct_parade_tp_multibin_entry_get_image_offset(st));

	if (fu_struct_parade_tp_multibin_entry_get_image_size(st) == 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_FILE,
			    "entry %u has zero size",
			    idx);
		return FALSE;
	}

	if (!fu_parade_tp_firmware_check_file_id(self,
						 idx,
						 fu_struct_parade_tp_multibin_entry_get_ttpid(st),
						 file_id,
						 error))
		return FALSE;

	stream_img =
	    fu_partial_input_stream_new(stream,
					fu_struct_parade_tp_multibin_entry_get_image_offset(st),
					fu_struct_parade_tp_multibin_entry_get_image_size(st),
					error);
	if (stream_img == NULL) {
		g_prefix_error(error, "entry %u: ", idx);
		return FALSE;
	}

	checksum_buf = fu_struct_parade_tp_multibin_entry_get_sha256(st, &checksum_bufsz);
	g_byte_array_append(checksum_array, checksum_buf, checksum_bufsz);
	checksum_expected = fu_byte_array_to_string(checksum_array);
	checksum_actual = fu_input_stream_compute_checksum(stream_img, G_CHECKSUM_SHA256, error);
	if (checksum_actual == NULL)
		return FALSE;
	if (g_strcmp0(checksum_expected, checksum_actual) != 0) {
		if ((flags & FU_FIRMWARE_PARSE_FLAG_IGNORE_CHECKSUM) == 0) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_FILE,
				    "entry %u SHA-256 is %s, expected %s",
				    idx,
				    checksum_actual,
				    checksum_expected);
			return FALSE;
		}
		g_warning("ignoring SHA-256 mismatch for entry %u", idx);
	}

	fu_parade_tp_image_set_ttpid(FU_PARADE_TP_IMAGE(img),
				     fu_struct_parade_tp_multibin_entry_get_ttpid(st));
	fu_parade_tp_image_set_image_type(FU_PARADE_TP_IMAGE(img), image_type);
	fu_parade_tp_image_set_image_options(
	    FU_PARADE_TP_IMAGE(img),
	    fu_struct_parade_tp_multibin_entry_get_image_options(st));
	fu_firmware_set_id(img, image_type_str);
	fu_firmware_set_idx(img, file_id);
	fu_firmware_set_offset(img, fu_struct_parade_tp_multibin_entry_get_image_offset(st));
	if (!fu_firmware_set_stream(img, stream_img, error))
		return FALSE;
	return fu_firmware_add_image(firmware, img, error);
}

static gboolean
fu_parade_tp_firmware_parse(FuFirmware *firmware,
			    FuInputStream *stream,
			    FuFirmwareParseFlags flags,
			    GError **error)
{
	gsize crc_offset;
	guint8 num_entries;
	guint16 crc_actual;
	guint16 crc_expected = 0;
	guint16 header_len;
	g_autoptr(FuStructParadeTpMultibinHdr) st_hdr = NULL;
	g_autoptr(GByteArray) buf = NULL;

	st_hdr = fu_struct_parade_tp_multibin_hdr_parse_stream(stream, 0x0, error);
	if (st_hdr == NULL)
		return FALSE;
	num_entries = fu_struct_parade_tp_multibin_hdr_get_num_entries(st_hdr);
	if (num_entries == 0) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_FILE,
				    "container has no images");
		return FALSE;
	}

	crc_offset = FU_STRUCT_PARADE_TP_MULTIBIN_HDR_SIZE +
		     ((gsize)num_entries * FU_STRUCT_PARADE_TP_MULTIBIN_ENTRY_SIZE);
	header_len = fu_struct_parade_tp_multibin_hdr_get_header_len(st_hdr);
	if (header_len != crc_offset) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_FILE,
			    "header length 0x%x does not match %u entries",
			    header_len,
			    num_entries);
		return FALSE;
	}

	buf = fu_input_stream_read_byte_array(stream, 0x0, crc_offset, NULL, error);
	if (buf == NULL)
		return FALSE;

	if (!fu_input_stream_read_u16(stream, crc_offset, &crc_expected, G_LITTLE_ENDIAN, error))
		return FALSE;

	crc_actual = fu_crc16(FU_CRC_KIND_B16_CCITT_FALSE, buf->data, buf->len);
	if (crc_actual != crc_expected) {
		if ((flags & FU_FIRMWARE_PARSE_FLAG_IGNORE_CHECKSUM) == 0) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_FILE,
				    "header CRC is 0x%04x, expected 0x%04x",
				    crc_actual,
				    crc_expected);
			return FALSE;
		}
		g_warning("ignoring header CRC mismatch");
	}

	for (guint i = 0; i < num_entries; i++) {
		if (!fu_parade_tp_firmware_parse_entry(FU_PARADE_TP_FIRMWARE(firmware),
						       stream,
						       i,
						       flags,
						       error))
			return FALSE;
	}

	return TRUE;
}

static gboolean
fu_parade_tp_firmware_write_image(FuParadeTpImage *img,
				  GBytes *blob,
				  gsize offset,
				  GByteArray *buf,
				  GError **error)
{
	guint64 file_id = fu_firmware_get_idx(FU_FIRMWARE(img));
	gsize digestsz = 32;
	guint8 digest[32] = {0x0};
	g_autoptr(FuStructParadeTpMultibinEntry) st_entry =
	    fu_struct_parade_tp_multibin_entry_new();
	g_autoptr(GChecksum) checksum = g_checksum_new(G_CHECKSUM_SHA256);

	if (file_id > G_MAXUINT8) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "invalid file ID 0x%" PRIx64,
			    file_id);
		return FALSE;
	}
	fu_struct_parade_tp_multibin_entry_set_ttpid(st_entry, fu_parade_tp_image_get_ttpid(img));
	fu_struct_parade_tp_multibin_entry_set_file_id(st_entry, file_id);
	fu_struct_parade_tp_multibin_entry_set_image_type(st_entry,
							  fu_parade_tp_image_get_image_type(img));
	fu_struct_parade_tp_multibin_entry_set_image_options(
	    st_entry,
	    fu_parade_tp_image_get_image_options(img));
	fu_struct_parade_tp_multibin_entry_set_image_size(st_entry, g_bytes_get_size(blob));
	fu_struct_parade_tp_multibin_entry_set_image_offset(st_entry, offset);
	g_checksum_update(checksum, g_bytes_get_data(blob, NULL), (gssize)g_bytes_get_size(blob));
	g_checksum_get_digest(checksum, digest, &digestsz);
	if (!fu_struct_parade_tp_multibin_entry_set_sha256(st_entry, digest, digestsz, error))
		return FALSE;
	g_byte_array_append(buf, st_entry->buf->data, st_entry->buf->len);
	return TRUE;
}

static GByteArray *
fu_parade_tp_firmware_write(FuFirmware *firmware, GError **error)
{
	gsize offset;
	gsize images_size = 0;
	gsize totalsz;
	g_autoptr(FuStructParadeTpMultibinHdr) st_hdr = fu_struct_parade_tp_multibin_hdr_new();
	g_autoptr(GByteArray) buf = g_byte_array_new();
	g_autoptr(GPtrArray) blobs = g_ptr_array_new_with_free_func((GDestroyNotify)g_bytes_unref);
	g_autoptr(GPtrArray) imgs = fu_firmware_get_images(firmware);

	if (imgs->len == 0 || imgs->len > G_MAXUINT8) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "container must have 1 to 255 images, got %u",
			    imgs->len);
		return NULL;
	}

	for (guint i = 0; i < imgs->len; i++) {
		FuFirmware *img = g_ptr_array_index(imgs, i);
		guint8 image_type = fu_parade_tp_image_get_image_type(FU_PARADE_TP_IMAGE(img));
		guint16 ttpid = fu_parade_tp_image_get_ttpid(FU_PARADE_TP_IMAGE(img));
		g_autoptr(GBytes) blob = NULL;

		if (fu_parade_tp_image_type_to_string(image_type) == NULL) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "image %u has unknown image type 0x%02x",
				    i,
				    image_type);
			return NULL;
		}
		for (guint j = 0; j < i; j++) {
			FuFirmware *img_prev = g_ptr_array_index(imgs, j);
			if (fu_parade_tp_image_get_ttpid(FU_PARADE_TP_IMAGE(img_prev)) == ttpid &&
			    fu_firmware_get_idx(img_prev) == fu_firmware_get_idx(img)) {
				g_set_error(error,
					    FWUPD_ERROR,
					    FWUPD_ERROR_INVALID_DATA,
					    "image %u: file ID %" PRIu64
					    " is already used for TTPID 0x%04x",
					    i,
					    fu_firmware_get_idx(img),
					    ttpid);
				return NULL;
			}
		}
		blob = fu_firmware_write(img, error);
		if (blob == NULL)
			return NULL;
		if (g_bytes_get_size(blob) == 0) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "image %u is empty",
				    i);
			return NULL;
		}
		images_size += g_bytes_get_size(blob);
		g_ptr_array_add(blobs, g_steal_pointer(&blob));
	}

	offset = FU_STRUCT_PARADE_TP_MULTIBIN_HDR_SIZE +
		 ((gsize)imgs->len * FU_STRUCT_PARADE_TP_MULTIBIN_ENTRY_SIZE);
	totalsz = offset + sizeof(guint16) + images_size;
	if (totalsz > G_MAXUINT32) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "container is too large");
		return NULL;
	}
	if (fu_firmware_get_size_max(firmware) > 0 &&
	    totalsz > fu_firmware_get_size_max(firmware)) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "container is 0x%zx bytes, limit is 0x%zx",
			    totalsz,
			    fu_firmware_get_size_max(firmware));
		return NULL;
	}

	fu_struct_parade_tp_multibin_hdr_set_header_len(st_hdr, offset);
	fu_struct_parade_tp_multibin_hdr_set_images_size(st_hdr, images_size);
	fu_struct_parade_tp_multibin_hdr_set_num_entries(st_hdr, imgs->len);
	g_byte_array_append(buf, st_hdr->buf->data, st_hdr->buf->len);

	offset += sizeof(guint16);
	for (guint i = 0; i < imgs->len; i++) {
		GBytes *blob = g_ptr_array_index(blobs, i);
		if (!fu_parade_tp_firmware_write_image(g_ptr_array_index(imgs, i),
						       blob,
						       offset,
						       buf,
						       error)) {
			g_prefix_error(error, "image %u: ", i);
			return NULL;
		}
		offset += g_bytes_get_size(blob);
	}

	fu_byte_array_append_uint16(buf,
				    fu_crc16(FU_CRC_KIND_B16_CCITT_FALSE, buf->data, buf->len),
				    G_LITTLE_ENDIAN);

	for (guint i = 0; i < blobs->len; i++)
		fu_byte_array_append_bytes(buf, g_ptr_array_index(blobs, i));

	return g_steal_pointer(&buf);
}

static void
fu_parade_tp_firmware_init(FuParadeTpFirmware *self)
{
	fu_firmware_add_flag(FU_FIRMWARE(self), FU_FIRMWARE_FLAG_HAS_CHECKSUM);
	fu_firmware_add_flag(FU_FIRMWARE(self), FU_FIRMWARE_FLAG_NO_AUTO_DETECTION);
}

static void
fu_parade_tp_firmware_class_init(FuParadeTpFirmwareClass *klass)
{
	FuFirmwareClass *firmware_class = FU_FIRMWARE_CLASS(klass);
	fu_firmware_add_image_gtype(firmware_class, FU_TYPE_PARADE_TP_IMAGE);
	fu_firmware_set_images_max(firmware_class, G_MAXUINT8);
	fu_firmware_set_size_max(firmware_class, 0xfa000);
	firmware_class->validate = fu_parade_tp_firmware_validate;
	firmware_class->parse = fu_parade_tp_firmware_parse;
	firmware_class->write = fu_parade_tp_firmware_write;
}

FuFirmware *
fu_parade_tp_firmware_new(void)
{
	return FU_FIRMWARE(g_object_new(FU_TYPE_PARADE_TP_FIRMWARE, NULL));
}
