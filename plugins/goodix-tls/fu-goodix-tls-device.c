/*
 * Copyright 2027 Eugene Savelov <savelov@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * nocheck:magic-inlines=90 -- the key and hash are binary constants
 */

#include "config.h"

#ifdef HAVE_GNUTLS
#include <gnutls/crypto.h>
#endif

#include "fu-goodix-tls-device.h"
#include "fu-goodix-tls-firmware.h"
#include "fu-goodix-tls-struct.h"

struct _FuGoodixTlsDevice {
	FuUsbDevice parent_instance;
	gchar *firmware_name;
	gboolean firmware_valid;
};

G_DEFINE_TYPE(FuGoodixTlsDevice, fu_goodix_tls_device, FU_TYPE_USB_DEVICE)

#define FU_GOODIX_TLS_DEVICE_EP_OUT    0x01
#define FU_GOODIX_TLS_DEVICE_EP_IN     0x82
#define FU_GOODIX_TLS_DEVICE_INTERFACE 0

#define FU_GOODIX_TLS_DEVICE_TIMEOUT	   5000 /* ms */
#define FU_GOODIX_TLS_DEVICE_TIMEOUT_NOP   500	/* ms */
#define FU_GOODIX_TLS_DEVICE_TIMEOUT_DRAIN 100	/* ms */
#define FU_GOODIX_TLS_DEVICE_ERASE_DELAY   1000 /* ms */
#define FU_GOODIX_TLS_DEVICE_DRAIN_MAX	   100
#define FU_GOODIX_TLS_DEVICE_REPLUG_DELAY  20000 /* ms */

#define FU_GOODIX_TLS_DEVICE_PACKET_SIZE 64
#define FU_GOODIX_TLS_DEVICE_BLOCK_SIZE	 256
#define FU_GOODIX_TLS_DEVICE_RX_SIZE	 512

#define FU_GOODIX_TLS_DEVICE_CHECKSUM_SEED 0xAA
#define FU_GOODIX_TLS_DEVICE_ACK_OK	   0x01
#define FU_GOODIX_TLS_DEVICE_PSK_SIZE	   32

#define FU_GOODIX_TLS_DEVICE_BOOTLOADER_NAME "MILAN_RTSEC_IAP"

/*
 * The sensor checks the image using a HMAC derived from its pre-shared key. The key cannot be read
 * back, so like all the existing free software the well-known key of 32 zero bytes is used.
 *
 * The sensor only accepts a wrapped key, and these constants are the same for all sensors. The
 * first half of the wrapping key is used for AES, and all of it is used for the HMAC.
 */
#ifdef HAVE_GNUTLS
static const guint8 fu_goodix_tls_device_iv[] = {0xEC,
						 0x35,
						 0xAE,
						 0x3A,
						 0xBB,
						 0x45,
						 0xED,
						 0x3F,
						 0x12,
						 0xC4,
						 0x75,
						 0x1F,
						 0x1E,
						 0x5C,
						 0x2C,
						 0xC0}; /* nocheck:magic */

static const guint8 fu_goodix_tls_device_key[] = {
    0xB7, 0xE7, 0xF2, 0x34, 0xC4, 0xE9, 0x8B, 0x9E, 0xEF, 0x95, 0xBF,
    0xE6, 0x65, 0xBA, 0xCA, 0xD2, 0xB8, 0x0A, 0x0A, 0x33, 0xED, 0x2D,
    0xDE, 0x8A, 0x98, 0xBE, 0x21, 0xF0, 0x29, 0x42, 0xAD, 0x7F}; /* nocheck:magic */
#endif

/* what the sensor reports as the hash of the all-zero key */
static const guint8 fu_goodix_tls_device_psk_hash[] = {
    0x81, 0xB8, 0xFF, 0x49, 0x06, 0x12, 0x02, 0x2A, 0x12, 0x1A, 0x94,
    0x49, 0xEE, 0x3A, 0xAD, 0x27, 0x92, 0xF3, 0x2B, 0x9F, 0x31, 0x41,
    0x18, 0x2C, 0xD0, 0x10, 0x19, 0x94, 0x5E, 0xE5, 0x03, 0x61}; /* nocheck:magic */

static void
fu_goodix_tls_device_to_string(FuDevice *device, guint idt, GString *str)
{
	FuGoodixTlsDevice *self = FU_GOODIX_TLS_DEVICE(device);
	fwupd_codec_string_append(str, idt, "FirmwareName", self->firmware_name);
	fwupd_codec_string_append_bool(str, idt, "FirmwareValid", self->firmware_valid);
}

