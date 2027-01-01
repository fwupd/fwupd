/*
 * Copyright 2026 B.O.W
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-bow-hid-device.h"
#include "fu-bow-hid-firmware.h"
#include "fu-bow-hid-struct.h"

#define BOW_HID_IFACE		0x03
#define BOW_HID_EP_IN		0x83
#define BOW_HID_EP_OUT		0x03
#define BOW_HID_PACKET_SIZE	64
#define BOW_HID_REPORT_ID	0x0F
#define BOW_HID_MAX_VALUE	60
#define BOW_HID_DATA_CHUNK_SIZE 56

#define BOW_HID_TIMEOUT_MS	  2000
#define BOW_HID_TIMEOUT_UNLOCK_MS 5000
#define BOW_HID_RETRY_COUNT	  3
#define BOW_HID_RETRY_DELAY_MS	  50
#define BOW_HID_DISCARD_TIMEOUT	  5
#define BOW_HID_DISCARD_MAX	  8
#define BOW_HID_INFO_SIZE	  256
#define BOW_HID_MAX_SIZE	  0x20000

typedef struct {
	guint8 buf[BOW_HID_PACKET_SIZE];
} FuBowHidDiscardHelper;

typedef struct {
	FuBowHidCmd cmd;
	const guint8 *v;
	gsize vsz;
	guint8 *resp_v;
	gsize *resp_vsz;
	guint timeout;
} FuBowHidRequestHelper;

struct _FuBowHidDevice {
	FuHidDevice parent_instance;
};

G_DEFINE_TYPE(FuBowHidDevice, fu_bow_hid_device, FU_TYPE_HID_DEVICE)

static const FuErrorMapEntry status_errors[] = {
    {FU_BOW_HID_STATUS_OK, FWUPD_ERROR_LAST, NULL},
    {FU_BOW_HID_STATUS_PARAM, FWUPD_ERROR_INVALID_DATA, "invalid parameter"},
    {FU_BOW_HID_STATUS_LOCKED, FWUPD_ERROR_WRITE, "IAP locked"},
    {FU_BOW_HID_STATUS_RANGE, FWUPD_ERROR_INVALID_DATA, "address out of range"},
    {FU_BOW_HID_STATUS_FLASH, FWUPD_ERROR_WRITE, "flash error"},
    {FU_BOW_HID_STATUS_CRC, FWUPD_ERROR_WRITE, "CRC error"},
    {FU_BOW_HID_STATUS_FORMAT, FWUPD_ERROR_INVALID_FILE, "invalid format"},
};

static const FuErrorMapEntry wbfw_errors[] = {
    {0, FWUPD_ERROR_LAST, NULL},
    {(guint)-1, FWUPD_ERROR_INVALID_DATA, "PARAM"},
    {(guint)-2, FWUPD_ERROR_INVALID_DATA, "SIZE"},
    {(guint)-3, FWUPD_ERROR_INVALID_FILE, "MAGIC"},
    {(guint)-4, FWUPD_ERROR_INVALID_FILE, "VERSION"},
    {(guint)-5, FWUPD_ERROR_INVALID_FILE, "CIPH"},
    {(guint)-7, FWUPD_ERROR_INVALID_DATA, "ALIGN"},
    {(guint)-9, FWUPD_ERROR_INVALID_DATA, "BUF"},
    {(guint)-10, FWUPD_ERROR_INVALID_DATA, "CRYPTO"},
    {(guint)-11, FWUPD_ERROR_WRITE, "CRC"},
    {(guint)-12, FWUPD_ERROR_NOT_FOUND, "NOREG"},
};

static gboolean
fu_bow_hid_device_discard_cb(FuDevice *device, gpointer user_data, GError **error)
{
	FuBowHidDevice *self = FU_BOW_HID_DEVICE(device);
	FuBowHidDiscardHelper *helper = (FuBowHidDiscardHelper *)user_data;
	g_autoptr(GError) error_local = NULL;

	if (!fu_hid_device_get_report(FU_HID_DEVICE(self),
				      0x00,
				      helper->buf,
				      sizeof(helper->buf),
				      BOW_HID_DISCARD_TIMEOUT,
				      0,
				      &error_local)) {
		if (g_error_matches(error_local, FWUPD_ERROR, FWUPD_ERROR_TIMED_OUT))
			return TRUE; /* no pending report */
		g_propagate_error(error, g_steal_pointer(&error_local));
		return FALSE;
	}
	g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_WRITE, "pending stale report");
	return FALSE;
}

