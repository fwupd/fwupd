/*
 * Copyright 2027 Eugene Savelov <6831340+savelov@users.noreply.github.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-goodix-tls-firmware.h"

struct _FuGoodixTlsFirmware {
	FuFirmware parent_instance;
	GPtrArray *names; /* element-type utf-8 */
};

G_DEFINE_TYPE(FuGoodixTlsFirmware, fu_goodix_tls_firmware, FU_TYPE_FIRMWARE)

/* each image embeds one or more strings like `GF3268_RTSEC_APP_10037` */
#define FU_GOODIX_TLS_FIRMWARE_MARKER	   "_RTSEC_APP_"
#define FU_GOODIX_TLS_FIRMWARE_CHIP_LEN	   6 /* e.g. `GF3268` */
#define FU_GOODIX_TLS_FIRMWARE_VERSION_LEN 5 /* e.g. `10037` */

gboolean
fu_goodix_tls_firmware_has_name(FuGoodixTlsFirmware *self, const gchar *name)
{
	g_return_val_if_fail(FU_IS_GOODIX_TLS_FIRMWARE(self), FALSE);
	g_return_val_if_fail(name != NULL, FALSE);
	return g_ptr_array_find_with_equal_func(self->names, name, g_str_equal, NULL);
}

static void
fu_goodix_tls_firmware_export(FuFirmware *firmware,
			      FuFirmwareExportFlags flags,
			      FwupdJsonObject *json_object)
{
	FuGoodixTlsFirmware *self = FU_GOODIX_TLS_FIRMWARE(firmware);
	g_autoptr(FwupdJsonArray) json_array = fwupd_json_array_new();
	for (guint i = 0; i < self->names->len; i++)
		fwupd_json_array_add_string(json_array, g_ptr_array_index(self->names, i));
	fwupd_json_object_add_array(json_object, "names", json_array);
}

static gboolean
fu_goodix_tls_firmware_add_name(FuGoodixTlsFirmware *self,
				const guint8 *buf,
				gsize bufsz,
				gsize offset,
				GError **error)
{
	const gsize markersz = strlen(FU_GOODIX_TLS_FIRMWARE_MARKER);
	const gsize namesz = FU_GOODIX_TLS_FIRMWARE_CHIP_LEN + markersz - 1;
	guint64 version_raw = 0;
	g_autofree gchar *name = NULL;
	g_autofree gchar *version = NULL;

	if (offset < FU_GOODIX_TLS_FIRMWARE_CHIP_LEN ||
	    offset + markersz + FU_GOODIX_TLS_FIRMWARE_VERSION_LEN > bufsz) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_FILE,
				    "firmware name is truncated");
		return FALSE;
	}
	name = fu_memstrsafe(buf, bufsz, offset - FU_GOODIX_TLS_FIRMWARE_CHIP_LEN, namesz, error);
	if (name == NULL)
		return FALSE;
	version =
	    fu_memstrsafe(buf, bufsz, offset + markersz, FU_GOODIX_TLS_FIRMWARE_VERSION_LEN, error);
	if (version == NULL)
		return FALSE;
	if (!fu_strtoull(version, &version_raw, 1, 99999, FU_INTEGER_BASE_10, error))
		return FALSE;

	/* one image can support several sensors, but is always one version */
	if (self->names->len > 0 && version_raw != fu_firmware_get_version_raw(FU_FIRMWARE(self))) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_FILE,
			    "firmware has conflicting versions, got %s and %s",
			    fu_firmware_get_version(FU_FIRMWARE(self)),
			    version);
		return FALSE;
	}
	fu_firmware_set_version_raw(FU_FIRMWARE(self), version_raw);
	g_ptr_array_add(self->names, g_steal_pointer(&name));
	return TRUE;
}