static gboolean
fu_goodix_tls_device_send(FuGoodixTlsDevice *self,
			  FuGoodixTlsCmd cmd,
			  GByteArray *payload,
			  GError **error)
{
	guint8 checksum;
	g_autoptr(FuStructGoodixTlsMsg) st_msg = fu_struct_goodix_tls_msg_new();
	g_autoptr(FuStructGoodixTlsPack) st_pack = fu_struct_goodix_tls_pack_new();
	g_autoptr(GPtrArray) chunks = NULL;

	/* message */
	fu_struct_goodix_tls_msg_set_cmd(st_msg, cmd);
	fu_struct_goodix_tls_msg_set_length(st_msg, payload->len + 1);
	g_byte_array_append(st_msg->buf, payload->data, payload->len);
	checksum =
	    FU_GOODIX_TLS_DEVICE_CHECKSUM_SEED - fu_sum8(st_msg->buf->data, st_msg->buf->len);
	fu_byte_array_append_uint8(st_msg->buf, checksum);

	/* wrap it, and pad to the packet size */
	fu_struct_goodix_tls_pack_set_length(st_pack, st_msg->buf->len);
	fu_struct_goodix_tls_pack_set_checksum(
	    st_pack,
	    fu_sum8(st_pack->buf->data, FU_STRUCT_GOODIX_TLS_PACK_OFFSET_CHECKSUM));
	g_byte_array_append(st_pack->buf, st_msg->buf->data, st_msg->buf->len);
	fu_byte_array_align_up(st_pack->buf, FU_FIRMWARE_ALIGNMENT_64, 0x0);

	/* each packet has to be its own transfer */
	chunks = fu_chunk_array_mutable_new(st_pack->buf->data,
					    st_pack->buf->len,
					    FU_CHUNK_ADDR_OFFSET_NONE,
					    FU_CHUNK_PAGESZ_NONE,
					    FU_GOODIX_TLS_DEVICE_PACKET_SIZE,
					    error);
	if (chunks == NULL)
		return FALSE;
	for (guint i = 0; i < chunks->len; i++) {
		FuChunk *chk = g_ptr_array_index(chunks, i);
		gsize actual_len = 0;
		if (!fu_usb_device_bulk_transfer(FU_USB_DEVICE(self),
						 FU_GOODIX_TLS_DEVICE_EP_OUT,
						 fu_chunk_get_data_out(chk),
						 fu_chunk_get_data_sz(chk),
						 &actual_len,
						 FU_GOODIX_TLS_DEVICE_TIMEOUT,
						 error)) {
			g_prefix_error(error,
				       "failed to send %s: ",
				       fu_goodix_tls_cmd_to_string(cmd));
			return FALSE;
		}
		if (actual_len != fu_chunk_get_data_sz(chk)) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_WRITE,
				    "only sent 0x%zx of 0x%zx bytes",
				    actual_len,
				    fu_chunk_get_data_sz(chk));
			return FALSE;
		}
	}

	/* success */
	return TRUE;
}

static gboolean
fu_goodix_tls_device_recv_append(FuGoodixTlsDevice *self,
				 GByteArray *buf,
				 guint timeout,
				 GError **error)
{
	gsize actual_len = 0;
	guint8 tmp[FU_GOODIX_TLS_DEVICE_RX_SIZE] = {0};

	if (!fu_usb_device_bulk_transfer(FU_USB_DEVICE(self),
					 FU_GOODIX_TLS_DEVICE_EP_IN,
					 tmp,
					 sizeof(tmp),
					 &actual_len,
					 timeout,
					 error))
		return FALSE;
	if (actual_len == 0) {
		g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_READ, "no data received");
		return FALSE;
	}
	g_byte_array_append(buf, tmp, actual_len);
	return TRUE;
}

/* returns the message payload */
static GByteArray *
fu_goodix_tls_device_recv(FuGoodixTlsDevice *self,
			  FuGoodixTlsCmd cmd,
			  guint timeout,
			  GError **error)
{
	gsize msgsz;
	gsize payloadsz;
	guint8 checksum;
	g_autoptr(FuStructGoodixTlsMsg) st_msg = NULL;
	g_autoptr(FuStructGoodixTlsPack) st_pack = NULL;
	g_autoptr(GByteArray) buf = g_byte_array_new();
	g_autoptr(GByteArray) payload = g_byte_array_new();

	/* the header says how much more to read */
	while (buf->len < FU_STRUCT_GOODIX_TLS_PACK_SIZE) {
		if (!fu_goodix_tls_device_recv_append(self, buf, timeout, error))
			return NULL;
	}
	st_pack = fu_struct_goodix_tls_pack_parse(buf->data, buf->len, 0x0, error);
	if (st_pack == NULL)
		return NULL;
	checksum = fu_sum8(buf->data, FU_STRUCT_GOODIX_TLS_PACK_OFFSET_CHECKSUM);
	if (fu_struct_goodix_tls_pack_get_checksum(st_pack) != checksum) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "invalid header checksum, got 0x%02x and expected 0x%02x",
			    fu_struct_goodix_tls_pack_get_checksum(st_pack),
			    checksum);
		return NULL;
	}
	msgsz = fu_struct_goodix_tls_pack_get_length(st_pack);
	while (buf->len < FU_STRUCT_GOODIX_TLS_PACK_SIZE + msgsz) {
		if (!fu_goodix_tls_device_recv_append(self, buf, timeout, error))
			return NULL;
	}

	/* message */
	st_msg = fu_struct_goodix_tls_msg_parse(buf->data,
						buf->len,
						FU_STRUCT_GOODIX_TLS_PACK_SIZE,
						error);
	if (st_msg == NULL)
		return NULL;
	payloadsz = fu_struct_goodix_tls_msg_get_length(st_msg);
	if (payloadsz < 1 || FU_STRUCT_GOODIX_TLS_MSG_SIZE + payloadsz > msgsz) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "invalid message length 0x%zx",
			    payloadsz);
		return NULL;
	}
	payloadsz -= 1;
	checksum =
	    FU_GOODIX_TLS_DEVICE_CHECKSUM_SEED - fu_sum8(buf->data + FU_STRUCT_GOODIX_TLS_PACK_SIZE,
							 FU_STRUCT_GOODIX_TLS_MSG_SIZE + payloadsz);
	if (buf->data[FU_STRUCT_GOODIX_TLS_PACK_SIZE + FU_STRUCT_GOODIX_TLS_MSG_SIZE + payloadsz] !=
	    checksum) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "invalid message checksum");
		return NULL;
	}
	if (fu_struct_goodix_tls_msg_get_cmd(st_msg) != cmd) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "got message 0x%02x, expected %s",
			    fu_struct_goodix_tls_msg_get_cmd(st_msg),
			    fu_goodix_tls_cmd_to_string(cmd));
		return NULL;
	}

	/* success */
	if (!fu_byte_array_append_safe(payload,
				       buf->data,
				       buf->len,
				       FU_STRUCT_GOODIX_TLS_PACK_SIZE +
					   FU_STRUCT_GOODIX_TLS_MSG_SIZE,
				       payloadsz,
				       error))
		return NULL;
	return g_steal_pointer(&payload);
}

