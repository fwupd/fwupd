/*
 * Copyright 2026 Aaron Ye <aaron_ye@ilitek.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-ilitek-tddi-firmware.h"
#include "fu-ilitek-tddi-struct.h"

/* the bootloader keeps the first 16 KiB, which is never written */
#define FU_ILITEK_TDDI_FIRMWARE_BOOTLOADER_END 0x4000
/* the AP and MP versions are stored this far before the end of their block */
#define FU_ILITEK_TDDI_FIRMWARE_VERSION_OFFSET 0x1F
/* every block ends with a CRC of the bytes before it */
#define FU_ILITEK_TDDI_FIRMWARE_CRC_SIZE 4
/* the block records have 24-bit flash addresses */
#define FU_ILITEK_TDDI_FIRMWARE_ADDR_MAX 0xFFFFFF
/* 16 blocks are defined, so this leaves some room for new ones */
#define FU_ILITEK_TDDI_FIRMWARE_BLOCKS_MAX 32

struct _FuIlitekTddiFirmware {
	FuIhexFirmware parent_instance;
	guint32 mp_version;
};

G_DEFINE_TYPE(FuIlitekTddiFirmware, fu_ilitek_tddi_firmware, FU_TYPE_IHEX_FIRMWARE)

static void
fu_ilitek_tddi_firmware_export(FuFirmware *firmware,
			       FuFirmwareExportFlags flags,
			       FwupdJsonObject *json_object)
{
	FuIlitekTddiFirmware *self = FU_ILITEK_TDDI_FIRMWARE(firmware);
	fwupd_json_object_add_integer(json_object, "mp_version", self->mp_version);
}

/* remove the nonstandard records, which the ihex parser rejects, keeping the block table */
static GPtrArray *
fu_ilitek_tddi_firmware_strip_records(FuIlitekTddiFirmware *self, GError **error)
{
	GPtrArray *records = fu_ihex_firmware_get_records(FU_IHEX_FIRMWARE(self));
	g_autoptr(GPtrArray) st_infos =
	    g_ptr_array_new_with_free_func((GDestroyNotify)fu_struct_ilitek_tddi_block_info_unref);

	for (guint i = records->len; i > 0; i--) {
		FuIhexFirmwareRecord *rcd = g_ptr_array_index(records, i - 1);
		if (rcd->record_type <= FU_IHEX_FIRMWARE_RECORD_TYPE_START_LINEAR)
			continue;
		if (rcd->record_type == FU_ILITEK_TDDI_HEX_RECORD_TYPE_BLOCK_INFO) {
			g_autoptr(FuStructIlitekTddiBlockInfo) st = NULL;

			/* the CRC of each one is calculated */
			if (st_infos->len >= FU_ILITEK_TDDI_FIRMWARE_BLOCKS_MAX) {
				g_set_error(error,
					    FWUPD_ERROR,
					    FWUPD_ERROR_INVALID_FILE,
					    "too many block records, limit is %u",
					    (guint)FU_ILITEK_TDDI_FIRMWARE_BLOCKS_MAX);
				return NULL;
			}
			st = fu_struct_ilitek_tddi_block_info_parse(rcd->data->data,
								    rcd->data->len,
								    0x0,
								    error);
			if (st == NULL) {
				g_prefix_error(error, "invalid block record on line %u: ", rcd->ln);
				return NULL;
			}
			g_ptr_array_insert(st_infos, 0, g_steal_pointer(&st));
		} else {
			g_debug("ignoring record type 0x%02x on line %u",
				rcd->record_type,
				rcd->ln);
		}
		g_ptr_array_remove_index(records, i - 1);
	}
	if (st_infos->len == 0) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_FILE,
				    "no block records");
		return NULL;
	}
	return g_steal_pointer(&st_infos);
}

