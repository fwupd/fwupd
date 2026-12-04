/*
 * Copyright 2023 GN Audio A/S
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include <fwupdplugin.h>

#include "fu-jabra-gnp-common.h"
#include "fu-jabra-gnp-image.h"

struct _FuJabraGnpImage {
	FuFirmware parent_instance;
	guint32 crc32;
};

G_DEFINE_TYPE(FuJabraGnpImage, fu_jabra_gnp_image, FU_TYPE_FIRMWARE)

static void
fu_jabra_gnp_image_export(FuFirmware *firmware,
			  FuFirmwareExportFlags flags,
			  FwupdJsonObject *json_object)
{
	FuJabraGnpImage *self = FU_JABRA_GNP_IMAGE(firmware);
	if (self->crc32 != 0)
		fwupd_json_object_add_integer(json_object, "crc32", self->crc32);
}

gboolean
fu_jabra_gnp_image_parse(FuJabraGnpImage *self,
			 XbNode *n,
			 FuFirmware *firmware_archive,
			 GError **error,
			 guint8 fwu_protocol)
{
	const gchar *crc_str = NULL;
	const gchar *content;
	const gchar *language;
	const gchar *name;
	const gchar *part_str = NULL;
	const gchar *version;
	guint64 crc_expected = 0;
	guint64 partition = 0;
	g_autoptr(FuFirmware) img_archive = NULL;
	g_autoptr(GBytes) blob = NULL;

	content = xb_node_query_text(n, "content", error);
	if (content == NULL) {
		fwupd_error_convert(error);
		return FALSE;
	}
	fu_firmware_set_id(FU_FIRMWARE(self), content);

	if (fwu_protocol != FU_JABRA_GNP_PROTOCOL_SPLIT_OTA ||
	    (g_strcmp0(content, "firmware") != 0)) {
		/* only match on US English */
		language = xb_node_query_text(n, "language", error);
		if (language == NULL) {
			fwupd_error_convert(error);
			return FALSE;
		}
		if (g_strcmp0(language, "English") != 0) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "language was not 'English', got '%s'",
				    language);
			return FALSE;
		}
	}

	/* get the CRC */
	crc_str = xb_node_query_text(n, "crc", error);
	if (crc_str != NULL) {
		if (!fu_strtoull(crc_str,
				 &crc_expected,
				 0x0,
				 0xFFFFFFFF,
				 FU_INTEGER_BASE_AUTO,
				 error)) {
			g_prefix_error(error, "cannot parse crc of %s: ", crc_str);
			return FALSE;
		}
	} else {
		/* crc entry may not exist in the file */
		g_clear_error(error);
	}

	/* get the partition number */
	part_str = xb_node_query_text(n, "partition", NULL);
	if (part_str == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "partition missing");
		return FALSE;
	}
	if (!fu_strtoull(part_str, &partition, 0x0, 0xFFFFFFFF, FU_INTEGER_BASE_AUTO, error)) {
		g_prefix_error(error, "cannot parse partition of %s: ", part_str);
		return FALSE;
	}
	fu_firmware_set_idx(FU_FIRMWARE(self), partition);

	/* get the version number */
	version = xb_node_query_text(n, "version", NULL);
	if (version == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "version missing");
		return FALSE;
	}
	fu_firmware_set_version(FU_FIRMWARE(self), version);

	/* get the file pointed to by 'name' */
	name = xb_node_get_attr(n, "name");
	if (name == NULL) {
		g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA, "name missing");
		return FALSE;
	}
	fu_firmware_set_filename(FU_FIRMWARE(self), name);
	img_archive = fu_firmware_get_image_by_id(firmware_archive, name, error);
	if (img_archive == NULL)
		return FALSE;
	blob = fu_firmware_get_bytes(img_archive, error);
	if (blob == NULL)
		return FALSE;

	/* verify the CRC */
	self->crc32 = fu_jabra_gnp_calculate_crc(blob);
	if (crc_str != NULL && self->crc32 != (guint32)crc_expected) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "checksum invalid, got 0x%x, expected 0x%x",
			    (guint)self->crc32,
			    (guint)crc_expected);
		return FALSE;
	}

	/* success */
	fu_firmware_set_bytes(FU_FIRMWARE(self), blob);
	return TRUE;
}

guint32
fu_jabra_gnp_image_get_crc32(FuJabraGnpImage *self)
{
	g_return_val_if_fail(FU_IS_JABRA_GNP_IMAGE(self), G_MAXUINT32);
	return self->crc32;
}

static void
fu_jabra_gnp_image_init(FuJabraGnpImage *self)
{
	fu_firmware_add_flag(FU_FIRMWARE(self), FU_FIRMWARE_FLAG_HAS_CHECKSUM);
	fu_firmware_add_flag(FU_FIRMWARE(self), FU_FIRMWARE_FLAG_NO_AUTO_DETECTION);
}

static void
fu_jabra_gnp_image_class_init(FuJabraGnpImageClass *klass)
{
	FuFirmwareClass *firmware_class = FU_FIRMWARE_CLASS(klass);
	firmware_class->export = fu_jabra_gnp_image_export;
}

FuJabraGnpImage *
fu_jabra_gnp_image_new(void)
{
	return FU_JABRA_GNP_IMAGE(g_object_new(FU_TYPE_JABRA_GNP_IMAGE, NULL));
}