static gboolean
fu_bow_hid_device_discard_pending(FuBowHidDevice *self, GError **error)
{
	FuBowHidDiscardHelper helper = {0};
	return fu_device_retry(FU_DEVICE(self),
			       fu_bow_hid_device_discard_cb,
			       BOW_HID_DISCARD_MAX,
			       &helper,
			       error);
}

static gboolean
fu_bow_hid_device_transact_once(FuBowHidDevice *self,
				FuBowHidCmd cmd,
				const guint8 *v,
				gsize vsz,
				guint8 *resp_v,
				gsize *resp_vsz,
				guint timeout,
				GError **error)
{
	guint8 buf[BOW_HID_PACKET_SIZE] = {0};
	g_autoptr(FuStructBowHidHeader) st_req = fu_struct_bow_hid_header_new();
	g_autoptr(FuStructBowHidHeader) st_rsp = NULL;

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

	fu_struct_bow_hid_header_set_report_id(st_req, BOW_HID_REPORT_ID);
	fu_struct_bow_hid_header_set_cmd(st_req, cmd);
	fu_struct_bow_hid_header_set_tag(st_req, FU_BOW_HID_TAG_REQUEST);
	fu_struct_bow_hid_header_set_len(st_req, (guint8)vsz);
	if (!fu_memcpy_safe(buf,
			    sizeof(buf),
			    0x0,
			    st_req->buf->data,
			    st_req->buf->len,
			    0x0,
			    st_req->buf->len,
			    error))
		return FALSE;
	if (vsz > 0) {
		if (!fu_memcpy_safe(buf, sizeof(buf), 0x4, v, vsz, 0x0, vsz, error))
			return FALSE;
	}

	if (!fu_hid_device_set_report(FU_HID_DEVICE(self),
				      0x00,
				      buf,
				      sizeof(buf),
				      timeout,
				      0,
				      error)) {
		g_prefix_error(error, "failed to send CMD %s: ", fu_bow_hid_cmd_to_string(cmd));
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
		g_prefix_error(error, "failed to recv CMD %s: ", fu_bow_hid_cmd_to_string(cmd));
		return FALSE;
	}
	st_rsp = fu_struct_bow_hid_header_parse(buf, sizeof(buf), 0x0, error);
	if (st_rsp == NULL)
		return FALSE;
	if (fu_struct_bow_hid_header_get_report_id(st_rsp) != BOW_HID_REPORT_ID ||
	    fu_struct_bow_hid_header_get_cmd(st_rsp) != cmd ||
	    fu_struct_bow_hid_header_get_tag(st_rsp) != FU_BOW_HID_TAG_RESPONSE) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "unexpected CMD %s response header %02x %02x %02x",
			    fu_bow_hid_cmd_to_string(cmd),
			    buf[0],
			    buf[1],
			    buf[2]);
		return FALSE;
	}
	if (fu_struct_bow_hid_header_get_len(st_rsp) > BOW_HID_MAX_VALUE) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "unexpected CMD %s response length %u",
			    fu_bow_hid_cmd_to_string(cmd),
			    fu_struct_bow_hid_header_get_len(st_rsp));
		return FALSE;
	}
	if (resp_v != NULL && fu_struct_bow_hid_header_get_len(st_rsp) > 0) {
		if (!fu_memcpy_safe(resp_v,
				    BOW_HID_MAX_VALUE,
				    0x0,
				    buf,
				    sizeof(buf),
				    0x4,
				    fu_struct_bow_hid_header_get_len(st_rsp),
				    error))
			return FALSE;
	}
	if (resp_vsz != NULL)
		*resp_vsz = fu_struct_bow_hid_header_get_len(st_rsp);
	return TRUE;
}