/* send a command, and wait for it to be acknowledged */
static gboolean
fu_goodix_tls_device_cmd(FuGoodixTlsDevice *self,
			 FuGoodixTlsCmd cmd,
			 GByteArray *payload,
			 guint timeout,
			 GError **error)
{
	g_autoptr(FuStructGoodixTlsAck) st_ack = NULL;
	g_autoptr(GByteArray) buf = NULL;

	if (!fu_goodix_tls_device_send(self, cmd, payload, error))
		return FALSE;
	buf = fu_goodix_tls_device_recv(self, FU_GOODIX_TLS_CMD_ACK, timeout, error);
	if (buf == NULL) {
		g_prefix_error(error, "no ACK for %s: ", fu_goodix_tls_cmd_to_string(cmd));
		return FALSE;
	}
	st_ack = fu_struct_goodix_tls_ack_parse(buf->data, buf->len, 0x0, error);
	if (st_ack == NULL)
		return FALSE;
	if (fu_struct_goodix_tls_ack_get_cmd(st_ack) != cmd ||
	    (fu_struct_goodix_tls_ack_get_flags(st_ack) & FU_GOODIX_TLS_DEVICE_ACK_OK) == 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "invalid ACK for %s",
			    fu_goodix_tls_cmd_to_string(cmd));
		return FALSE;
	}

	/* success */
	return TRUE;
}

/* send a command that also has a reply */
static GByteArray *
fu_goodix_tls_device_cmd_reply(FuGoodixTlsDevice *self,
			       FuGoodixTlsCmd cmd,
			       GByteArray *payload,
			       GError **error)
{
	g_autoptr(GByteArray) buf = NULL;

	if (!fu_goodix_tls_device_cmd(self, cmd, payload, FU_GOODIX_TLS_DEVICE_TIMEOUT, error))
		return NULL;
	buf = fu_goodix_tls_device_recv(self, cmd, FU_GOODIX_TLS_DEVICE_TIMEOUT, error);
	if (buf == NULL) {
		g_prefix_error(error, "no reply to %s: ", fu_goodix_tls_cmd_to_string(cmd));
		return NULL;
	}
	return g_steal_pointer(&buf);
}

/* send a command where the reply starts with a status byte */
static gboolean
fu_goodix_tls_device_cmd_status(FuGoodixTlsDevice *self,
				FuGoodixTlsCmd cmd,
				GByteArray *payload,
				guint8 status_ok,
				GError **error)
{
	guint8 status = 0;
	g_autoptr(GByteArray) buf = NULL;

	buf = fu_goodix_tls_device_cmd_reply(self, cmd, payload, error);
	if (buf == NULL)
		return FALSE;
	if (!fu_memread_uint8_safe(buf->data, buf->len, 0x0, &status, error))
		return FALSE;
	if (status != status_ok) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_WRITE,
			    "%s failed with status 0x%02x",
			    fu_goodix_tls_cmd_to_string(cmd),
			    status);
		return FALSE;
	}
	return TRUE;
}

