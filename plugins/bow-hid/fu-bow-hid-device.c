/*
 * Copyright 2026 B.O.W
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-bow-hid-device.h"
#include "fu-bow-hid-firmware.h"
#include "fu-mem.h"

#define BOW_HID_IFACE           0x03
#define BOW_HID_EP_IN           0x83
#define BOW_HID_EP_OUT          0x03
#define BOW_HID_PACKET_SIZE     64
#define BOW_HID_REPORT_ID       0x0F
#define BOW_HID_TAG_REQUEST     0x5A
#define BOW_HID_TAG_RESPONSE    0xA5
#define BOW_HID_MAX_VALUE       60
#define BOW_HID_DATA_CHUNK_SIZE 56

#define BOW_HID_CMD_GET_KB_VERSION 0x01
#define BOW_HID_CMD_GET_MCU_ID     0x02
#define BOW_HID_CMD_IAP_UNLOCK     0x80
#define BOW_HID_CMD_IAP_DATA       0x81
#define BOW_HID_CMD_IAP_UPDATE     0x83
#define BOW_HID_CMD_IAP_VERIFY     0x85
#define BOW_HID_CMD_IAP_RESTART    0x86

#define BOW_HID_ST_OK     0x00
#define BOW_HID_ST_PARAM  0x01
#define BOW_HID_ST_LOCKED 0x02
#define BOW_HID_ST_RANGE  0x03
#define BOW_HID_ST_FLASH  0x04
#define BOW_HID_ST_CRC    0x05
#define BOW_HID_ST_FORMAT 0x06

#define BOW_HID_TIMEOUT_MS       2000
#define BOW_HID_TIMEOUT_UNLOCK_MS 5000
#define BOW_HID_RETRY_COUNT      3
#define BOW_HID_RETRY_DELAY_MS   50
#define BOW_HID_DISCARD_TIMEOUT  5
#define BOW_HID_DISCARD_MAX      8

struct _FuBowHidDevice {
	FuHidDevice parent_instance;
};

G_DEFINE_TYPE(FuBowHidDevice, fu_bow_hid_device, FU_TYPE_HID_DEVICE)

static const gchar *
fu_bow_hid_device_status_to_string(guint8 status)
{
	switch (status) {
	case BOW_HID_ST_OK:
		return "OK";
	case BOW_HID_ST_PARAM:
		return "PARAM";
	case BOW_HID_ST_LOCKED:
		return "LOCKED";
	case BOW_HID_ST_RANGE:
		return "RANGE";
	case BOW_HID_ST_FLASH:
		return "FLASH";
	case BOW_HID_ST_CRC:
		return "CRC";
	case BOW_HID_ST_FORMAT:
		return "FORMAT";
	default:
		return "UNKNOWN";
	}
}

static const gchar *
fu_bow_hid_device_wbfw_error_to_string(gint32 error)
{
	switch (error) {
	case 0:
		return "OK";
	case -1:
		return "PARAM";
	case -2:
		return "SIZE";
	case -3:
		return "MAGIC";
	case -4:
		return "VERSION";
	case -5:
		return "CIPH";
	case -7:
		return "ALIGN";
	case -9:
		return "BUF";
	case -10:
		return "CRYPTO";
	case -11:
		return "CRC";
	case -12:
		return "NOREG";
	default:
		return "UNKNOWN";
	}
}

static gboolean
fu_bow_hid_device_discard_pending(FuBowHidDevice *self, GError **error)
{
	guint8 buf[BOW_HID_PACKET_SIZE];
	for (guint i = 0; i < BOW_HID_DISCARD_MAX; i++) {
		g_autoptr(GError) error_local = NULL;
		if (!fu_hid_device_get_report(FU_HID_DEVICE(self),
					      0x00,
					      buf,
					      sizeof(buf),
					      BOW_HID_DISCARD_TIMEOUT,
					      0,
					      &error_local)) {
			if (g_error_matches(error_local, FWUPD_ERROR, FWUPD_ERROR_TIMED_OUT))
				return TRUE;
			g_propagate_error(error, g_steal_pointer(&error_local));
			return FALSE;
		}
	}
	return TRUE;
}

static gboolean
fu_bow_hid_device_transact_once(FuBowHidDevice *self,
				guint8 cmd,
				const guint8 *v,
				gsize vsz,
				guint8 *resp_v,
				gsize *resp_vsz,
				guint timeout,
				GError **error)
{
	guint8 buf[BOW_HID_PACKET_SIZE] = {0};

	if (vsz > BOW_HID_MAX_VALUE) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "value too large: %zu",
			    vsz);
		return FALSE;
	}
	if (!fu_bow_hid_device_discard_pending(self, error))
		return FALSE;

	buf[0] = BOW_HID_REPORT_ID;
	buf[1] = cmd;
	buf[2] = BOW_HID_TAG_REQUEST;
	buf[3] = (guint8)vsz;
	if (vsz > 0)
		memcpy(buf + 4, v, vsz);

	if (!fu_hid_device_set_report(FU_HID_DEVICE(self),
				      0x00,
				      buf,
				      sizeof(buf),
				      timeout,
				      0,
				      error)) {
		g_prefix_error(error, "failed to send CMD 0x%02x: ", cmd);
		return FALSE;
	}
	memset(buf, 0, sizeof(buf));
	if (!fu_hid_device_get_report(FU_HID_DEVICE(self),
				      0x00,
				      buf,
				      sizeof(buf),
				      timeout,
				      0,
				      error)) {
		g_prefix_error(error, "failed to recv CMD 0x%02x: ", cmd);
		return FALSE;
	}
	if (buf[0] != BOW_HID_REPORT_ID || buf[1] != cmd || buf[2] != BOW_HID_TAG_RESPONSE) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "unexpected CMD 0x%02x response header %02x %02x %02x",
			    cmd,
			    buf[0],
			    buf[1],
			    buf[2]);
		return FALSE;
	}
	if (buf[3] > BOW_HID_MAX_VALUE) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "unexpected CMD 0x%02x response length %u",
			    cmd,
			    buf[3]);
		return FALSE;
	}
	if (resp_v != NULL && buf[3] > 0)
		memcpy(resp_v, buf + 4, buf[3]);
	if (resp_vsz != NULL)
		*resp_vsz = buf[3];
	return TRUE;
}

static gboolean
fu_bow_hid_device_request(FuBowHidDevice *self,
			  guint8 cmd,
			  const guint8 *v,
			  gsize vsz,
			  guint8 *resp_v,
			  gsize *resp_vsz,
			  guint timeout,
			  gboolean allow_retry,
			  GError **error)
{
	guint retries = allow_retry ? BOW_HID_RETRY_COUNT : 1;
	for (guint i = 0; i < retries; i++) {
		g_autoptr(GError) error_local = NULL;
		if (fu_bow_hid_device_transact_once(self,
						    cmd,
						    v,
						    vsz,
						    resp_v,
						    resp_vsz,
						    timeout,
						    &error_local))
			return TRUE;
		if (i + 1 == retries) {
			g_propagate_error(error, g_steal_pointer(&error_local));
			return FALSE;
		}
		g_debug("CMD 0x%02x attempt %u/%u failed: %s",
			cmd,
			i + 1,
			retries,
			error_local->message);
		g_usleep(BOW_HID_RETRY_DELAY_MS * 1000);
	}
	return FALSE;
}

static gboolean
fu_bow_hid_device_request_status(FuBowHidDevice *self,
				 guint8 cmd,
				 const guint8 *v,
				 gsize vsz,
				 guint8 *resp_v,
				 gsize *resp_vsz,
				 guint timeout,
				 gboolean allow_retry,
				 GError **error)
{
	if (!fu_bow_hid_device_request(self,
				       cmd,
				       v,
				       vsz,
				       resp_v,
				       resp_vsz,
				       timeout,
				       allow_retry,
				       error))
		return FALSE;
	if (resp_vsz == NULL || *resp_vsz < 1 || resp_v[0] != BOW_HID_ST_OK) {
		guint8 code = (resp_vsz != NULL && *resp_vsz >= 1) ? resp_v[0] : 0xFF;
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_WRITE,
			    "CMD 0x%02x returned status 0x%02x (%s)",
			    cmd,
			    code,
			    fu_bow_hid_device_status_to_string(code));
		return FALSE;
	}
	return TRUE;
}

static gboolean
fu_bow_hid_device_ensure_version(FuBowHidDevice *self, GError **error)
{
	guint8 resp[BOW_HID_MAX_VALUE] = {0};
	gsize respsz = 0;
	guint16 kb_ver;
	guint16 release;
	guint8 major;

	if (!fu_bow_hid_device_request_status(self,
					      BOW_HID_CMD_GET_KB_VERSION,
					      NULL,
					      0,
					      resp,
					      &respsz,
					      BOW_HID_TIMEOUT_MS,
					      TRUE,
					      error))
		return FALSE;
	if (respsz < 3) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "GET_KB_VERSION short response %zu",
			    respsz);
		return FALSE;
	}
	if (!fu_memread_uint16_safe(resp, respsz, 1, &kb_ver, G_LITTLE_ENDIAN, error))
		return FALSE;
	if (kb_ver == 0xFFFF)
		return TRUE; /* no valid KB image */

	/* KB version is the minor part of the USB bcdDevice version, e.g. 0x0206 -> 2.6 */
	release = fu_usb_device_get_release(FU_USB_DEVICE(self));
	major = (release >> 8) & 0xFF;
	if (major == 0)
		major = 2;
	fu_device_set_version_format(FU_DEVICE(self), FWUPD_VERSION_FORMAT_BCD);
	fu_device_set_version_raw(FU_DEVICE(self), ((guint)major << 8) | (kb_ver & 0xFF));
	return TRUE;
}

