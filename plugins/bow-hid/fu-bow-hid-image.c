/*
 * Copyright 2026 B.O.W
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-bow-hid-image.h"

struct _FuBowHidImage {
	FuFirmware parent_instance;
	guint32 plain_len;
	guint32 stored_len;
	guint32 offset;
};

G_DEFINE_TYPE(FuBowHidImage, fu_bow_hid_image, FU_TYPE_FIRMWARE)

static void
fu_bow_hid_image_export(FuFirmware *firmware,
			FuFirmwareExportFlags flags,
			FwupdJsonObject *json_object)
{
	FuBowHidImage *self = FU_BOW_HID_IMAGE(firmware);
	fwupd_json_object_add_integer(json_object, "offset", self->offset);
	fwupd_json_object_add_integer(json_object, "plain_len", self->plain_len);
	fwupd_json_object_add_integer(json_object, "stored_len", self->stored_len);
}

guint32
fu_bow_hid_image_get_offset(FuBowHidImage *self)
{
	g_return_val_if_fail(FU_IS_BOW_HID_IMAGE(self), 0);
	return self->offset;
}

guint32
fu_bow_hid_image_get_plain_len(FuBowHidImage *self)
{
	g_return_val_if_fail(FU_IS_BOW_HID_IMAGE(self), 0);
	return self->plain_len;
}

guint32
fu_bow_hid_image_get_stored_len(FuBowHidImage *self)
{
	g_return_val_if_fail(FU_IS_BOW_HID_IMAGE(self), 0);
	return self->stored_len;
}

void
fu_bow_hid_image_set_offset(FuBowHidImage *self, guint32 offset)
{
	g_return_if_fail(FU_IS_BOW_HID_IMAGE(self));
	self->offset = offset;
}

void
fu_bow_hid_image_set_plain_len(FuBowHidImage *self, guint32 plain_len)
{
	g_return_if_fail(FU_IS_BOW_HID_IMAGE(self));
	self->plain_len = plain_len;
}

void
fu_bow_hid_image_set_stored_len(FuBowHidImage *self, guint32 stored_len)
{
	g_return_if_fail(FU_IS_BOW_HID_IMAGE(self));
	self->stored_len = stored_len;
}

static void
fu_bow_hid_image_init(FuBowHidImage *self)
{
	fu_firmware_set_version_format(FU_FIRMWARE(self), FWUPD_VERSION_FORMAT_BCD);
}

static void
fu_bow_hid_image_class_init(FuBowHidImageClass *klass)
{
	FuFirmwareClass *firmware_class = FU_FIRMWARE_CLASS(klass);
	firmware_class->export = fu_bow_hid_image_export;
}

FuBowHidImage *
fu_bow_hid_image_new(void)
{
	return g_object_new(FU_TYPE_BOW_HID_IMAGE, NULL);
}