/* drop any replies left over from an interrupted session */
static gboolean
fu_goodix_tls_device_drain(FuGoodixTlsDevice *self, GError **error)
{
	for (guint i = 0; i < FU_GOODIX_TLS_DEVICE_DRAIN_MAX; i++) {
		g_autoptr(GByteArray) buf = g_byte_array_new();
		g_autoptr(GError) error_local = NULL;

		if (fu_goodix_tls_device_recv_append(self,
						     buf,
						     FU_GOODIX_TLS_DEVICE_TIMEOUT_DRAIN,
						     &error_local))
			continue;
		if (g_error_matches(error_local, FWUPD_ERROR, FWUPD_ERROR_TIMED_OUT))
			return TRUE;
		if (g_error_matches(error_local, FWUPD_ERROR, FWUPD_ERROR_READ))
			continue;
		g_propagate_prefixed_error(error,
					   g_steal_pointer(&error_local),
					   "failed to drain: ");
		return FALSE;
	}
	g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_BUSY, "device is still sending data");
	return FALSE;
}

static gboolean
fu_goodix_tls_device_nop(FuGoodixTlsDevice *self, GError **error)
{
	g_autoptr(GByteArray) payload = g_byte_array_new();
	g_autoptr(GError) error_local = NULL;

	/* not all firmware replies to this */
	fu_byte_array_append_uint32(payload, 0x0, G_LITTLE_ENDIAN);
	if (!fu_goodix_tls_device_cmd(self,
				      FU_GOODIX_TLS_CMD_NOP,
				      payload,
				      FU_GOODIX_TLS_DEVICE_TIMEOUT_NOP,
				      &error_local)) {
		g_debug("ignoring: %s", error_local->message);
		return fu_goodix_tls_device_drain(self, error);
	}
	return TRUE;
}

/* parse a string like `GF3268_RTSEC_APP_10037`, which might not be NUL terminated */
static gboolean
fu_goodix_tls_device_parse_version(const gchar *str,
				   const gchar *name,
				   guint64 *version_raw,
				   GError **error)
{
	g_autofree gchar *version = NULL;

	if (!g_str_has_prefix(str, name) || str[strlen(name)] != '_') {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "version %s is not for %s",
			    str,
			    name);
		return FALSE;
	}
	version = g_strndup(str + strlen(name) + 1, 5);
	return fu_strtoull(version, version_raw, 1, 99999, FU_INTEGER_BASE_10, error);
}

static gboolean
fu_goodix_tls_device_ensure_version_bootloader(FuGoodixTlsDevice *self, GError **error)
{
	guint64 version_raw = 0;
	g_autofree gchar *str = NULL;
	g_autofree gchar *version = NULL;
	g_autoptr(FuStructGoodixTlsBootloaderVersionReq) st_req =
	    fu_struct_goodix_tls_bootloader_version_req_new();
	g_autoptr(GByteArray) buf = NULL;

	buf = fu_goodix_tls_device_cmd_reply(self,
					     FU_GOODIX_TLS_CMD_BOOTLOADER_VERSION,
					     st_req->buf,
					     error);
	if (buf == NULL)
		return FALSE;
	str = fu_strsafe((const gchar *)buf->data, buf->len);
	if (str == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "invalid bootloader version");
		return FALSE;
	}
	if (!fu_goodix_tls_device_parse_version(str,
						FU_GOODIX_TLS_DEVICE_BOOTLOADER_NAME,
						&version_raw,
						error))
		return FALSE;
	version = fu_version_from_uint32(version_raw, FWUPD_VERSION_FORMAT_NUMBER);
	fu_device_set_version_bootloader(FU_DEVICE(self), version);
	return TRUE;
}

static gboolean
fu_goodix_tls_device_ensure_version(FuGoodixTlsDevice *self, GError **error)
{
	guint64 version_raw = 0;
	g_autofree gchar *str = NULL;
	g_autoptr(GByteArray) buf = NULL;
	g_autoptr(GByteArray) payload = g_byte_array_new();

	fu_byte_array_append_uint16(payload, 0x0, G_LITTLE_ENDIAN);
	buf = fu_goodix_tls_device_cmd_reply(self,
					     FU_GOODIX_TLS_CMD_FIRMWARE_VERSION,
					     payload,
					     error);
	if (buf == NULL)
		return FALSE;
	str = fu_strsafe((const gchar *)buf->data, buf->len);
	if (str == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "invalid firmware version");
		return FALSE;
	}

	/* when there is no valid firmware the bootloader answers with its own version, and asking
	 * for the bootloader version explicitly never gets a reply */
	if (g_str_has_prefix(str, FU_GOODIX_TLS_DEVICE_BOOTLOADER_NAME)) {
		g_autofree gchar *version = NULL;
		if (!fu_goodix_tls_device_parse_version(str,
							FU_GOODIX_TLS_DEVICE_BOOTLOADER_NAME,
							&version_raw,
							error))
			return FALSE;
		version = fu_version_from_uint32(version_raw, FWUPD_VERSION_FORMAT_NUMBER);
		fu_device_set_version_bootloader(FU_DEVICE(self), version);
		fu_device_set_version_raw(FU_DEVICE(self), 0);
		fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_IS_BOOTLOADER);
		return TRUE;
	}

	/* runtime */
	if (!fu_goodix_tls_device_parse_version(str, self->firmware_name, &version_raw, error))
		return FALSE;
	fu_device_set_version_raw(FU_DEVICE(self), version_raw);
	fu_device_remove_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_IS_BOOTLOADER);
	return fu_goodix_tls_device_ensure_version_bootloader(self, error);
}