static gboolean
fu_ilitek_tddi_firmware_parse_block(FuIlitekTddiFirmware *self,
				    GBytes *blob,
				    FuStructIlitekTddiBlockInfo *st,
				    GError **error)
{
	guint32 start = fu_struct_ilitek_tddi_block_info_get_start(st);
	guint32 end = fu_struct_ilitek_tddi_block_info_get_end(st);
	guint8 idx = fu_struct_ilitek_tddi_block_info_get_idx(st);
	guint32 crc_calc;
	guint32 crc_file = 0;
	gsize bufsz = 0;
	const guint8 *buf;
	g_autoptr(FuFirmware) img = NULL;
	g_autoptr(GBytes) blob_block = NULL;

	if (end < start + FU_ILITEK_TDDI_FIRMWARE_CRC_SIZE) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_FILE,
			    "block %u is invalid: 0x%x to 0x%x",
			    idx,
			    start,
			    end);
		return FALSE;
	}
	blob_block = fu_bytes_new_offset(blob, start, (gsize)end - start + 1, error);
	if (blob_block == NULL) {
		g_prefix_error(error, "block %u: ", idx);
		return FALSE;
	}

	/* the device checks each block after writing, which is too late for a broken file, so this
	 * is not skipped with the ignore-checksum flag */
	buf = g_bytes_get_data(blob_block, &bufsz);
	crc_calc = fu_crc32(FU_CRC_KIND_B32_MPEG2, buf, bufsz - FU_ILITEK_TDDI_FIRMWARE_CRC_SIZE);
	if (!fu_memread_uint32_safe(buf,
				    bufsz,
				    bufsz - FU_ILITEK_TDDI_FIRMWARE_CRC_SIZE,
				    &crc_file,
				    G_BIG_ENDIAN,
				    error))
		return FALSE;
	g_debug("block %u (%s): 0x%06x to 0x%06x, crc 0x%08x",
		idx,
		fu_ilitek_tddi_block_to_string(idx),
		start,
		end,
		crc_file);
	if (crc_calc != crc_file) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_FILE,
			    "block %u crc invalid, got 0x%08x, expected 0x%08x",
			    idx,
			    crc_calc,
			    crc_file);
		return FALSE;
	}

	/* the bootloader is never updated */
	if (idx == FU_ILITEK_TDDI_BLOCK_BOOTLOADER)
		return TRUE;
	if (start < FU_ILITEK_TDDI_FIRMWARE_BOOTLOADER_END) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_FILE,
			    "block %u at 0x%x overlaps the bootloader",
			    idx,
			    start);
		return FALSE;
	}

	/* the versions are at a fixed place near the end of their block */
	if (idx == FU_ILITEK_TDDI_BLOCK_AP) {
		guint32 version_raw = 0;
		if (!fu_memread_uint32_safe(buf,
					    bufsz,
					    bufsz - FU_ILITEK_TDDI_FIRMWARE_VERSION_OFFSET - 1,
					    &version_raw,
					    G_BIG_ENDIAN,
					    error))
			return FALSE;
		fu_firmware_set_version_raw(FU_FIRMWARE(self), version_raw);
	} else if (idx == FU_ILITEK_TDDI_BLOCK_MP) {
		if (!fu_memread_uint32_safe(buf,
					    bufsz,
					    bufsz - FU_ILITEK_TDDI_FIRMWARE_VERSION_OFFSET - 1,
					    &self->mp_version,
					    G_BIG_ENDIAN,
					    error))
			return FALSE;
	}

	img = fu_firmware_new_from_bytes(blob_block);
	fu_firmware_set_idx(img, idx);
	fu_firmware_set_addr(img, start);
	fu_firmware_set_id(img, fu_ilitek_tddi_block_to_string(idx));
	return fu_firmware_add_image(FU_FIRMWARE(self), img, error);
}

static gboolean
fu_ilitek_tddi_firmware_parse(FuFirmware *firmware,
			      FuInputStream *stream,
			      FuFirmwareParseFlags flags,
			      GError **error)
{
	FuFirmwareClass *klass = FU_FIRMWARE_CLASS(fu_ilitek_tddi_firmware_parent_class);
	FuIlitekTddiFirmware *self = FU_ILITEK_TDDI_FIRMWARE(firmware);
	g_autoptr(FuFirmware) img_ap = NULL;
	g_autoptr(FuFirmware) img_mp = NULL;
	g_autoptr(GByteArray) buf = g_byte_array_new();
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GBytes) blob_hex = NULL;
	g_autoptr(GPtrArray) st_infos = NULL;

	/* FuIhexFirmware->parse turns the remaining records into one image */
	st_infos = fu_ilitek_tddi_firmware_strip_records(self, error);
	if (st_infos == NULL)
		return FALSE;
	if (!klass->parse(firmware, stream, flags, error))
		return FALSE;

	if (fu_firmware_get_addr(firmware) > FU_ILITEK_TDDI_FIRMWARE_ADDR_MAX) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_FILE,
			    "address 0x%x is outside of the flash",
			    (guint)fu_firmware_get_addr(firmware));
		return FALSE;
	}

	/* make addresses in the image the same as flash addresses */
	blob_hex = fu_firmware_get_bytes(firmware, error);
	if (blob_hex == NULL)
		return FALSE;
	fu_byte_array_set_size(buf, fu_firmware_get_addr(firmware), 0xFF);
	fu_byte_array_append_bytes(buf, blob_hex);
	blob = g_byte_array_free_to_bytes(g_steal_pointer(&buf));

	for (guint i = 0; i < st_infos->len; i++) {
		FuStructIlitekTddiBlockInfo *st = g_ptr_array_index(st_infos, i);
		if (!fu_ilitek_tddi_firmware_parse_block(self, blob, st, error))
			return FALSE;
	}

	/* both are needed to tell the version and to run the touch */
	img_ap = fu_firmware_get_image_by_idx(firmware, FU_ILITEK_TDDI_BLOCK_AP, error);
	if (img_ap == NULL)
		return FALSE;
	img_mp = fu_firmware_get_image_by_idx(firmware, FU_ILITEK_TDDI_BLOCK_MP, error);
	if (img_mp == NULL)
		return FALSE;

	/* success */
	return TRUE;
}