static gboolean
fu_bow_hid_device_request_cb(FuDevice *device, gpointer user_data, GError **error)
{
	FuBowHidDevice *self = FU_BOW_HID_DEVICE(device);
	FuBowHidRequestHelper *helper = (FuBowHidRequestHelper *)user_data;
	return fu_bow_hid_device_transact_once(self,
					       helper->cmd,
					       helper->v,
					       helper->vsz,
					       helper->resp_v,
					       helper->resp_vsz,
					       helper->timeout,
					       error);
}

static gboolean
fu_bow_hid_device_request(FuBowHidDevice *self,
			  FuBowHidCmd cmd,
			  const guint8 *v,
			  gsize vsz,
			  guint8 *resp_v,
			  gsize *resp_vsz,
			  guint timeout,
			  guint retries,
			  GError **error)
{
	FuBowHidRequestHelper helper = {
	    .cmd = cmd,
	    .v = v,
	    .vsz = vsz,
	    .resp_v = resp_v,
	    .resp_vsz = resp_vsz,
	    .timeout = timeout,
	};
	return fu_device_retry_full(FU_DEVICE(self),
				    fu_bow_hid_device_request_cb,
				    retries,
				    BOW_HID_RETRY_DELAY_MS,
				    &helper,
				    error);
}

static gboolean
fu_bow_hid_device_request_status(FuBowHidDevice *self,
				 FuBowHidCmd cmd,
				 const guint8 *v,
				 gsize vsz,
				 guint8 *resp_v,
				 gsize *resp_vsz,
				 guint timeout,
				 guint retries,
				 GError **error)
{
	if (!fu_bow_hid_device_request(self,
				       cmd,
				       v,
				       vsz,
				       resp_v,
				       resp_vsz,
				       timeout,
				       retries,
				       error))
		return FALSE;
	if (resp_vsz == NULL || *resp_vsz < 1) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "CMD %s empty status",
			    fu_bow_hid_cmd_to_string(cmd));
		return FALSE;
	}
	if (!fu_error_map_entry_to_gerror(resp_v[0],
					  status_errors,
					  G_N_ELEMENTS(status_errors),
					  error)) {
		g_prefix_error(error, "CMD %s: ", fu_bow_hid_cmd_to_string(cmd));
		return FALSE;
	}
	return TRUE;
}