static gboolean
fu_goodix_tls_firmware_parse(FuFirmware *firmware,
			     FuInputStream *stream,
			     FuFirmwareParseFlags flags,
			     GError **error)
{
	FuGoodixTlsFirmware *self = FU_GOODIX_TLS_FIRMWARE(firmware);
	const guint8 *buf;
	gsize bufsz = 0;
	gsize offset = 0;
	g_autoptr(GBytes) blob = NULL;

	blob = fu_input_stream_read_bytes(stream, 0x0, G_MAXSIZE, NULL, error);
	if (blob == NULL)
		return FALSE;
	buf = g_bytes_get_data(blob, &bufsz);
	while (offset < bufsz) {
		gsize pos = 0;
		if (!fu_memmem_safe(buf + offset,
				    bufsz - offset,
				    (const guint8 *)FU_GOODIX_TLS_FIRMWARE_MARKER,
				    strlen(FU_GOODIX_TLS_FIRMWARE_MARKER),
				    &pos,
				    NULL))
			break;
		if (!fu_goodix_tls_firmware_add_name(self, buf, bufsz, offset + pos, error))
			return FALSE;
		offset += pos + strlen(FU_GOODIX_TLS_FIRMWARE_MARKER);
	}
	if (self->names->len == 0) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_FILE,
				    "no firmware name found in image");
		return FALSE;
	}

	/* required for patches */
	fu_firmware_set_bytes(firmware, blob);

	/* success */
	return TRUE;
}

static GByteArray *
fu_goodix_tls_firmware_write(FuFirmware *firmware, GError **error)
{
	FuGoodixTlsFirmware *self = FU_GOODIX_TLS_FIRMWARE(firmware);
	g_autoptr(GByteArray) buf = g_byte_array_new();
	g_autoptr(GBytes) blob = NULL;

	/* parsed from an existing image */
	blob = fu_firmware_get_bytes(firmware, NULL);
	if (blob != NULL) {
		g_autoptr(GBytes) blob_patched = NULL;
		blob_patched = fu_firmware_get_bytes_with_patches(firmware, error);
		if (blob_patched == NULL)
			return NULL;
		fu_byte_array_append_bytes(buf, blob_patched);
		return g_steal_pointer(&buf);
	}

	/* built from JSON, so only the metadata is available */
	for (guint i = 0; i < self->names->len; i++) {
		const gchar *name = g_ptr_array_index(self->names, i);
		g_autofree gchar *str = g_strdup_printf("%s_%05" G_GUINT64_FORMAT,
							name,
							fu_firmware_get_version_raw(firmware));
		g_byte_array_append(buf, (const guint8 *)str, strlen(str) + 1);
	}
	return g_steal_pointer(&buf);
}

static gboolean
fu_goodix_tls_firmware_build(FuFirmware *firmware, FwupdJsonObject *json_object, GError **error)
{
	FuGoodixTlsFirmware *self = FU_GOODIX_TLS_FIRMWARE(firmware);
	g_autoptr(FwupdJsonArray) json_array = NULL;

	json_array = fwupd_json_object_get_array(json_object, "names", error);
	if (json_array == NULL)
		return FALSE;
	for (guint i = 0; i < fwupd_json_array_get_size(json_array); i++) {
		const gchar *name = fwupd_json_array_get_string(json_array, i, error);
		if (name == NULL)
			return FALSE;
		g_ptr_array_add(self->names, g_strdup(name));
	}

	/* success */
	return TRUE;
}

static gchar *
fu_goodix_tls_firmware_convert_version(FuFirmware *firmware, guint64 version_raw)
{
	return fu_version_from_uint32(version_raw, fu_firmware_get_version_format(firmware));
}

static void
fu_goodix_tls_firmware_init(FuGoodixTlsFirmware *self)
{
	self->names = g_ptr_array_new_with_free_func(g_free);
	fu_firmware_set_version_format(FU_FIRMWARE(self), FWUPD_VERSION_FORMAT_NUMBER);
}

static void
fu_goodix_tls_firmware_finalize(GObject *object)
{
	FuGoodixTlsFirmware *self = FU_GOODIX_TLS_FIRMWARE(object);
	g_ptr_array_unref(self->names);
	G_OBJECT_CLASS(fu_goodix_tls_firmware_parent_class)->finalize(object);
}

static void
fu_goodix_tls_firmware_class_init(FuGoodixTlsFirmwareClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS(klass);
	FuFirmwareClass *firmware_class = FU_FIRMWARE_CLASS(klass);
	object_class->finalize = fu_goodix_tls_firmware_finalize;
	firmware_class->parse = fu_goodix_tls_firmware_parse;
	firmware_class->write = fu_goodix_tls_firmware_write;
	firmware_class->build = fu_goodix_tls_firmware_build;
	firmware_class->export = fu_goodix_tls_firmware_export;
	firmware_class->convert_version = fu_goodix_tls_firmware_convert_version;
	fu_firmware_set_size_max(firmware_class, 1 * FU_MB);
}