static gboolean
fu_goodix_tls_device_setup(FuDevice *device, GError **error)
{
	FuGoodixTlsDevice *self = FU_GOODIX_TLS_DEVICE(device);

	/* FuUsbDevice->setup */
	if (!FU_DEVICE_CLASS(fu_goodix_tls_device_parent_class)->setup(device, error))
		return FALSE;

	/* sanity check */
	if (self->firmware_name == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "no GoodixTlsFirmwareName quirk");
		return FALSE;
	}

	if (!fu_goodix_tls_device_drain(self, error))
		return FALSE;
	if (!fu_goodix_tls_device_nop(self, error))
		return FALSE;
	if (!fu_goodix_tls_device_ensure_version(self, error)) {
		g_prefix_error_literal(error, "failed to get version: ");
		return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_goodix_tls_device_check_firmware(FuDevice *device,
				    FuFirmware *firmware,
				    FuFirmwareParseFlags flags,
				    GError **error)
{
	FuGoodixTlsDevice *self = FU_GOODIX_TLS_DEVICE(device);

	/* sanity check */
	if (self->firmware_name == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "no GoodixTlsFirmwareName quirk");
		return FALSE;
	}

	/* this is done before the old firmware is erased, and there is no way to get it back */
	if (!fu_goodix_tls_firmware_has_name(FU_GOODIX_TLS_FIRMWARE(firmware),
					     self->firmware_name)) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_FILE,
			    "firmware is not for %s",
			    self->firmware_name);
		return FALSE;
	}
	return TRUE;
}

static gboolean
fu_goodix_tls_device_detach(FuDevice *device, FuProgress *progress, GError **error)
{
	FuGoodixTlsDevice *self = FU_GOODIX_TLS_DEVICE(device);
	g_autoptr(FuStructGoodixTlsEraseReq) st_req = fu_struct_goodix_tls_erase_req_new();
	g_autoptr(GByteArray) psk = NULL;

	/* this might be needed to write the firmware, so check it can be done before erasing */
	psk = fu_goodix_tls_device_build_wrapped_psk(error);
	if (psk == NULL)
		return FALSE;

	/* a previous attempt may have timed out before the reply was sent */
	if (!fu_goodix_tls_device_drain(self, error))
		return FALSE;

	/* the only way into the bootloader is to erase the firmware, and this is also required when
	 * already in the bootloader as an interrupted update may have written some of the blocks */
	if (!fu_goodix_tls_device_cmd(self,
				      FU_GOODIX_TLS_CMD_ERASE_APP,
				      st_req->buf,
				      FU_GOODIX_TLS_DEVICE_TIMEOUT,
				      error))
		return FALSE;

	/* the device only re-enumerates when leaving runtime mode */
	if (fu_device_has_flag(device, FWUPD_DEVICE_FLAG_IS_BOOTLOADER)) {
		fu_device_sleep(device, FU_GOODIX_TLS_DEVICE_ERASE_DELAY);
		return fu_goodix_tls_device_drain(self, error);
	}
	fu_device_add_flag(device, FWUPD_DEVICE_FLAG_WAIT_FOR_REPLUG);
	return TRUE;
}

static gboolean
fu_goodix_tls_device_attach(FuDevice *device, FuProgress *progress, GError **error)
{
	FuGoodixTlsDevice *self = FU_GOODIX_TLS_DEVICE(device);
	g_autoptr(FuStructGoodixTlsResetReq) st_req = fu_struct_goodix_tls_reset_req_new();

	/* sanity check */
	if (!fu_device_has_flag(device, FWUPD_DEVICE_FLAG_IS_BOOTLOADER)) {
		g_debug("already in runtime mode, skipping");
		return TRUE;
	}

	/* also called when the update failed: stay in the bootloader so it can be tried again */
	if (!self->firmware_valid) {
		g_debug("no valid firmware, staying in bootloader mode");
		return TRUE;
	}

	if (!fu_goodix_tls_device_cmd(self,
				      FU_GOODIX_TLS_CMD_RESET,
				      st_req->buf,
				      FU_GOODIX_TLS_DEVICE_TIMEOUT,
				      error))
		return FALSE;
	fu_device_add_flag(device, FWUPD_DEVICE_FLAG_WAIT_FOR_REPLUG);
	return TRUE;
}

#ifdef HAVE_GNUTLS
G_DEFINE_AUTO_CLEANUP_FREE_FUNC(gnutls_cipher_hd_t, gnutls_cipher_deinit, NULL)
#endif

