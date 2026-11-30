/*
 * Copyright 2021 Gaël PORTAY <gael.portay@collabora.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-genesys-common.h"
#include "fu-genesys-scaler-firmware.h"
#include "fu-genesys-struct.h"

/*
 * HP MST9U images end with signature, public key and FuStructGenesysScalerMtkHeader; the key and
 * the header are XORed with this string, starting from the first byte of the key
 */
#define FU_GENESYS_SCALER_FIRMWARE_MTK_XOR_KEY "mstar"

struct _FuGenesysScalerFirmware {
	FuFirmware parent_instance;
	FuGenesysPublicKey public_key;
};

G_DEFINE_TYPE(FuGenesysScalerFirmware, fu_genesys_scaler_firmware, FU_TYPE_FIRMWARE)

void
fu_genesys_scaler_firmware_xor_mstar(guint8 *buf, gsize bufsz)
{
	const gchar *key = FU_GENESYS_SCALER_FIRMWARE_MTK_XOR_KEY;
	const gsize keysz = strlen(FU_GENESYS_SCALER_FIRMWARE_MTK_XOR_KEY);
	for (gsize i = 0; i < bufsz; i++)
		buf[i] ^= (guint8)key[i % keysz];
}

/* payload | signature | public-key ^ "mstar" | FuStructGenesysScalerMtkHeader ^ "mstar" */
static gboolean
fu_genesys_scaler_firmware_parse_mtk(FuGenesysScalerFirmware *self,
				     FuInputStream *stream,
				     gsize streamsz,
				     gboolean *found,
				     GError **error)
{
	gsize trailersz = sizeof(self->public_key) + FU_STRUCT_GENESYS_SCALER_MTK_HEADER_SIZE;
	guint8 trailer[sizeof(FuGenesysPublicKey) + FU_STRUCT_GENESYS_SCALER_MTK_HEADER_SIZE] = {0};
	g_autoptr(FuFirmware) firmware_mtk = NULL;
	g_autoptr(FuFirmware) firmware_payload = NULL;
	g_autoptr(GBytes) blob_mtk = NULL;
	g_autoptr(GBytes) blob_payload = NULL;

	*found = FALSE;
	if (streamsz < trailersz)
		return TRUE;
	if (!fu_input_stream_read_safe(stream,
				       trailer,
				       sizeof(trailer),
				       0x0,		     /* dst */
				       streamsz - trailersz, /* src */
				       trailersz,
				       error))
		return FALSE;
	fu_genesys_scaler_firmware_xor_mstar(trailer, sizeof(trailer));
	if (!fu_struct_genesys_scaler_mtk_header_validate(trailer,
							  sizeof(trailer),
							  sizeof(self->public_key),
							  NULL))
		return TRUE;
	*found = TRUE;

	memcpy(&self->public_key, trailer, sizeof(self->public_key)); /* nocheck:blocked */
	if (memcmp(self->public_key.N, "N = ", 4) != 0 ||
	    memcmp(self->public_key.E, "E = ", 4) != 0) {
		g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_INTERNAL, "invalid public-key");
		return FALSE;
	}

	/* kept as written in the image, still XORed */
	blob_mtk = fu_input_stream_read_bytes(stream,
					      streamsz - FU_STRUCT_GENESYS_SCALER_MTK_HEADER_SIZE,
					      FU_STRUCT_GENESYS_SCALER_MTK_HEADER_SIZE,
					      NULL,
					      error);
	if (blob_mtk == NULL)
		return FALSE;
	firmware_mtk = fu_firmware_new_from_bytes(blob_mtk);
	fu_firmware_set_id(firmware_mtk, FU_GENESYS_SCALER_FIRMWARE_ID_MTK);
	if (!fu_firmware_add_image(FU_FIRMWARE(self), firmware_mtk, error))
		return FALSE;

	/* the flash keeps signature and XORed key, but not the header */
	blob_payload =
	    fu_input_stream_read_bytes(stream,
				       0x0,
				       streamsz - FU_STRUCT_GENESYS_SCALER_MTK_HEADER_SIZE,
				       NULL,
				       error);
	if (blob_payload == NULL)
		return FALSE;
	firmware_payload = fu_firmware_new_from_bytes(blob_payload);
	fu_firmware_set_id(firmware_payload, FU_FIRMWARE_ID_PAYLOAD);
	return fu_firmware_add_image(FU_FIRMWARE(self), firmware_payload, error);
}

/* payload | public-key */
static gboolean
fu_genesys_scaler_firmware_parse_appended_key(FuGenesysScalerFirmware *self,
					      FuInputStream *stream,
					      gsize streamsz,
					      FuFirmwareParseFlags flags,
					      GError **error)
{
	g_autoptr(FuFirmware) firmware_payload = fu_firmware_new();
	g_autoptr(FuInputStream) stream_payload = NULL;

	if (!fu_input_stream_read_safe(stream,
				       (guint8 *)&self->public_key,
				       sizeof(self->public_key),
				       0,				    /* dst */
				       streamsz - sizeof(self->public_key), /* src */
				       sizeof(self->public_key),
				       error))
		return FALSE;
	fu_dump_raw(G_LOG_DOMAIN,
		    "PublicKey",
		    (const guint8 *)&self->public_key,
		    sizeof(self->public_key));
	if (memcmp(self->public_key.N, "N = ", 4) != 0 ||
	    memcmp(self->public_key.E, "E = ", 4) != 0) {
		g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_INTERNAL, "invalid public-key");
		return FALSE;
	}

	/* set payload */
	stream_payload =
	    fu_partial_input_stream_new(stream, 0, streamsz - sizeof(self->public_key), error);
	if (stream_payload == NULL)
		return FALSE;
	if (!fu_firmware_parse_stream(firmware_payload, stream_payload, 0x0, flags, error))
		return FALSE;
	fu_firmware_set_id(firmware_payload, FU_FIRMWARE_ID_PAYLOAD);
	return fu_firmware_add_image(FU_FIRMWARE(self), firmware_payload, error);
}