static gboolean
fu_ilitek_tddi_firmware_build(FuFirmware *firmware, FwupdJsonObject *json_object, GError **error)
{
	FuIlitekTddiFirmware *self = FU_ILITEK_TDDI_FIRMWARE(firmware);
	gint64 tmp = 0;

	if (!fwupd_json_object_get_integer_with_default(json_object, "mp_version", &tmp, 0, error))
		return FALSE;
	if (tmp < 0 || tmp > G_MAXUINT32) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "mp_version is not a 32-bit value");
		return FALSE;
	}
	self->mp_version = tmp;

	/* success */
	return TRUE;
}

/* the block contents with the version and the CRC filled in */
static GByteArray *
fu_ilitek_tddi_firmware_write_block(FuIlitekTddiFirmware *self, FuFirmware *img, GError **error)
{
	guint64 addr = fu_firmware_get_addr(img);
	guint64 idx = fu_firmware_get_idx(img);
	guint32 crc;
	g_autoptr(GByteArray) buf = g_byte_array_new();
	g_autoptr(GBytes) blob = NULL;

	blob = fu_firmware_write(img, error);
	if (blob == NULL)
		return NULL;
	fu_byte_array_append_bytes(buf, blob);
	if (idx > G_MAXUINT8 || buf->len <= FU_ILITEK_TDDI_FIRMWARE_CRC_SIZE ||
	    addr < FU_ILITEK_TDDI_FIRMWARE_BOOTLOADER_END ||
	    addr > FU_ILITEK_TDDI_FIRMWARE_ADDR_MAX ||
	    buf->len - 1 > FU_ILITEK_TDDI_FIRMWARE_ADDR_MAX - addr) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "block 0x%x is invalid: 0x%x bytes at 0x%x",
			    (guint)idx,
			    buf->len,
			    (guint)addr);
		return NULL;
	}
	if (idx == FU_ILITEK_TDDI_BLOCK_AP || idx == FU_ILITEK_TDDI_BLOCK_MP) {
		guint32 version_raw = idx == FU_ILITEK_TDDI_BLOCK_AP
					  ? fu_firmware_get_version_raw(FU_FIRMWARE(self))
					  : self->mp_version;
		if (!fu_memwrite_uint32_safe(buf->data,
					     buf->len,
					     (gsize)buf->len -
						 FU_ILITEK_TDDI_FIRMWARE_VERSION_OFFSET - 1,
					     version_raw,
					     G_BIG_ENDIAN,
					     error))
			return NULL;
	}
	crc =
	    fu_crc32(FU_CRC_KIND_B32_MPEG2, buf->data, buf->len - FU_ILITEK_TDDI_FIRMWARE_CRC_SIZE);
	if (!fu_memwrite_uint32_safe(buf->data,
				     buf->len,
				     buf->len - FU_ILITEK_TDDI_FIRMWARE_CRC_SIZE,
				     crc,
				     G_BIG_ENDIAN,
				     error))
		return NULL;
	return g_steal_pointer(&buf);
}

/* the block table goes in nonstandard records before the usual ihex data */
static void
fu_ilitek_tddi_firmware_write_block_info(GString *str, guint32 start, guint32 end, guint8 idx)
{
	guint8 checksum;
	g_autoptr(FuStructIlitekTddiBlockInfo) st = fu_struct_ilitek_tddi_block_info_new();

	fu_struct_ilitek_tddi_block_info_set_start(st, start);
	fu_struct_ilitek_tddi_block_info_set_end(st, end);
	fu_struct_ilitek_tddi_block_info_set_idx(st, idx);
	checksum = st->buf->len + FU_ILITEK_TDDI_HEX_RECORD_TYPE_BLOCK_INFO +
		   fu_sum8(st->buf->data, st->buf->len);
	g_string_append_printf(str,
			       ":%02X0000%02X",
			       st->buf->len,
			       (guint)FU_ILITEK_TDDI_HEX_RECORD_TYPE_BLOCK_INFO);
	for (guint i = 0; i < st->buf->len; i++)
		g_string_append_printf(str, "%02X", st->buf->data[i]);
	g_string_append_printf(str, "%02X\n", (guint)(guint8)(0x100 - checksum));
}