/* the IV, then the padded key encrypted using AES-128-CBC, then the HMAC of the encrypted key */
GByteArray *
fu_goodix_tls_device_build_wrapped_psk(GError **error)
{
#ifdef HAVE_GNUTLS
	gint rc;
	guint8 mac[32] = {0};
	gsize macsz = sizeof(mac);
	const gsize blocksz = sizeof(fu_goodix_tls_device_iv);
	gnutls_datum_t iv = {
	    .data = (guint8 *)fu_goodix_tls_device_iv,
	    .size = sizeof(fu_goodix_tls_device_iv),
	};
	gnutls_datum_t key = {
	    .data = (guint8 *)fu_goodix_tls_device_key,
	    .size = sizeof(fu_goodix_tls_device_key) / 2,
	};
	g_auto(gnutls_cipher_hd_t) cipher = NULL;
	g_autoptr(GByteArray) buf = g_byte_array_new();
	g_autoptr(GByteArray) psk = g_byte_array_new();
	g_autoptr(GHmac) hmac = NULL;

	/* the key is a multiple of the block size, so PKCS#7 adds a whole block */
	fu_byte_array_set_size(psk, FU_GOODIX_TLS_DEVICE_PSK_SIZE, 0x0);
	fu_byte_array_set_size(psk, FU_GOODIX_TLS_DEVICE_PSK_SIZE + blocksz, blocksz);

	rc = gnutls_cipher_init(&cipher, GNUTLS_CIPHER_AES_128_CBC, &key, &iv);
	if (rc < 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "failed to initialize AES: %s",
			    gnutls_strerror(rc));
		return NULL;
	}
	rc = gnutls_cipher_encrypt(cipher, psk->data, psk->len);
	if (rc < 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "failed to encrypt key: %s",
			    gnutls_strerror(rc));
		return NULL;
	}

	hmac = g_hmac_new(G_CHECKSUM_SHA256,
			  fu_goodix_tls_device_key,
			  sizeof(fu_goodix_tls_device_key));
	g_hmac_update(hmac, psk->data, psk->len);
	g_hmac_get_digest(hmac, mac, &macsz);

	/* success */
	g_byte_array_append(buf, fu_goodix_tls_device_iv, sizeof(fu_goodix_tls_device_iv));
	g_byte_array_append(buf, psk->data, psk->len);
	g_byte_array_append(buf, mac, macsz);
	return g_steal_pointer(&buf);
#else
	g_set_error_literal(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "no GnuTLS support, cannot wrap the key");
	return NULL;
#endif
}

static gboolean
fu_goodix_tls_device_check_psk(FuGoodixTlsDevice *self, gboolean *matches, GError **error)
{
	gsize hashsz = 0;
	const guint8 *hash;
	g_autoptr(FuStructGoodixTlsPskReadReq) st_req = fu_struct_goodix_tls_psk_read_req_new();
	g_autoptr(FuStructGoodixTlsPskReadRes) st_res = NULL;
	g_autoptr(GByteArray) buf = NULL;
	g_autoptr(GError) error_local = NULL;

	fu_struct_goodix_tls_psk_read_req_set_tag(st_req, FU_GOODIX_TLS_TAG_PSK_HASH);
	buf = fu_goodix_tls_device_cmd_reply(self, FU_GOODIX_TLS_CMD_PSK_READ, st_req->buf, error);
	if (buf == NULL)
		return FALSE;

	/* there might not be a key at all */
	st_res = fu_struct_goodix_tls_psk_read_res_parse(buf->data, buf->len, 0x0, &error_local);
	if (st_res == NULL) {
		g_debug("no key set: %s", error_local->message);
		*matches = FALSE;
		return TRUE;
	}
	hash = fu_struct_goodix_tls_psk_read_res_get_hash(st_res, &hashsz);
	*matches = fu_memcmp_safe(hash,
				  hashsz,
				  0x0,
				  fu_goodix_tls_device_psk_hash,
				  sizeof(fu_goodix_tls_device_psk_hash),
				  0x0,
				  sizeof(fu_goodix_tls_device_psk_hash),
				  NULL);
	return TRUE;
}

static gboolean
fu_goodix_tls_device_ensure_psk(FuGoodixTlsDevice *self, GError **error)
{
	gboolean matches = FALSE;
	g_autoptr(FuStructGoodixTlsPskWriteReq) st_req = fu_struct_goodix_tls_psk_write_req_new();
	g_autoptr(GByteArray) psk = NULL;

	/* only write when required */
	if (!fu_goodix_tls_device_check_psk(self, &matches, error))
		return FALSE;
	if (matches)
		return TRUE;
	psk = fu_goodix_tls_device_build_wrapped_psk(error);
	if (psk == NULL)
		return FALSE;
	if (!fu_struct_goodix_tls_psk_write_req_set_data(st_req, psk->data, psk->len, error))
		return FALSE;
	if (!fu_goodix_tls_device_cmd_status(self,
					     FU_GOODIX_TLS_CMD_PSK_WRITE,
					     st_req->buf,
					     0x00,
					     error))
		return FALSE;

	/* verify */
	if (!fu_goodix_tls_device_check_psk(self, &matches, error))
		return FALSE;
	if (!matches) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_WRITE,
				    "device did not accept the key");
		return FALSE;
	}
	return TRUE;
}