static gboolean
fu_bow_hid_device_ensure_mcu_id(FuBowHidDevice *self, GError **error)
{
	guint8 resp[BOW_HID_MAX_VALUE] = {0};
	gsize respsz = 0;
	g_autofree gchar *mcu_id = NULL;

	if (!fu_bow_hid_device_request(self,
				       FU_BOW_HID_CMD_GET_MCU_ID,
				       NULL,
				       0,
				       resp,
				       &respsz,
				       BOW_HID_TIMEOUT_MS,
				       BOW_HID_RETRY_COUNT,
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
	fu_device_set_serial(FU_DEVICE(self), mcu_id);
	return TRUE;
}

static gboolean
fu_bow_hid_device_ensure_version(FuBowHidDevice *self, GError **error)
{
	guint8 resp[BOW_HID_MAX_VALUE] = {0};
	gsize respsz = 0;
	guint16 kb_ver = 0;

	if (!fu_bow_hid_device_request_status(self,
					      FU_BOW_HID_CMD_GET_KB_VERSION,
					      NULL,
					      0,
					      resp,
					      &respsz,
					      BOW_HID_TIMEOUT_MS,
					      BOW_HID_RETRY_COUNT,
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
	if (kb_ver == 0xFFFF) {
		fu_device_set_version_raw(FU_DEVICE(self), 0);
		return TRUE; /* no valid KB image */
	}

	/* 16-bit BCD version: high byte KB, low byte TP; bcdDevice is fixed and unused */
	fu_device_set_version_raw(FU_DEVICE(self), kb_ver);
	return TRUE;
}

static gboolean
fu_bow_hid_device_setup(FuDevice *device, GError **error)
{
	/* FuHidDevice->setup */
	if (!FU_DEVICE_CLASS(fu_bow_hid_device_parent_class)->setup(device, error))
		return FALSE;
	if (!fu_bow_hid_device_ensure_mcu_id(FU_BOW_HID_DEVICE(device), error))
		return FALSE;
	return fu_bow_hid_device_ensure_version(FU_BOW_HID_DEVICE(device), error);
}

static gboolean
fu_bow_hid_device_write_chunks(FuBowHidDevice *self,
			       FuChunkArray *chunks,
			       FuProgress *progress,
			       GError **error)
{
	guint8 resp[BOW_HID_MAX_VALUE] = {0};
	gsize respsz = 0;

	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_set_steps(progress, fu_chunk_array_length(chunks));
	for (guint i = 0; i < fu_chunk_array_length(chunks); i++) {
		g_autoptr(FuChunk) chk = NULL;
		guint8 req[4 + BOW_HID_DATA_CHUNK_SIZE] = {0};
		gsize chunksz;
		guint32 address;

		chk = fu_chunk_array_index(chunks, i, error);
		if (chk == NULL)
			return FALSE;
		chunksz = fu_chunk_get_data_sz(chk);
		address = fu_chunk_get_address(chk);
		fu_memwrite_uint32(req, address, G_LITTLE_ENDIAN);
		if (!fu_memcpy_safe(req + 4,
				    sizeof(req) - 4,
				    0x0,
				    fu_chunk_get_data(chk),
				    chunksz,
				    0x0,
				    chunksz,
				    error))
			return FALSE;
		if (!fu_bow_hid_device_request_status(self,
						      FU_BOW_HID_CMD_IAP_DATA,
						      req,
						      4 + chunksz,
						      resp,
						      &respsz,
						      BOW_HID_TIMEOUT_MS,
						      BOW_HID_RETRY_COUNT,
						      error)) {
			g_prefix_error(error, "IAP_DATA failed at offset 0x%x: ", address);
			return FALSE;
		}
		fu_progress_step_done(progress);
	}
	return TRUE;
}

static gboolean
fu_bow_hid_device_verify(FuBowHidDevice *self, GError **error)
{
	guint8 resp[BOW_HID_MAX_VALUE] = {0};
	gsize respsz = 0;
	guint32 wbfw_error_raw = 0;
	gint32 wbfw_error;

	if (!fu_bow_hid_device_request(self,
				       FU_BOW_HID_CMD_IAP_VERIFY,
				       NULL,
				       0,
				       resp,
				       &respsz,
				       BOW_HID_TIMEOUT_MS,
				       BOW_HID_RETRY_COUNT,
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
	if (!fu_error_map_entry_to_gerror(resp[0],
					  status_errors,
					  G_N_ELEMENTS(status_errors),
					  error)) {
		g_prefix_error(error, "IAP_VERIFY: ");
		return FALSE;
	}
	if (!fu_memread_uint32_safe(resp, respsz, 2, &wbfw_error_raw, G_LITTLE_ENDIAN, error))
		return FALSE;
	wbfw_error = (gint32)wbfw_error_raw;
	if (!fu_error_map_entry_to_gerror((guint)wbfw_error,
					  wbfw_errors,
					  G_N_ELEMENTS(wbfw_errors),
					  error)) {
		g_prefix_error(error, "IAP_VERIFY: ");
		return FALSE;
	}
	return TRUE;
}

static gboolean
fu_bow_hid_device_write_firmware(FuDevice *device,
				 FuFirmware *firmware,
				 FuProgress *progress,
				 FwupdInstallFlags flags,
				 GError **error)
{
	FuBowHidDevice *self = FU_BOW_HID_DEVICE(device);
	guint8 resp[BOW_HID_MAX_VALUE] = {0};
	gsize respsz = 0;
	g_autoptr(FuInputStream) stream = NULL;
	g_autoptr(FuChunkArray) chunks = NULL;

	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 1, "iap-unlock");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 94, "iap-data");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 1, "iap-update");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 1, "iap-verify");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 3, "iap-restart");

	stream = fu_firmware_get_stream(firmware, error);
	if (stream == NULL)
		return FALSE;
	chunks = fu_chunk_array_new_from_stream(stream,
						FU_CHUNK_ADDR_OFFSET_NONE,
						FU_CHUNK_PAGESZ_NONE,
						BOW_HID_DATA_CHUNK_SIZE,
						error);
	if (chunks == NULL)
		return FALSE;

	/* step 1: IAP_UNLOCK -- erases the whole BK region, never retry */
	if (!fu_bow_hid_device_request_status(self,
					      FU_BOW_HID_CMD_IAP_UNLOCK,
					      (const guint8 *)"bkw",
					      3,
					      resp,
					      &respsz,
					      BOW_HID_TIMEOUT_UNLOCK_MS,
					      1,
					      error))
		return FALSE;
	fu_progress_step_done(progress);

	/* step 2: IAP_DATA */
	if (!fu_bow_hid_device_write_chunks(self, chunks, fu_progress_get_child(progress), error))
		return FALSE;
	fu_progress_step_done(progress);

	/* step 3: IAP_UPDATE */
	if (!fu_bow_hid_device_request_status(self,
					      FU_BOW_HID_CMD_IAP_UPDATE,
					      NULL,
					      0,
					      resp,
					      &respsz,
					      BOW_HID_TIMEOUT_MS,
					      BOW_HID_RETRY_COUNT,
					      error))
		return FALSE;
	fu_progress_step_done(progress);

	/* step 4: IAP_VERIFY -- on failure never send IAP_RESTART */
	if (!fu_bow_hid_device_verify(self, error))
		return FALSE;
	fu_progress_step_done(progress);

	/* step 5: IAP_RESTART -- device disconnects immediately afterwards */
	if (!fu_bow_hid_device_request_status(self,
					      FU_BOW_HID_CMD_IAP_RESTART,
					      (const guint8 *)"dfu",
					      3,
					      resp,
					      &respsz,
					      BOW_HID_TIMEOUT_MS,
					      1,
					      error))
		return FALSE;
	fu_progress_step_done(progress);
	return TRUE;
}

static gboolean
fu_bow_hid_device_attach(FuDevice *device, FuProgress *progress, GError **error)
{
	fu_device_add_flag(device, FWUPD_DEVICE_FLAG_WAIT_FOR_REPLUG);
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
	fu_hid_device_add_flag(FU_HID_DEVICE(self), FU_HID_DEVICE_FLAG_USE_INTERRUPT_TRANSFER);
	fu_hid_device_add_flag(FU_HID_DEVICE(self), FU_HID_DEVICE_FLAG_AUTODETECT_EPS);
	fu_hid_device_set_interface(FU_HID_DEVICE(self), BOW_HID_IFACE);
	fu_hid_device_set_ep_addr_in(FU_HID_DEVICE(self), BOW_HID_EP_IN);
	fu_hid_device_set_ep_addr_out(FU_HID_DEVICE(self), BOW_HID_EP_OUT);
	fu_device_set_name(FU_DEVICE(self), "Trackpad Keyboard (HID)");
	fu_device_add_icon(FU_DEVICE(self), FU_DEVICE_ICON_INPUT_KEYBOARD);
	fu_device_add_protocol(FU_DEVICE(self), "cn.bow.hid");
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_UPDATABLE);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_UNSIGNED_PAYLOAD);
	fu_device_set_remove_delay(FU_DEVICE(self), FU_DEVICE_REMOVE_DELAY_RE_ENUMERATE);
	fu_device_set_version_format(FU_DEVICE(self), FWUPD_VERSION_FORMAT_BCD);
	fu_device_set_firmware_size_min(FU_DEVICE(self), BOW_HID_INFO_SIZE);
	fu_device_set_firmware_size_max(FU_DEVICE(self), BOW_HID_MAX_SIZE);
	fu_device_set_firmware_gtype(FU_DEVICE(self), FU_TYPE_BOW_HID_FIRMWARE);
}

static void
fu_bow_hid_device_class_init(FuBowHidDeviceClass *klass)
{
	FuDeviceClass *device_class = FU_DEVICE_CLASS(klass);
	device_class->setup = fu_bow_hid_device_setup;
	device_class->write_firmware = fu_bow_hid_device_write_firmware;
	device_class->attach = fu_bow_hid_device_attach;
	device_class->reload = fu_bow_hid_device_reload;
	device_class->set_progress = fu_bow_hid_device_set_progress;
}
