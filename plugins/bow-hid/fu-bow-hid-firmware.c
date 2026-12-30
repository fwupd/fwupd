/*
 * Copyright 2026 B.O.W
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-bow-hid-firmware.h"
#include "fu-mem.h"

#define BOW_HID_MAGIC        0x57524249U /* "IBRW" */
#define BOW_HID_INFO_VERSION 11
#define BOW_HID_TRANSFORM    2
#define BOW_HID_PAGE_SIZE    256
#define BOW_HID_INFO_SIZE    256
#define BOW_HID_MAX_SIZE     0x20000
#define BOW_HID_REGION_COUNT 2
#define BOW_HID_REGION_SIZE  0x2C
#define BOW_HID_KB_OFF       0x30
#define BOW_HID_TP_OFF       0x70

typedef struct {
	gboolean present;
	guint16 version;
	guint32 plain_len;
	guint32 stored_len;
	guint32 offset;
} FuBowHidRegion;

struct _FuBowHidFirmware {
	FuFirmware parent_instance;
	FuBowHidRegion regions[BOW_HID_REGION_COUNT];
};

G_DEFINE_TYPE(FuBowHidFirmware, fu_bow_hid_firmware, FU_TYPE_FIRMWARE)

FuFirmware *
fu_bow_hid_firmware_new(void)
{
	return g_object_new(FU_TYPE_BOW_HID_FIRMWARE, NULL);
}

guint16
fu_bow_hid_firmware_get_kb_version(FuBowHidFirmware *self)
{
	g_return_val_if_fail(FU_IS_BOW_HID_FIRMWARE(self), 0);
	return self->regions[0].present ? self->regions[0].version : 0;
}

static gboolean
fu_bow_hid_firmware_parse(FuFirmware *firmware,
			  FuInputStream *stream,
			  FuFirmwareParseFlags flags,
			  GError **error)
{
	FuBowHidFirmware *self = FU_BOW_HID_FIRMWARE(firmware);
	gsize streamsz = 0;
	g_autoptr(GBytes) bytes = NULL;
	const guint8 *buf;
	guint32 magic = 0, page_size = 0, info_size = 0;
	guint8 version, transform, region_count;
	guint64 prev_end = 0;
	gboolean have_prev = FALSE;

	if (!fu_input_stream_size(stream, &streamsz, error))
		return FALSE;
	if (streamsz < BOW_HID_INFO_SIZE || streamsz > BOW_HID_MAX_SIZE) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_FILE,
			    "invalid image size 0x%zx (want 0x%04x..0x%x)",
			    streamsz,
			    (guint)BOW_HID_INFO_SIZE,
			    (guint)BOW_HID_MAX_SIZE);
		return FALSE;
	}
	bytes = fu_input_stream_read_bytes(stream, 0x0, streamsz, NULL, error);
	if (bytes == NULL)
		return FALSE;
	buf = g_bytes_get_data(bytes, NULL);

	if (!fu_memread_uint32_safe(buf, streamsz, 0x00, &magic, G_LITTLE_ENDIAN, error) ||
	    !fu_memread_uint32_safe(buf, streamsz, 0x08, &page_size, G_LITTLE_ENDIAN, error) ||
	    !fu_memread_uint32_safe(buf, streamsz, 0x0C, &info_size, G_LITTLE_ENDIAN, error))
		return FALSE;
	version = buf[0x04];
	transform = buf[0x05];
	region_count = buf[0x07];
	if (magic != BOW_HID_MAGIC || version != BOW_HID_INFO_VERSION ||
	    transform != BOW_HID_TRANSFORM || page_size != BOW_HID_PAGE_SIZE ||
	    info_size != BOW_HID_INFO_SIZE) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_FILE,
			    "invalid IBRW header: magic=0x%08x ver=%u xform=%u page=%u info=%u",
			    magic,
			    version,
			    transform,
			    page_size,
			    info_size);
		return FALSE;
	}
	if (region_count > BOW_HID_REGION_COUNT) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_FILE,
			    "invalid region_count %u",
			    region_count);
		return FALSE;
	}

	for (guint i = 0; i < BOW_HID_REGION_COUNT; i++) {
		FuBowHidRegion *region = &self->regions[i];
		gsize base = (i == 0) ? BOW_HID_KB_OFF : BOW_HID_TP_OFF;
		if (base + BOW_HID_REGION_SIZE > streamsz)
			continue;
		region->present = buf[base + 0x00] != 0;
		if (!region->present)
			continue;
		if (!fu_memread_uint16_safe(buf, streamsz, base + 0x12, &region->version, G_LITTLE_ENDIAN, error) ||
		    !fu_memread_uint32_safe(buf, streamsz, base + 0x14, &region->plain_len, G_LITTLE_ENDIAN, error) ||
		    !fu_memread_uint32_safe(buf, streamsz, base + 0x18, &region->stored_len, G_LITTLE_ENDIAN, error) ||
		    !fu_memread_uint32_safe(buf, streamsz, base + 0x1C, &region->offset, G_LITTLE_ENDIAN, error))
			return FALSE;
		if (region->offset % BOW_HID_PAGE_SIZE != 0 ||
		    region->stored_len % BOW_HID_PAGE_SIZE != 0 ||
		    region->stored_len == 0 ||
		    region->plain_len > region->stored_len) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_FILE,
				    "invalid region %u layout",
				    i);
			return FALSE;
		}
		if ((guint64)region->offset + region->stored_len >
		    MIN(streamsz, BOW_HID_MAX_SIZE)) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_FILE,
				    "region %u out of bounds",
				    i);
			return FALSE;
		}
		if (have_prev && region->offset < prev_end) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_FILE,
				    "region %u overlaps previous region",
				    i);
			return FALSE;
		}
		prev_end = (guint64)region->offset + region->stored_len;
		have_prev = TRUE;
	}

	/* keep the original unmodified blob for write_firmware() */
	fu_firmware_set_bytes(firmware, g_steal_pointer(&bytes));
	return TRUE;
}

static void
fu_bow_hid_firmware_init(FuBowHidFirmware *self)
{
	fu_firmware_set_version_format(FU_FIRMWARE(self), FWUPD_VERSION_FORMAT_BCD);
}

static void
fu_bow_hid_firmware_class_init(FuBowHidFirmwareClass *klass)
{
	FuFirmwareClass *firmware_class = FU_FIRMWARE_CLASS(klass);
	firmware_class->parse = fu_bow_hid_firmware_parse;
}