static gboolean
fu_goodix_tls_device_write_chunks(FuGoodixTlsDevice *self,
				  FuChunkArray *chunks,
				  FuProgress *progress,
				  GError **error)
{
	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_set_steps(progress, fu_chunk_array_length(chunks));
	for (guint i = 0; i < fu_chunk_array_length(chunks); i++) {
		g_autoptr(FuChunk) chk = NULL;
		g_autoptr(FuStructGoodixTlsFirmwareWriteReq) st_req =
		    fu_struct_goodix_tls_firmware_write_req_new();

		chk = fu_chunk_array_index(chunks, i, error);
		if (chk == NULL)
			return FALSE;
		fu_struct_goodix_tls_firmware_write_req_set_offset(st_req,
								   fu_chunk_get_address(chk));
		fu_struct_goodix_tls_firmware_write_req_set_length(st_req,
								   fu_chunk_get_data_sz(chk));
		g_byte_array_append(st_req->buf, fu_chunk_get_data(chk), fu_chunk_get_data_sz(chk));
		if (!fu_goodix_tls_device_cmd_status(self,
						     FU_GOODIX_TLS_CMD_FIRMWARE_WRITE,
						     st_req->buf,
						     0x01,
						     error)) {
			g_prefix_error(error,
				       "failed to write at 0x%x: ",
				       (guint)fu_chunk_get_address(chk));
			return FALSE;
		}
		fu_progress_step_done(progress);
	}

	/* success */
	return TRUE;
}

/* the key is used as in a TLS plain-PSK premaster secret, see RFC 4279 */
static gboolean
fu_goodix_tls_device_build_hmac(GBytes *fw, guint8 *digest, gsize digestsz, GError **error)
{
	guint8 key[32] = {0};
	guint8 pmk[32] = {0};
	guint8 seed[64] = {0};
	gsize keysz = sizeof(key);
	gsize pmksz = sizeof(pmk);
	gsize actualsz = digestsz;
	g_autoptr(GByteArray) premaster = g_byte_array_new();
	g_autoptr(GChecksum) csum = g_checksum_new(G_CHECKSUM_SHA256);
	g_autoptr(GHmac) hmac_fw = NULL;
	g_autoptr(GHmac) hmac_key = NULL;

	/* the PSK is all zeros */
	for (guint i = 0; i < 2; i++) {
		fu_byte_array_append_uint16(premaster, FU_GOODIX_TLS_DEVICE_PSK_SIZE, G_BIG_ENDIAN);
		fu_byte_array_set_size(premaster,
				       premaster->len + FU_GOODIX_TLS_DEVICE_PSK_SIZE,
				       0x0);
	}
	g_checksum_update(csum, premaster->data, premaster->len);
	g_checksum_get_digest(csum, pmk, &pmksz);

	for (guint i = 0; i < sizeof(seed); i++)
		seed[i] = i + 1;
	hmac_key = g_hmac_new(G_CHECKSUM_SHA256, pmk, sizeof(pmk));
	g_hmac_update(hmac_key, seed, sizeof(seed));
	g_hmac_get_digest(hmac_key, key, &keysz);

	hmac_fw = g_hmac_new(G_CHECKSUM_SHA256, key, sizeof(key));
	g_hmac_update(hmac_fw, g_bytes_get_data(fw, NULL), g_bytes_get_size(fw));
	g_hmac_get_digest(hmac_fw, digest, &actualsz);
	if (actualsz != digestsz) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "invalid HMAC size 0x%zx",
			    actualsz);
		return FALSE;
	}
	return TRUE;
}

static gboolean
fu_goodix_tls_device_check_written(FuGoodixTlsDevice *self, GBytes *fw, GError **error)
{
	guint8 digest[32] = {0};
	g_autoptr(FuStructGoodixTlsFirmwareCheckReq) st_req =
	    fu_struct_goodix_tls_firmware_check_req_new();

	if (!fu_goodix_tls_device_build_hmac(fw, digest, sizeof(digest), error))
		return FALSE;
	fu_struct_goodix_tls_firmware_check_req_set_length(st_req, g_bytes_get_size(fw));
	fu_struct_goodix_tls_firmware_check_req_set_crc(st_req,
							fu_crc32_bytes(FU_CRC_KIND_B32_MPEG2, fw));
	if (!fu_struct_goodix_tls_firmware_check_req_set_hmac(st_req,
							      digest,
							      sizeof(digest),
							      error))
		return FALSE;
	return fu_goodix_tls_device_cmd_status(self,
					       FU_GOODIX_TLS_CMD_FIRMWARE_CHECK,
					       st_req->buf,
					       0x01,
					       error);
}

