/*
 * Copyright 2026 B.O.W
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-bow-hid-firmware.h"
#include "fu-bow-hid-image.h"
#include "fu-bow-hid-struct.h"

#define BOW_HID_PAGE_SIZE    256
#define BOW_HID_INFO_SIZE    256
#define BOW_HID_MAX_SIZE     0x20000
#define BOW_HID_REGION_COUNT 2

static const gsize fu_bow_hid_region_offsets[] = {0x30, 0x70};

struct _FuBowHidFirmware {
	FuFirmware parent_instance;
};

G_DEFINE_TYPE(FuBowHidFirmware, fu_bow_hid_firmware, FU_TYPE_FIRMWARE)

static gboolean
fu_bow_hid_firmware_parse(FuFirmware *firmware,
			  FuInputStream *stream,
			  FuFirmwareParseFlags flags,
			  GError **error)
{
	gsize streamsz = 0;
	guint8 region_count = 0;
	guint64 prev_end = 0;
	gboolean have_prev = FALSE;
	g_autoptr(FuStructBowHidInfoHeader) st_hdr = NULL;
	g_autoptr(FuFirmware) img_kb = NULL;

	if (!fu_input_stream_size(stream, &streamsz, error))
		return FALSE;
	if (streamsz < BOW_HID_INFO_SIZE) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_FILE,
			    "image too short: %zu",
			    streamsz);
		return FALSE;
	}
	st_hdr = fu_struct_bow_hid_info_header_parse_stream(stream, 0x0, error);
	if (st_hdr == NULL)
		return FALSE;
	region_count = fu_struct_bow_hid_info_header_get_region_count(st_hdr);
	if (region_count > BOW_HID_REGION_COUNT) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_FILE,
			    "invalid region_count %u",
			    region_count);
		return FALSE;
	}

	for (guint i = 0; i < G_N_ELEMENTS(fu_bow_hid_region_offsets); i++) {
		const gsize base = fu_bow_hid_region_offsets[i];
		g_autoptr(FuStructBowHidRegion) st_rgn = NULL;
		g_autoptr(FuBowHidImage) img = NULL;
		guint32 offset;
		guint32 plain_len;
		guint32 stored_len;

		if (base + FU_STRUCT_BOW_HID_REGION_SIZE > streamsz)
			continue;
		st_rgn = fu_struct_bow_hid_region_parse_stream(stream, base, error);
		if (st_rgn == NULL)
			return FALSE;
		if (fu_struct_bow_hid_region_get_present(st_rgn) == 0)
			continue;
		offset = fu_struct_bow_hid_region_get_offset(st_rgn);
		plain_len = fu_struct_bow_hid_region_get_plain_len(st_rgn);
		stored_len = fu_struct_bow_hid_region_get_stored_len(st_rgn);
		if (offset < BOW_HID_INFO_SIZE) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_FILE,
				    "region %u overlaps information page",
				    i);
			return FALSE;
		}
		if (offset % BOW_HID_PAGE_SIZE != 0) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_FILE,
				    "region %u offset 0x%x not page aligned",
				    i,
				    offset);
			return FALSE;
		}
		if (stored_len == 0 || stored_len % BOW_HID_PAGE_SIZE != 0) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_FILE,
				    "region %u invalid stored_len 0x%x",
				    i,
				    stored_len);
			return FALSE;
		}
		if (plain_len > stored_len) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_FILE,
				    "region %u plain_len 0x%x exceeds stored_len 0x%x",
				    i,
				    plain_len,
				    stored_len);
			return FALSE;
		}
		if ((guint64)offset + stored_len > MIN(streamsz, BOW_HID_MAX_SIZE)) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_FILE,
				    "region %u out of bounds",
				    i);
			return FALSE;
		}
		if (have_prev && offset < prev_end) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_FILE,
				    "region %u overlaps previous region",
				    i);
			return FALSE;
		}
		prev_end = (guint64)offset + stored_len;
		have_prev = TRUE;

		img = fu_bow_hid_image_new();
		fu_firmware_set_idx(FU_FIRMWARE(img), i);
		fu_firmware_set_version_raw(FU_FIRMWARE(img),
					    fu_struct_bow_hid_region_get_version(st_rgn));
		fu_bow_hid_image_set_offset(img, offset);
		fu_bow_hid_image_set_plain_len(img, plain_len);
		fu_bow_hid_image_set_stored_len(img, stored_len);
		if (!fu_firmware_add_image(firmware, FU_FIRMWARE(img), error))
			return FALSE;
	}

	/* reject images with no present region before IAP_UNLOCK erases BK */
	if (fu_firmware_get_images(firmware)->len == 0) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_FILE,
				    "no present firmware regions");
		return FALSE;
	}

	/* the parent version follows the KB region version */
	img_kb = fu_firmware_get_image_by_idx(firmware, 0, error);
	if (img_kb == NULL)
		return FALSE;
	fu_firmware_set_version_raw(firmware, fu_firmware_get_version_raw(img_kb));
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
	fu_firmware_add_image_gtype(firmware_class, FU_TYPE_BOW_HID_IMAGE);
	firmware_class->parse = fu_bow_hid_firmware_parse;
	fu_firmware_set_size_max(firmware_class, BOW_HID_MAX_SIZE);
	fu_firmware_set_images_max(firmware_class, BOW_HID_REGION_COUNT);
}
