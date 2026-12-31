/*
 * Copyright 2018 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include <inttypes.h>

#include "fu-bitmap-image.h"
#include "fu-uefi-bgrt.h"
#include "fu-uefi-common.h"

struct _FuUefiBgrt {
	GObject parent_instance;
	FuPathStore *pstore;
	guint32 xoffset;
	guint32 yoffset;
	guint32 width;
	guint32 height;
};

G_DEFINE_TYPE(FuUefiBgrt, fu_uefi_bgrt, G_TYPE_OBJECT)

gboolean
fu_uefi_bgrt_setup(FuUefiBgrt *self, GError **error)
{
	guint64 type = 0;
	guint64 version = 0;
	g_autofree gchar *bgrtdir = NULL;
	g_autoptr(FuBitmapImage) bmp_image = fu_bitmap_image_new();
	g_autoptr(GFile) file = NULL;

	g_return_val_if_fail(FU_IS_UEFI_BGRT(self), FALSE);

	bgrtdir = fu_path_store_build_filename(self->pstore,
					       error,
					       FU_PATH_KIND_SYSFSDIR_FW,
					       "acpi",
					       "bgrt",
					       NULL);
	if (bgrtdir == NULL)
		return FALSE;
	if (!g_file_test(bgrtdir, G_FILE_TEST_EXISTS)) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "BGRT is not supported");
		return FALSE;
	}
	if (!fu_uefi_read_file_as_uint64(bgrtdir, "type", &type, error))
		return FALSE;
	if (type != 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "BGRT type was %" PRIu64,
			    type);
		return FALSE;
	}
	if (!fu_uefi_read_file_as_uint64(bgrtdir, "version", &version, error))
		return FALSE;
	if (version != 1) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "BGRT version was %" PRIu64,
			    version);
		return FALSE;
	}

	/* load image */
	if (!fu_uefi_read_file_as_uint32(bgrtdir, "xoffset", &self->xoffset, error))
		return FALSE;
	if (!fu_uefi_read_file_as_uint32(bgrtdir, "yoffset", &self->yoffset, error))
		return FALSE;
	file = g_file_new_build_filename(bgrtdir, "image", NULL);
	if (!fu_firmware_parse_file(FU_FIRMWARE(bmp_image),
				    file,
				    FU_FIRMWARE_PARSE_FLAG_NONE,
				    error)) {
		g_prefix_error_literal(error, "BGRT image invalid: ");
		return FALSE;
	}
	self->width = fu_bitmap_image_get_width(bmp_image);
	self->height = fu_bitmap_image_get_height(bmp_image);

	/* success */
	return TRUE;
}

gboolean
fu_uefi_bgrt_get_supported(FuUefiBgrt *self)
{
	g_return_val_if_fail(FU_IS_UEFI_BGRT(self), FALSE);
	if (self->width == 0 || self->height == 0)
		return FALSE;
	return TRUE;
}

guint32
fu_uefi_bgrt_get_xoffset(FuUefiBgrt *self)
{
	g_return_val_if_fail(FU_IS_UEFI_BGRT(self), 0);
	return self->xoffset;
}

guint32
fu_uefi_bgrt_get_yoffset(FuUefiBgrt *self)
{
	g_return_val_if_fail(FU_IS_UEFI_BGRT(self), 0);
	return self->yoffset;
}

guint32
fu_uefi_bgrt_get_width(FuUefiBgrt *self)
{
	g_return_val_if_fail(FU_IS_UEFI_BGRT(self), 0);
	return self->width;
}

guint32
fu_uefi_bgrt_get_height(FuUefiBgrt *self)
{
	g_return_val_if_fail(FU_IS_UEFI_BGRT(self), 0);
	return self->height;
}

static void
fu_uefi_bgrt_finalize(GObject *object)
{
	FuUefiBgrt *self = FU_UEFI_BGRT(object);
	if (self->pstore != NULL)
		g_object_unref(self->pstore);
	G_OBJECT_CLASS(fu_uefi_bgrt_parent_class)->finalize(object);
}

static void
fu_uefi_bgrt_class_init(FuUefiBgrtClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS(klass);
	object_class->finalize = fu_uefi_bgrt_finalize;
}

static void
fu_uefi_bgrt_init(FuUefiBgrt *self)
{
}

FuUefiBgrt *
fu_uefi_bgrt_new(FuPathStore *pstore)
{
	FuUefiBgrt *self;

	g_return_val_if_fail(FU_IS_PATH_STORE(pstore), NULL);

	self = g_object_new(FU_TYPE_UEFI_BGRT, NULL);
	self->pstore = g_object_ref(pstore);
	return FU_UEFI_BGRT(self);
}