static gboolean
fu_goodix_tls_device_write_firmware(FuDevice *device,
				    FuFirmware *firmware,
				    FuProgress *progress,
				    FwupdInstallFlags flags,
				    GError **error)
{
	FuGoodixTlsDevice *self = FU_GOODIX_TLS_DEVICE(device);
	g_autoptr(FuChunkArray) chunks = NULL;
	g_autoptr(GBytes) fw = NULL;

	/* progress */
	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_add_flag(progress, FU_PROGRESS_FLAG_GUESSED);
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_BUSY, 1, "ensure-psk");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 98, NULL);
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_VERIFY, 1, NULL);

	/* get default image */
	fw = fu_firmware_get_bytes_with_patches(firmware, error);
	if (fw == NULL)
		return FALSE;
	chunks = fu_chunk_array_new_from_bytes(fw,
					       FU_CHUNK_ADDR_OFFSET_NONE,
					       FU_CHUNK_PAGESZ_NONE,
					       FU_GOODIX_TLS_DEVICE_BLOCK_SIZE,
					       error);
	if (chunks == NULL)
		return FALSE;

	/* the key has to be known for the check below to succeed */
	self->firmware_valid = FALSE;
	if (!fu_goodix_tls_device_ensure_psk(self, error)) {
		g_prefix_error_literal(error, "failed to set key: ");
		return FALSE;
	}
	fu_progress_step_done(progress);

	/* write each block */
	if (!fu_goodix_tls_device_write_chunks(self,
					       chunks,
					       fu_progress_get_child(progress),
					       error))
		return FALSE;
	fu_progress_step_done(progress);

	/* verify */
	if (!fu_goodix_tls_device_check_written(self, fw, error)) {
		g_prefix_error_literal(error, "failed to verify: ");
		return FALSE;
	}
	self->firmware_valid = TRUE;
	fu_progress_step_done(progress);

	/* success */
	return TRUE;
}

static gboolean
fu_goodix_tls_device_set_quirk_kv(FuDevice *device,
				  const gchar *key,
				  const gchar *value,
				  GError **error)
{
	FuGoodixTlsDevice *self = FU_GOODIX_TLS_DEVICE(device);
	if (g_strcmp0(key, "GoodixTlsFirmwareName") == 0) {
		g_free(self->firmware_name);
		self->firmware_name = g_strdup(value);
		return TRUE;
	}
	g_set_error_literal(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "quirk key not supported");
	return FALSE;
}

static gchar *
fu_goodix_tls_device_convert_version(FuDevice *device, guint64 version_raw)
{
	return fu_version_from_uint32(version_raw, fu_device_get_version_format(device));
}

static void
fu_goodix_tls_device_set_progress(FuDevice *device, FuProgress *progress)
{
	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_add_flag(progress, FU_PROGRESS_FLAG_GUESSED);
	fu_progress_add_step(progress, FWUPD_STATUS_DECOMPRESSING, 0, "prepare-fw");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 15, "detach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 69, "write");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 15, "attach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_BUSY, 1, "reload");
}

static void
fu_goodix_tls_device_init(FuGoodixTlsDevice *self)
{
	fu_device_add_protocol(FU_DEVICE(self), "com.goodix.tls");
	fu_device_set_name(FU_DEVICE(self), "Fingerprint Sensor");
	fu_device_set_summary(FU_DEVICE(self), "Match-On-Host fingerprint sensor");
	fu_device_add_icon(FU_DEVICE(self), FU_DEVICE_ICON_AUTH_FINGERPRINT);
	fu_device_set_version_format(FU_DEVICE(self), FWUPD_VERSION_FORMAT_NUMBER);
	fu_device_set_firmware_gtype(FU_DEVICE(self), FU_TYPE_GOODIX_TLS_FIRMWARE);
	fu_device_set_remove_delay(FU_DEVICE(self), FU_GOODIX_TLS_DEVICE_REPLUG_DELAY);
	fu_device_set_install_duration(FU_DEVICE(self), 20);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_UPDATABLE);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_UNSIGNED_PAYLOAD);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_REQUIRE_AC);
	fu_usb_device_add_interface(FU_USB_DEVICE(self), FU_GOODIX_TLS_DEVICE_INTERFACE);
}

static void
fu_goodix_tls_device_finalize(GObject *object)
{
	FuGoodixTlsDevice *self = FU_GOODIX_TLS_DEVICE(object);
	g_free(self->firmware_name);
	G_OBJECT_CLASS(fu_goodix_tls_device_parent_class)->finalize(object);
}

static void
fu_goodix_tls_device_class_init(FuGoodixTlsDeviceClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS(klass);
	FuDeviceClass *device_class = FU_DEVICE_CLASS(klass);
	object_class->finalize = fu_goodix_tls_device_finalize;
	device_class->to_string = fu_goodix_tls_device_to_string;
	device_class->setup = fu_goodix_tls_device_setup;
	device_class->check_firmware = fu_goodix_tls_device_check_firmware;
	device_class->detach = fu_goodix_tls_device_detach;
	device_class->write_firmware = fu_goodix_tls_device_write_firmware;
	device_class->attach = fu_goodix_tls_device_attach;
	device_class->set_quirk_kv = fu_goodix_tls_device_set_quirk_kv;
	device_class->convert_version = fu_goodix_tls_device_convert_version;
	device_class->set_progress = fu_goodix_tls_device_set_progress;
}