static gboolean
fu_bow_hid_device_setup(FuDevice *device, GError **error)
{
	guint8 resp[BOW_HID_MAX_VALUE] = {0};
	gsize respsz = 0;
	g_autofree gchar *mcu_id = NULL;

	/* FuHidDevice->setup */
	if (!FU_DEVICE_CLASS(fu_bow_hid_device_parent_class)->setup(device, error))
		return FALSE;

	if (!fu_bow_hid_device_request(FU_BOW_HID_DEVICE(device),
				       BOW_HID_CMD_GET_MCU_ID,
				       NULL,
				       0,
				       resp,
				       &respsz,
				       BOW_HID_TIMEOUT_MS,
				       TRUE,
				       error))
		return FALSE;
	if (respsz != 16) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "unexpected MCU ID length %zu",
			    respsz);
		return FALSE;
	}
	mcu_id = g_strndup((const gchar *)resp, respsz);
	fu_device_set_serial(device, mcu_id);
	return fu_bow_hid_device_ensure_version(FU_BOW_HID_DEVICE(device), error);
}

static FuFirmware *
fu_bow_hid_device_prepare_firmware(FuDevice *device,
				   FuInputStream *stream,
				   FuProgress *progress,
				   FuFirmwareParseFlags flags,
				   GError **error)
{
	g_autoptr(FuFirmware) firmware = fu_bow_hid_firmware_new();
	if (!fu_firmware_parse_stream(firmware, stream, 0x0, flags, error))
		return NULL;
	fu_device_set_version_format(device, FWUPD_VERSION_FORMAT_BCD);
	return g_steal_pointer(&firmware);
}