static GByteArray *
fu_ilitek_tddi_firmware_write(FuFirmware *firmware, GError **error)
{
	FuIlitekTddiFirmware *self = FU_ILITEK_TDDI_FIRMWARE(firmware);
	guint32 addr_min = G_MAXUINT32;
	g_autoptr(FuFirmware) ihex = fu_ihex_firmware_new();
	g_autoptr(GByteArray) buf = g_byte_array_new();
	g_autoptr(GByteArray) flash = g_byte_array_new();
	g_autoptr(GBytes) blob_flash = NULL;
	g_autoptr(GBytes) blob_ihex = NULL;
	g_autoptr(GPtrArray) imgs = fu_firmware_get_images(firmware);
	g_autoptr(GString) str = g_string_new(NULL);

	if (imgs->len == 0) {
		g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA, "no blocks");
		return NULL;
	}
	for (guint i = 0; i < imgs->len; i++) {
		FuFirmware *img = g_ptr_array_index(imgs, i);
		addr_min = MIN(addr_min, fu_firmware_get_addr(img));
	}

	/* the blocks do not have to be sorted, and the space in between is erased flash */
	for (guint i = 0; i < imgs->len; i++) {
		FuFirmware *img = g_ptr_array_index(imgs, i);
		gsize offset = fu_firmware_get_addr(img) - addr_min;
		g_autoptr(GByteArray) block = NULL;

		block = fu_ilitek_tddi_firmware_write_block(self, img, error);
		if (block == NULL)
			return NULL;
		if (flash->len < offset + block->len)
			fu_byte_array_set_size(flash, offset + block->len, 0xFF);
		if (!fu_memcpy_safe(flash->data,
				    flash->len,
				    offset,
				    block->data,
				    block->len,
				    0x0,
				    block->len,
				    error))
			return NULL;
		fu_ilitek_tddi_firmware_write_block_info(str,
							 fu_firmware_get_addr(img),
							 fu_firmware_get_addr(img) + block->len - 1,
							 fu_firmware_get_idx(img));
	}

	/* the parent class would write the image that was parsed, not the blocks */
	blob_flash = g_byte_array_free_to_bytes(g_steal_pointer(&flash));
	fu_firmware_set_addr(ihex, addr_min);
	fu_firmware_set_bytes(ihex, blob_flash);
	blob_ihex = fu_firmware_write(ihex, error);
	if (blob_ihex == NULL)
		return NULL;
	g_byte_array_append(buf, (const guint8 *)str->str, str->len);
	fu_byte_array_append_bytes(buf, blob_ihex);
	return g_steal_pointer(&buf);
}

static gchar *
fu_ilitek_tddi_firmware_convert_version(FuFirmware *firmware, guint64 version_raw)
{
	return fu_version_from_uint32(version_raw, fu_firmware_get_version_format(firmware));
}

static void
fu_ilitek_tddi_firmware_init(FuIlitekTddiFirmware *self)
{
	fu_ihex_firmware_set_padding_value(FU_IHEX_FIRMWARE(self), 0xFF);
	fu_firmware_set_version_format(FU_FIRMWARE(self), FWUPD_VERSION_FORMAT_QUAD);
}

static void
fu_ilitek_tddi_firmware_class_init(FuIlitekTddiFirmwareClass *klass)
{
	FuFirmwareClass *firmware_class = FU_FIRMWARE_CLASS(klass);
	firmware_class->parse = fu_ilitek_tddi_firmware_parse;
	firmware_class->write = fu_ilitek_tddi_firmware_write;
	firmware_class->build = fu_ilitek_tddi_firmware_build;
	firmware_class->export = fu_ilitek_tddi_firmware_export;
	firmware_class->convert_version = fu_ilitek_tddi_firmware_convert_version;
	fu_firmware_set_images_max(firmware_class, FU_ILITEK_TDDI_FIRMWARE_BLOCKS_MAX);
	fu_firmware_set_size_max(firmware_class, 4 * FU_MB);
}

FuFirmware *
fu_ilitek_tddi_firmware_new(void)
{
	return FU_FIRMWARE(g_object_new(FU_TYPE_ILITEK_TDDI_FIRMWARE, NULL));
}
