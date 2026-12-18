/*
 * Copyright 2026 Ruvim Piholyuk <ruvim.piholyuk@paradetech.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-parade-tp-image.h"

struct _FuParadeTpImage {
	FuFirmware parent_instance;
	guint16 ttpid;
	FuParadeTpImageType image_type;
	guint8 image_options;
};

G_DEFINE_TYPE(FuParadeTpImage, fu_parade_tp_image, FU_TYPE_FIRMWARE)

static void
fu_parade_tp_image_export(FuFirmware *firmware,
			  FuFirmwareExportFlags flags,
			  FwupdJsonObject *json_object)
{
	FuParadeTpImage *self = FU_PARADE_TP_IMAGE(firmware);
	const gchar *image_type_str = fu_parade_tp_image_type_to_string(self->image_type);
	g_autofree gchar *ttpid_str = g_strdup_printf("0x%04x", self->ttpid);

	fwupd_json_object_add_string(json_object, "ttpid", ttpid_str);
	if (image_type_str != NULL)
		fwupd_json_object_add_string(json_object, "image_type", image_type_str);
	if (self->image_options != 0)
		fwupd_json_object_add_integer(json_object, "image_options", self->image_options);
}

static gboolean
fu_parade_tp_image_build(FuFirmware *firmware, FwupdJsonObject *json_object, GError **error)
{
	FuParadeTpImage *self = FU_PARADE_TP_IMAGE(firmware);
	const gchar *tmp = NULL;
	gint64 tmp64 = 0;

	if (!fwupd_json_object_get_integer(json_object, "ttpid", &tmp64, error))
		return FALSE;
	if (tmp64 < 0 || tmp64 > G_MAXUINT16) {
		g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA, "invalid ttpid");
		return FALSE;
	}
	self->ttpid = (guint16)tmp64;

	if (!fwupd_json_object_get_string_optional(json_object, "image_type", &tmp, error))
		return FALSE;
	if (tmp != NULL) {
		self->image_type = fu_parade_tp_image_type_from_string(tmp);
		if (fu_parade_tp_image_type_to_string(self->image_type) == NULL) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "invalid image_type %s",
				    tmp);
			return FALSE;
		}
	}

	if (!fwupd_json_object_get_integer_with_default(json_object,
							"image_options",
							&tmp64,
							0x0,
							error))
		return FALSE;
	if (tmp64 < 0 || tmp64 > G_MAXUINT8) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "invalid image_options");
		return FALSE;
	}
	self->image_options = (guint8)tmp64;
	return TRUE;
}

guint16
fu_parade_tp_image_get_ttpid(FuParadeTpImage *self)
{
	g_return_val_if_fail(FU_IS_PARADE_TP_IMAGE(self), 0x0);
	return self->ttpid;
}

void
fu_parade_tp_image_set_ttpid(FuParadeTpImage *self, guint16 ttpid)
{
	g_return_if_fail(FU_IS_PARADE_TP_IMAGE(self));
	self->ttpid = ttpid;
}

FuParadeTpImageType
fu_parade_tp_image_get_image_type(FuParadeTpImage *self)
{
	g_return_val_if_fail(FU_IS_PARADE_TP_IMAGE(self), 0x0);
	return self->image_type;
}

void
fu_parade_tp_image_set_image_type(FuParadeTpImage *self, FuParadeTpImageType image_type)
{
	g_return_if_fail(FU_IS_PARADE_TP_IMAGE(self));
	self->image_type = image_type;
}

guint8
fu_parade_tp_image_get_image_options(FuParadeTpImage *self)
{
	g_return_val_if_fail(FU_IS_PARADE_TP_IMAGE(self), 0x0);
	return self->image_options;
}

void
fu_parade_tp_image_set_image_options(FuParadeTpImage *self, guint8 image_options)
{
	g_return_if_fail(FU_IS_PARADE_TP_IMAGE(self));
	self->image_options = image_options;
}

static void
fu_parade_tp_image_init(FuParadeTpImage *self)
{
}

static void
fu_parade_tp_image_class_init(FuParadeTpImageClass *klass)
{
	FuFirmwareClass *firmware_class = FU_FIRMWARE_CLASS(klass);
	firmware_class->export = fu_parade_tp_image_export;
	firmware_class->build = fu_parade_tp_image_build;
}

FuFirmware *
fu_parade_tp_image_new(void)
{
	return FU_FIRMWARE(g_object_new(FU_TYPE_PARADE_TP_IMAGE, NULL));
}