static gboolean
fu_bow_hid_device_write_firmware(FuDevice *device,
				 FuFirmware *firmware,
				 FuProgress *progress,
				 FwupdInstallFlags flags,
				 GError **error)
{
	FuBowHidDevice *self = FU_BOW_HID_DEVICE(device);
	const guint8 *data;
	gsize data_len = 0;
	guint8 resp[BOW_HID_MAX_VALUE] = {0};
	gsize respsz = 0;
	g_autoptr(GBytes) blob = NULL;

	fu_progress_set_status(progress, FWUPD_STATUS_DEVICE_WRITE);

	blob = fu_firmware_get_bytes(firmware, error);
	if (blob == NULL)
		return FALSE;
	data = g_bytes_get_data(blob, &data_len);
	if (data_len < 256 || data_len > 0x20000) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_FILE,
			    "invalid image size %zu",
			    data_len);
		return FALSE;
	}

	/* step 1: IAP_UNLOCK -- erases the whole BK region, never retry */
	if (!fu_bow_hid_device_request_status(self,
					      BOW_HID_CMD_IAP_UNLOCK,
					      (const guint8 *)"bkw",
					      3,
					      resp,
					      &respsz,
					      BOW_HID_TIMEOUT_UNLOCK_MS,
					      FALSE,
					      error))
		return FALSE;

	/* step 2: IAP_DATA */
	for (gsize off = 0; off < data_len; off += BOW_HID_DATA_CHUNK_SIZE) {
		guint8 req[4 + BOW_HID_DATA_CHUNK_SIZE] = {0};
		gsize chunk = MIN(data_len - off, (gsize)BOW_HID_DATA_CHUNK_SIZE);
		req[0] = (guint8)(off & 0xFF);
		req[1] = (guint8)((off >> 8) & 0xFF);
		req[2] = (guint8)((off >> 16) & 0xFF);
		req[3] = (guint8)((off >> 24) & 0xFF);
		memcpy(req + 4, data + off, chunk);
		if (!fu_bow_hid_device_request_status(self,
						      BOW_HID_CMD_IAP_DATA,
						      req,
						      4 + chunk,
						      resp,
						      &respsz,
						      BOW_HID_TIMEOUT_MS,
						      TRUE,
						      error)) {
			g_prefix_error(error, "IAP_DATA failed at offset 0x%zx: ", off);
			return FALSE;
		}
		fu_progress_set_percentage_full(progress, off + chunk, data_len);
	}

	/* step 3: IAP_UPDATE */
	if (!fu_bow_hid_device_request_status(self,
					      BOW_HID_CMD_IAP_UPDATE,
					      NULL,
					      0,
					      resp,
					      &respsz,
					      BOW_HID_TIMEOUT_MS,
					      TRUE,
					      error))
		return FALSE;

	/* step 4: IAP_VERIFY -- on failure never send IAP_RESTART */
	if (!fu_bow_hid_device_request(self,
				       BOW_HID_CMD_IAP_VERIFY,
				       NULL,
				       0,
				       resp,
				       &respsz,
				       BOW_HID_TIMEOUT_MS,
				       TRUE,
				       error))
		return FALSE;
	if (respsz < 6) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "IAP_VERIFY short response %zu",
			    respsz);
		return FALSE;
	}
	{
		guint32 wbfw_error_raw = 0;
		gint32 wbfw_error;
		if (!fu_memread_uint32_safe(resp, respsz, 2, &wbfw_error_raw, G_LITTLE_ENDIAN, error))
			return FALSE;
		wbfw_error = (gint32)wbfw_error_raw;
		if (resp[0] != BOW_HID_ST_OK || wbfw_error != 0) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_WRITE,
				    "IAP_VERIFY failed: status=0x%02x (%s) fail_slot=0x%02x "
				    "wbfw_error=%d (%s); re-run the full update (BK was erased)",
				    resp[0],
				    fu_bow_hid_device_status_to_string(resp[0]),
				    resp[1],
				    wbfw_error,
				    fu_bow_hid_device_wbfw_error_to_string(wbfw_error));
			return FALSE;
		}
	}

	/* step 5: IAP_RESTART -- device disconnects immediately afterwards */
	if (!fu_bow_hid_device_request_status(self,
					      BOW_HID_CMD_IAP_RESTART,
					      (const guint8 *)"dfu",
					      3,
					      resp,
					      &respsz,
					      BOW_HID_TIMEOUT_MS,
					      FALSE,
					      error))
		return FALSE;

	fu_progress_set_percentage_full(progress, data_len, data_len);
	return TRUE;
}