static gboolean
fu_genesys_scaler_firmware_parse(FuFirmware *firmware,
				 FuInputStream *stream,
				 FuFirmwareParseFlags flags,
				 GError **error)
{
	FuGenesysScalerFirmware *self = FU_GENESYS_SCALER_FIRMWARE(firmware);
	gboolean found_mtk = FALSE;
	gsize streamsz = 0;
	g_autoptr(FuFirmware) firmware_public_key = NULL;
	g_autoptr(GBytes) blob_public_key = NULL;

	if (!fu_input_stream_size(stream, &streamsz, error))
		return FALSE;
	if (streamsz < sizeof(self->public_key)) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "image is too small");
		return FALSE;
	}
	if (!fu_genesys_scaler_firmware_parse_mtk(self, stream, streamsz, &found_mtk, error))
		return FALSE;
	if (!found_mtk &&
	    !fu_genesys_scaler_firmware_parse_appended_key(self, stream, streamsz, flags, error))
		return FALSE;

	/* set public-key */
	blob_public_key = g_bytes_new(&self->public_key, sizeof(self->public_key));
	firmware_public_key = fu_firmware_new_from_bytes(blob_public_key);
	fu_firmware_set_id(firmware_public_key, FU_FIRMWARE_ID_SIGNATURE);
	if (!fu_firmware_add_image(firmware, firmware_public_key, error))
		return FALSE;

	/* success */
	return TRUE;
}

static void
fu_genesys_scaler_firmware_export(FuFirmware *firmware,
				  FuFirmwareExportFlags flags,
				  FwupdJsonObject *json_object)
{
	FuGenesysScalerFirmware *self = FU_GENESYS_SCALER_FIRMWARE(firmware);
	gchar N[0x200 + 1] = {'\0'};
	gchar E[0x006 + 1] = {'\0'};

	memcpy(N, self->public_key.N + 4, sizeof(N) - 1); /* nocheck:blocked */
	fwupd_json_object_add_string(json_object, "N", N);

	memcpy(E, self->public_key.E + 4, sizeof(E) - 1); /* nocheck:blocked */
	fwupd_json_object_add_string(json_object, "E", E);
}

static gboolean
fu_genesys_scaler_firmware_build(FuFirmware *firmware, FwupdJsonObject *json_object, GError **error)
{
	FuGenesysScalerFirmware *self = FU_GENESYS_SCALER_FIRMWARE(firmware);
	const gchar *tmp;

	/* optional properties */
	if (!fwupd_json_object_get_string_optional(json_object, "N", &tmp, error))
		return FALSE;
	if (tmp != NULL) {
		if (!fu_memcpy_safe((guint8 *)&self->public_key.N,
				    sizeof(self->public_key.N),
				    0x0, /* dst */
				    (const guint8 *)tmp,
				    strlen(tmp),
				    0x0, /* src */
				    strlen(tmp),
				    error))
			return FALSE;
	}

	if (!fwupd_json_object_get_string_optional(json_object, "E", &tmp, error))
		return FALSE;
	if (tmp != NULL) {
		if (!fu_memcpy_safe((guint8 *)&self->public_key.E,
				    sizeof(self->public_key.E),
				    0x0, /* dst */
				    (const guint8 *)tmp,
				    strlen(tmp),
				    0x0, /* src */
				    strlen(tmp),
				    error))
			return FALSE;
	}

	/* success */
	return TRUE;
}

static GByteArray *
fu_genesys_scaler_firmware_write(FuFirmware *firmware, GError **error)
{
	FuGenesysScalerFirmware *self = FU_GENESYS_SCALER_FIRMWARE(firmware);
	g_autoptr(GByteArray) buf = g_byte_array_new();
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GBytes) blob_mtk = NULL;

	/* the payload of an HP image already ends with the XORed public-key */
	blob_mtk =
	    fu_firmware_get_image_by_id_bytes(firmware, FU_GENESYS_SCALER_FIRMWARE_ID_MTK, NULL);
	if (blob_mtk != NULL) {
		blob = fu_firmware_get_image_by_id_bytes(firmware, FU_FIRMWARE_ID_PAYLOAD, error);
		if (blob == NULL)
			return NULL;
		fu_byte_array_append_bytes(buf, blob);
		fu_byte_array_append_bytes(buf, blob_mtk);
		return g_steal_pointer(&buf);
	}

	/* payload */
	blob = fu_firmware_get_bytes(firmware, error);
	if (blob == NULL)
		return NULL;
	fu_byte_array_append_bytes(buf, blob);

	/* public-key */
	g_byte_array_append(buf, (const guint8 *)&self->public_key, sizeof(self->public_key));

	/* success */
	return g_steal_pointer(&buf);
}

static void
fu_genesys_scaler_firmware_init(FuGenesysScalerFirmware *self)
{
}

static void
fu_genesys_scaler_firmware_class_init(FuGenesysScalerFirmwareClass *klass)
{
	FuFirmwareClass *firmware_class = FU_FIRMWARE_CLASS(klass);
	fu_firmware_add_image_gtype(firmware_class, FU_TYPE_FIRMWARE);
	firmware_class->parse = fu_genesys_scaler_firmware_parse;
	firmware_class->export = fu_genesys_scaler_firmware_export;
	firmware_class->build = fu_genesys_scaler_firmware_build;
	firmware_class->write = fu_genesys_scaler_firmware_write;
	fu_firmware_set_size_max(firmware_class, 16 * FU_MB);
}