static gboolean
fu_bow_hid_device_reload(FuDevice *device, GError **error)
{
	return fu_bow_hid_device_ensure_version(FU_BOW_HID_DEVICE(device), error);
}

static void
fu_bow_hid_device_set_progress(FuDevice *self, FuProgress *progress)
{
	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_add_step(progress, FWUPD_STATUS_DECOMPRESSING, 0, "prepare-fw");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 0, "detach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 90, "write");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 0, "attach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_BUSY, 10, "reload");
}

static void
fu_bow_hid_device_init(FuBowHidDevice *self)
{
	fu_hid_device_add_flag(FU_HID_DEVICE(self),
			       FU_HID_DEVICE_FLAG_USE_INTERRUPT_TRANSFER |
				   FU_HID_DEVICE_FLAG_AUTODETECT_EPS);
	fu_hid_device_set_interface(FU_HID_DEVICE(self), BOW_HID_IFACE);
	fu_hid_device_set_ep_addr_in(FU_HID_DEVICE(self), BOW_HID_EP_IN);
	fu_hid_device_set_ep_addr_out(FU_HID_DEVICE(self), BOW_HID_EP_OUT);
	fu_device_set_name(FU_DEVICE(self), "B.O.W Trackpad Keyboard (HID)");
	fu_device_set_vendor(FU_DEVICE(self), "Shenzhen Hangshi");
	fu_device_add_vendor_id(FU_DEVICE(self), "USB:0x38DD");
	fu_device_add_icon(FU_DEVICE(self), FU_DEVICE_ICON_INPUT_KEYBOARD);
	fu_device_add_protocol(FU_DEVICE(self), "cn.bow.hid");
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_UPDATABLE);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_NEEDS_REBOOT);
	fu_device_set_firmware_gtype(FU_DEVICE(self), FU_TYPE_BOW_HID_FIRMWARE);
}

static void
fu_bow_hid_device_class_init(FuBowHidDeviceClass *klass)
{
	FuDeviceClass *device_class = FU_DEVICE_CLASS(klass);
	device_class->setup = fu_bow_hid_device_setup;
	device_class->prepare_firmware = fu_bow_hid_device_prepare_firmware;
	device_class->write_firmware = fu_bow_hid_device_write_firmware;
	device_class->reload = fu_bow_hid_device_reload;
	device_class->set_progress = fu_bow_hid_device_set_progress;
}
