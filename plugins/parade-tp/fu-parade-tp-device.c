/*
 * Copyright 2026 Ruvim Piholyuk <ruvim.piholyuk@paradetech.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-parade-tp-common.h"
#include "fu-parade-tp-device.h"
#include "fu-parade-tp-firmware.h"
#include "fu-parade-tp-image.h"
#include "fu-parade-tp-struct.h"

#define FU_PARADE_TP_PIP_READ_REPORTS_MAX 1000

#define FU_PARADE_TP_REPORT_SIZE_MAX	   0x200
#define FU_PARADE_TP_PIP_READ_TIMEOUT	   1000
#define FU_PARADE_TP_PIP_LONG_READ_TIMEOUT 7000
#define FU_PARADE_TP_PIP_RSP_LEN_OFFSET	   2

#define FU_PARADE_TP_PIP_STITCH_REPORTS_MAX 10

#define FU_PARADE_TP_PIP_STATUS_EXEC_BIT	       0x01
#define FU_PARADE_TP_PIP_STATUS_ACTIVE_PROCESSOR_MASK  0x06
#define FU_PARADE_TP_PIP_STATUS_ACTIVE_PROCESSOR_SHIFT 1

#define FU_PARADE_TP_WRITE_PACKET_MAX_SIZE 224

#define FU_PARADE_TP_POLL_STATE_ATTEMPTS 10
#define FU_PARADE_TP_DETECT_STATE_DELAY	 100

#define FU_PARADE_TP_DEVICE_FLAG_CALIBRATE	   "calibrate"
#define FU_PARADE_TP_DEVICE_FLAG_FILE_HANDLE_VALID "file-handle-valid"

struct _FuParadeTpDevice {
	FuHidrawDevice parent_instance;
	guint8 seq;
	FuParadeTpFileId file_id;
	FuParadeTpFileHandle file_handle;
	FuParadeTpDutState dut_state;
	guint16 ttpid;
};

typedef struct {
	gint64 deadline;
	GByteArray *buf;
} FuParadeTpReadHelper;

G_DEFINE_TYPE(FuParadeTpDevice, fu_parade_tp_device, FU_TYPE_HIDRAW_DEVICE)

static gboolean
fu_parade_tp_device_pip_send(FuParadeTpDevice *self,
			     FuParadeTpPipCmd cmd_id,
			     GByteArray *payload,
			     GError **error)
{
	g_autoptr(FuStructParadeTpPipCmdHdr) st = fu_struct_parade_tp_pip_cmd_hdr_new();
	gsize payloadsz = payload != NULL ? payload->len : 0;
	gsize totalsz = st->buf->len + payloadsz + sizeof(guint16);

	if (totalsz > FU_PARADE_TP_REPORT_SIZE_MAX) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "PIP command too large: 0x%x bytes",
			    (guint)totalsz);
		return FALSE;
	}

	self->seq = (self->seq + 1) & FU_PARADE_TP_PIP_HDR_SEQ_MASK;
	fu_struct_parade_tp_pip_cmd_hdr_set_report_id(st, FU_PARADE_TP_REPORT_ID_PIP_CMD);
	fu_struct_parade_tp_pip_cmd_hdr_set_payload_len(st, totalsz - 1);
	fu_struct_parade_tp_pip_cmd_hdr_set_seq_tag(st, self->seq | FU_PARADE_TP_PIP_HDR_TAG_BIT);
	fu_struct_parade_tp_pip_cmd_hdr_set_cmd(st, cmd_id & FU_PARADE_TP_PIP_HDR_CMD_ID_MASK);
	if (payload != NULL)
		g_byte_array_append(st->buf, payload->data, payload->len);

	fu_byte_array_append_uint16(
	    st->buf,
	    fu_crc16(FU_CRC_KIND_B16_CCITT_FALSE, st->buf->data + 1, st->buf->len - 1),
	    G_BIG_ENDIAN);

	return fu_hidraw_device_set_report(FU_HIDRAW_DEVICE(self),
					   st->buf->data,
					   st->buf->len,
					   FU_IO_CHANNEL_FLAG_FLUSH_INPUT,
					   error);
}

static gboolean
fu_parade_tp_device_pip_read_report_cb(FuDevice *device, gpointer user_data, GError **error)
{
	FuParadeTpDevice *self = FU_PARADE_TP_DEVICE(device);
	FuParadeTpReadHelper *helper = (FuParadeTpReadHelper *)user_data;
	gsize bytes_read = 0;
	gint64 remaining_ms = (helper->deadline - g_get_monotonic_time()) / G_TIME_SPAN_MILLISECOND;
	g_autoptr(GByteArray) buf = g_byte_array_new();

	if (remaining_ms <= 0)
		return TRUE;
	fu_byte_array_set_size(buf, FU_PARADE_TP_REPORT_SIZE_MAX, 0x0);
	if (!fu_udev_device_read(FU_UDEV_DEVICE(self),
				 buf->data,
				 buf->len,
				 &bytes_read,
				 (guint)remaining_ms,
				 FU_IO_CHANNEL_FLAG_SINGLE_SHOT,
				 error))
		return FALSE;
	g_byte_array_set_size(buf, bytes_read);
	if (buf->len == 0 || buf->data[0] != FU_PARADE_TP_REPORT_ID_SOLICITED_RSP) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_BUSY,
			    "ignoring input report 0x%02x",
			    buf->len > 0 ? buf->data[0] : 0x0u);
		return FALSE;
	}
	fu_dump_raw(G_LOG_DOMAIN, "PipRsp", buf->data, buf->len);
	helper->buf = g_steal_pointer(&buf);
	return TRUE;
}

static GByteArray *
fu_parade_tp_device_pip_read_report(FuParadeTpDevice *self, gint64 deadline, GError **error)
{
	FuParadeTpReadHelper helper = {.deadline = deadline, .buf = NULL};
	g_autoptr(GByteArray) buf = NULL;

	if (!fu_device_retry(FU_DEVICE(self),
			     fu_parade_tp_device_pip_read_report_cb,
			     FU_PARADE_TP_PIP_READ_REPORTS_MAX,
			     &helper,
			     error))
		return NULL;
	buf = g_steal_pointer(&helper.buf);
	if (buf == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_TIMED_OUT,
				    "timed out waiting for PIP response");
		return NULL;
	}
	if (buf->len < 2) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "PIP report too short: 0x%x bytes",
			    buf->len);
		return NULL;
	}
	return g_steal_pointer(&buf);
}

static GByteArray *
fu_parade_tp_device_pip_read(FuParadeTpDevice *self, gint64 deadline, GError **error)
{
	g_autoptr(GByteArray) stitched = g_byte_array_new();

	for (guint i = 0; i < FU_PARADE_TP_PIP_STITCH_REPORTS_MAX; i++) {
		guint8 flags;
		g_autoptr(GByteArray) buf = NULL;

		buf = fu_parade_tp_device_pip_read_report(self, deadline, error);
		if (buf == NULL)
			return NULL;
		flags = buf->data[1];
		if (i == 0) {
			if ((flags & FU_PARADE_TP_REPORT_FLAG_FRPT) == 0) {
				g_set_error_literal(error,
						    FWUPD_ERROR,
						    FWUPD_ERROR_INVALID_DATA,
						    "expected first report, got a continuation");
				return NULL;
			}
			g_byte_array_append(stitched, buf->data, buf->len);
		} else {
			if (flags & FU_PARADE_TP_REPORT_FLAG_FRPT) {
				g_set_error(error,
					    FWUPD_ERROR,
					    FWUPD_ERROR_INVALID_DATA,
					    "unexpected first report at index %u",
					    i);
				return NULL;
			}
			g_byte_array_append(stitched, buf->data + 2, buf->len - 2);
		}
		if ((flags & FU_PARADE_TP_REPORT_FLAG_MRPT) == 0) {
			if (i > 0)
				g_debug("stitched %u reports into 0x%x bytes",
					i + 1,
					stitched->len);
			return g_steal_pointer(&stitched);
		}
	}
	g_set_error(error,
		    FWUPD_ERROR,
		    FWUPD_ERROR_INVALID_DATA,
		    "PIP response still incomplete after %u reports",
		    (guint)FU_PARADE_TP_PIP_STITCH_REPORTS_MAX);
	return NULL;
}

static gboolean
fu_parade_tp_device_pip_verify(FuParadeTpDevice *self,
			       GByteArray *buf,
			       FuParadeTpPipCmd cmd_id,
			       GError **error)
{
	guint8 cmd;
	guint8 seq;
	guint8 status;
	gsize end = FU_PARADE_TP_PIP_RSP_LEN_OFFSET;
	guint16 crc_expected = 0;
	guint16 crc_actual;
	g_autoptr(FuStructParadeTpPipRspHdr) st = NULL;

	st = fu_struct_parade_tp_pip_rsp_hdr_parse(buf->data, buf->len, 0x0, error);
	if (st == NULL)
		return FALSE;

	end += fu_struct_parade_tp_pip_rsp_hdr_get_payload_len(st);
	if (end > buf->len || end < FU_STRUCT_PARADE_TP_PIP_RSP_HDR_SIZE + sizeof(guint16)) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "PIP payload length 0x%x invalid for report of 0x%x bytes",
			    fu_struct_parade_tp_pip_rsp_hdr_get_payload_len(st),
			    buf->len);
		return FALSE;
	}

	if (!fu_memread_uint16_safe(buf->data,
				    buf->len,
				    end - sizeof(guint16),
				    &crc_expected,
				    G_BIG_ENDIAN,
				    error))
		return FALSE;

	crc_actual = fu_crc16(FU_CRC_KIND_B16_CCITT_FALSE,
			      buf->data + FU_PARADE_TP_PIP_RSP_LEN_OFFSET,
			      end - FU_PARADE_TP_PIP_RSP_LEN_OFFSET - sizeof(guint16));
	if (crc_actual != crc_expected) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "PIP CRC 0x%04x, expected 0x%04x",
			    crc_actual,
			    crc_expected);
		return FALSE;
	}

	cmd = fu_struct_parade_tp_pip_rsp_hdr_get_cmd(st);
	if ((cmd & FU_PARADE_TP_PIP_HDR_RESP_BIT) == 0) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "response bit not set");
		return FALSE;
	}

	seq = fu_struct_parade_tp_pip_rsp_hdr_get_seq_tag(st) & FU_PARADE_TP_PIP_HDR_SEQ_MASK;
	if (seq != self->seq) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "response sequence %u, expected %u",
			    seq,
			    self->seq);
		return FALSE;
	}

	status = fu_struct_parade_tp_pip_rsp_hdr_get_status(st);
	if (status != 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "device returned status 0x%02x",
			    status);
		return FALSE;
	}

	if ((cmd & FU_PARADE_TP_PIP_HDR_CMD_ID_MASK) != cmd_id) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "response for command 0x%02x, expected 0x%02x",
			    (guint)(cmd & FU_PARADE_TP_PIP_HDR_CMD_ID_MASK),
			    (guint)cmd_id);
		return FALSE;
	}

	g_byte_array_set_size(buf, end);
	return TRUE;
}

static GByteArray *
fu_parade_tp_device_pip_cmd_full(FuParadeTpDevice *self,
				 FuParadeTpPipCmd cmd_id,
				 guint timeout_ms,
				 GByteArray *payload,
				 GError **error)
{
	gint64 deadline;
	g_autoptr(GByteArray) buf = NULL;

	if (!fu_parade_tp_device_pip_send(self, cmd_id, payload, error)) {
		g_prefix_error(error,
			       "failed to send %s: ",
			       fu_parade_tp_pip_cmd_to_string(cmd_id));
		return NULL;
	}

	deadline = g_get_monotonic_time() + ((gint64)timeout_ms * G_TIME_SPAN_MILLISECOND);
	buf = fu_parade_tp_device_pip_read(self, deadline, error);
	if (buf == NULL) {
		g_prefix_error(error,
			       "failed to read %s: ",
			       fu_parade_tp_pip_cmd_to_string(cmd_id));
		return NULL;
	}

	if (!fu_parade_tp_device_pip_verify(self, buf, cmd_id, error)) {
		g_prefix_error(error, "invalid %s: ", fu_parade_tp_pip_cmd_to_string(cmd_id));
		return NULL;
	}
	return g_steal_pointer(&buf);
}

static GByteArray *
fu_parade_tp_device_pip_cmd(FuParadeTpDevice *self,
			    FuParadeTpPipCmd cmd_id,
			    GByteArray *payload,
			    GError **error)
{
	return fu_parade_tp_device_pip_cmd_full(self,
						cmd_id,
						FU_PARADE_TP_PIP_READ_TIMEOUT,
						payload,
						error);
}

static FuStructParadeTpPipRspStatus *
fu_parade_tp_device_pip_status(FuParadeTpDevice *self, GError **error)
{
	g_autoptr(GByteArray) buf = NULL;

	buf = fu_parade_tp_device_pip_cmd(self, FU_PARADE_TP_PIP_CMD_STATUS, NULL, error);
	if (buf == NULL)
		return NULL;
	return fu_struct_parade_tp_pip_rsp_status_parse(buf->data, buf->len, 0x0, error);
}

static gboolean
fu_parade_tp_device_pip_switch_image(FuParadeTpDevice *self, guint8 image_id, GError **error)
{
	g_autoptr(FuStructParadeTpPipCmdSwitchImage) st_req =
	    fu_struct_parade_tp_pip_cmd_switch_image_new();

	fu_struct_parade_tp_pip_cmd_switch_image_set_image_id(st_req, image_id);
	if (!fu_parade_tp_device_pip_send(self,
					  FU_PARADE_TP_PIP_CMD_SWITCH_IMAGE,
					  st_req->buf,
					  error))
		return FALSE;

	fu_device_sleep(FU_DEVICE(self), FU_PARADE_TP_DETECT_STATE_DELAY);
	return TRUE;
}

static FuStructParadeTpPipRspVersion *
fu_parade_tp_device_pip_version(FuParadeTpDevice *self, GError **error)
{
	g_autoptr(GByteArray) buf = NULL;

	buf = fu_parade_tp_device_pip_cmd(self, FU_PARADE_TP_PIP_CMD_VERSION, NULL, error);
	if (buf == NULL)
		return NULL;
	return fu_struct_parade_tp_pip_rsp_version_parse(buf->data, buf->len, 0x0, error);
}

static gboolean
fu_parade_tp_device_pip_file_open(FuParadeTpDevice *self,
				  FuParadeTpFileId file_id,
				  FuParadeTpFileHandle *file_handle,
				  GError **error)
{
	g_autoptr(FuStructParadeTpPipCmdFileOpen) st_req =
	    fu_struct_parade_tp_pip_cmd_file_open_new();
	g_autoptr(FuStructParadeTpPipRspFileOpen) st_rsp = NULL;
	g_autoptr(GByteArray) buf = NULL;

	fu_struct_parade_tp_pip_cmd_file_open_set_file_id(st_req, file_id);
	buf = fu_parade_tp_device_pip_cmd(self, FU_PARADE_TP_PIP_CMD_FILE_OPEN, st_req->buf, error);
	if (buf == NULL)
		return FALSE;
	st_rsp = fu_struct_parade_tp_pip_rsp_file_open_parse(buf->data, buf->len, 0x0, error);
	if (st_rsp == NULL)
		return FALSE;
	*file_handle = fu_struct_parade_tp_pip_rsp_file_open_get_file_handle(st_rsp);
	return TRUE;
}

static gboolean
fu_parade_tp_device_pip_file_close(FuParadeTpDevice *self,
				   FuParadeTpFileHandle file_handle,
				   GError **error)
{
	g_autoptr(FuStructParadeTpPipCmdFileClose) st_req =
	    fu_struct_parade_tp_pip_cmd_file_close_new();
	g_autoptr(GByteArray) buf = NULL;

	fu_struct_parade_tp_pip_cmd_file_close_set_file_handle(st_req, file_handle);
	buf =
	    fu_parade_tp_device_pip_cmd(self, FU_PARADE_TP_PIP_CMD_FILE_CLOSE, st_req->buf, error);
	return buf != NULL;
}

static gboolean
fu_parade_tp_device_pip_file_write(FuParadeTpDevice *self,
				   FuParadeTpFileHandle file_handle,
				   const guint8 *data,
				   gsize datasz,
				   GError **error)
{
	g_autoptr(FuStructParadeTpPipCmdFileWrite) st_req =
	    fu_struct_parade_tp_pip_cmd_file_write_new();
	g_autoptr(GByteArray) buf = NULL;

	fu_struct_parade_tp_pip_cmd_file_write_set_file_handle(st_req, file_handle);
	g_byte_array_append(st_req->buf, data, datasz);
	buf =
	    fu_parade_tp_device_pip_cmd(self, FU_PARADE_TP_PIP_CMD_FILE_WRITE, st_req->buf, error);
	return buf != NULL;
}

static gboolean
fu_parade_tp_device_pip_file_erase_file(FuParadeTpDevice *self,
					FuParadeTpFileHandle file_handle,
					GError **error)
{
	g_autoptr(GByteArray) buf = NULL;
	g_autoptr(FuStructParadeTpPipCmdFileEraseFile) st_req =
	    fu_struct_parade_tp_pip_cmd_file_erase_file_new();
	fu_struct_parade_tp_pip_cmd_file_erase_file_set_file_handle(st_req, file_handle);
	fu_struct_parade_tp_pip_cmd_file_erase_file_set_ioctl_code(
	    st_req,
	    FU_PARADE_TP_FILE_IOCTL_ERASE_FILE);
	buf = fu_parade_tp_device_pip_cmd_full(self,
					       FU_PARADE_TP_PIP_CMD_FILE_IOCTL,
					       FU_PARADE_TP_PIP_LONG_READ_TIMEOUT,
					       st_req->buf,
					       error);
	return buf != NULL;
}

static gboolean
fu_parade_tp_device_pip_file_seek_pointer(FuParadeTpDevice *self,
					  FuParadeTpFileHandle file_handle,
					  guint32 read_pointer,
					  guint32 write_pointer,
					  GError **error)
{
	g_autoptr(GByteArray) buf = NULL;
	g_autoptr(FuStructParadeTpPipCmdFileSeekPointer) st_req =
	    fu_struct_parade_tp_pip_cmd_file_seek_pointer_new();
	fu_struct_parade_tp_pip_cmd_file_seek_pointer_set_file_handle(st_req, file_handle);
	fu_struct_parade_tp_pip_cmd_file_seek_pointer_set_ioctl_code(
	    st_req,
	    FU_PARADE_TP_FILE_IOCTL_SEEK_FILE_POINTERS);
	fu_struct_parade_tp_pip_cmd_file_seek_pointer_set_read_pointer(st_req, read_pointer);
	fu_struct_parade_tp_pip_cmd_file_seek_pointer_set_write_pointer(st_req, write_pointer);
	buf =
	    fu_parade_tp_device_pip_cmd(self, FU_PARADE_TP_PIP_CMD_FILE_IOCTL, st_req->buf, error);
	return buf != NULL;
}

static gboolean
fu_parade_tp_device_pip_file_stats(FuParadeTpDevice *self,
				   FuParadeTpFileHandle file_handle,
				   guint32 *address,
				   guint32 *size,
				   GError **error)
{
	g_autoptr(FuStructParadeTpPipCmdFileIoctl) st_req =
	    fu_struct_parade_tp_pip_cmd_file_ioctl_new();
	g_autoptr(FuStructParadeTpPipRspFileStats) st_rsp = NULL;
	g_autoptr(GByteArray) buf = NULL;

	fu_struct_parade_tp_pip_cmd_file_ioctl_set_file_handle(st_req, file_handle);
	fu_struct_parade_tp_pip_cmd_file_ioctl_set_ioctl_code(st_req,
							      FU_PARADE_TP_FILE_IOCTL_FILE_STATS);
	buf =
	    fu_parade_tp_device_pip_cmd(self, FU_PARADE_TP_PIP_CMD_FILE_IOCTL, st_req->buf, error);
	if (buf == NULL)
		return FALSE;

	st_rsp = fu_struct_parade_tp_pip_rsp_file_stats_parse(buf->data, buf->len, 0x0, error);
	if (st_rsp == NULL)
		return FALSE;

	*address = fu_struct_parade_tp_pip_rsp_file_stats_get_address(st_rsp);
	*size = fu_struct_parade_tp_pip_rsp_file_stats_get_size(st_rsp);
	return TRUE;
}

static gboolean
fu_parade_tp_device_pip_init_baselines(FuParadeTpDevice *self, GError **error)
{
	g_autoptr(FuStructParadeTpPipCmdInitBaselines) st_req =
	    fu_struct_parade_tp_pip_cmd_init_baselines_new();
	g_autoptr(GByteArray) buf = NULL;

	fu_struct_parade_tp_pip_cmd_init_baselines_set_data_id_mask(st_req, 0xFF);
	buf = fu_parade_tp_device_pip_cmd(self,
					  FU_PARADE_TP_PIP_CMD_INITIALIZE_BASELINES,
					  st_req->buf,
					  error);
	return buf != NULL;
}

static gboolean
fu_parade_tp_device_pip_calibrate(FuParadeTpDevice *self, GError **error)
{
	g_autoptr(FuStructParadeTpPipCmdCalibrate) st_req =
	    fu_struct_parade_tp_pip_cmd_calibrate_new();
	g_autoptr(GByteArray) buf = NULL;

	fu_struct_parade_tp_pip_cmd_calibrate_set_calibration_mode(st_req, 0);
	fu_struct_parade_tp_pip_cmd_calibrate_set_data_0(st_req, 0);
	fu_struct_parade_tp_pip_cmd_calibrate_set_data_1(st_req, 0);
	fu_struct_parade_tp_pip_cmd_calibrate_set_data_2(st_req, 0);
	buf = fu_parade_tp_device_pip_cmd_full(self,
					       FU_PARADE_TP_PIP_CMD_CALIBRATE,
					       FU_PARADE_TP_PIP_LONG_READ_TIMEOUT,
					       st_req->buf,
					       error);
	return buf != NULL;
}

static FuStructParadeTpPipRspGetSysInfo *
fu_parade_tp_device_pip_get_sys_info(FuParadeTpDevice *self, GError **error)
{
	g_autoptr(GByteArray) buf = NULL;

	buf = fu_parade_tp_device_pip_cmd(self, FU_PARADE_TP_PIP_CMD_GET_SYS_INFO, NULL, error);
	if (buf == NULL)
		return NULL;
	return fu_struct_parade_tp_pip_rsp_get_sys_info_parse(buf->data, buf->len, 0x0, error);
}

static gboolean
fu_parade_tp_device_pip_suspend_scan(FuParadeTpDevice *self, GError **error)
{
	g_autoptr(GByteArray) buf = NULL;
	buf = fu_parade_tp_device_pip_cmd(self, FU_PARADE_TP_PIP_CMD_SUSPEND_SCANNING, NULL, error);
	return buf != NULL;
}

static gboolean
fu_parade_tp_device_pip_resume_scan(FuParadeTpDevice *self, GError **error)
{
	g_autoptr(GByteArray) buf = NULL;
	buf = fu_parade_tp_device_pip_cmd(self, FU_PARADE_TP_PIP_CMD_RESUME_SCANNING, NULL, error);
	return buf != NULL;
}

static gboolean
fu_parade_tp_device_detect_dut_state(FuParadeTpDevice *self, GError **error)
{
	guint8 active_processor;
	guint8 fw_category;
	guint8 sys_mode;
	g_autoptr(FuStructParadeTpPipRspStatus) st_status = NULL;
	g_autoptr(FuStructParadeTpPipRspVersion) st_version = NULL;

	self->dut_state = FU_PARADE_TP_DUT_STATE_INVALID;

	st_status = fu_parade_tp_device_pip_status(self, error);
	if (st_status == NULL)
		return FALSE;

	st_version = fu_parade_tp_device_pip_version(self, error);
	if (st_version == NULL)
		return FALSE;

	active_processor = (fu_struct_parade_tp_pip_rsp_status_get_exec_flags(st_status) &
			    FU_PARADE_TP_PIP_STATUS_ACTIVE_PROCESSOR_MASK) >>
			   FU_PARADE_TP_PIP_STATUS_ACTIVE_PROCESSOR_SHIFT;
	fw_category = fu_struct_parade_tp_pip_rsp_version_get_fw_category(st_version);
	sys_mode = fu_struct_parade_tp_pip_rsp_status_get_sys_mode(st_status);

	if (active_processor != FU_PARADE_TP_ACTIVE_PROCESSOR_PRIMARY) {
		g_debug("device running on AUX MCU");
		if (fw_category == FU_PARADE_TP_FW_CAT_ID_UTILITY_FW) {
			self->dut_state = FU_PARADE_TP_DUT_STATE_AUX_UTILITY;
		} else if (fw_category == FU_PARADE_TP_FW_CAT_ID_PROGRAMMER_FW ||
			   fw_category == FU_PARADE_TP_FW_CAT_ID_BOOTLOADER_FW) {
			self->dut_state = FU_PARADE_TP_DUT_STATE_AUX_PROGRAMMER;
		} else {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "unexpected firmware category 0x%x on AUX MCU",
				    fw_category);
			return FALSE;
		}
		return TRUE;
	}

	switch (fw_category) {
	case FU_PARADE_TP_FW_CAT_ID_TOUCH_FW:
		switch (sys_mode) {
		case FU_PARADE_TP_SYS_MODE_BOOT:
			self->dut_state = FU_PARADE_TP_DUT_STATE_TP_FW_BOOT;
			break;
		case FU_PARADE_TP_SYS_MODE_ACTIVE:
			self->dut_state = FU_PARADE_TP_DUT_STATE_TP_FW_ACTIVE;
			break;
		case FU_PARADE_TP_SYS_MODE_DEEP_SLEEP:
			self->dut_state = FU_PARADE_TP_DUT_STATE_TP_FW_DEEP_SLEEP;
			break;
		case FU_PARADE_TP_SYS_MODE_TEST:
			self->dut_state = FU_PARADE_TP_DUT_STATE_TP_FW_TEST;
			break;
		case FU_PARADE_TP_SYS_MODE_DEEP_STANDBY:
			self->dut_state = FU_PARADE_TP_DUT_STATE_TP_FW_DEEP_STANDBY;
			break;
		default:
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "unexpected system mode 0x%x",
				    sys_mode);
			return FALSE;
		}
		break;

	case FU_PARADE_TP_FW_CAT_ID_BOOTLOADER_FW:
	case FU_PARADE_TP_FW_CAT_ID_PROGRAMMER_FW:
		self->dut_state = FU_PARADE_TP_DUT_STATE_HID_LOADER;
		break;

	default:
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "unexpected firmware category 0x%x",
			    fw_category);
		return FALSE;
	}

	return TRUE;
}

static gboolean
fu_parade_tp_device_wait_for_loader_cb(FuDevice *device, gpointer user_data, GError **error)
{
	FuParadeTpDevice *self = FU_PARADE_TP_DEVICE(device);

	if (!fu_parade_tp_device_detect_dut_state(self, error))
		return FALSE;

	if (self->dut_state != FU_PARADE_TP_DUT_STATE_HID_LOADER) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_BUSY,
			    "DUT state is still %s",
			    fu_parade_tp_dut_state_to_string(self->dut_state));
		return FALSE;
	}

	return TRUE;
}

static gboolean
fu_parade_tp_device_wait_for_app_cb(FuDevice *device, gpointer user_data, GError **error)
{
	FuParadeTpDevice *self = FU_PARADE_TP_DEVICE(device);

	if (!fu_parade_tp_device_detect_dut_state(self, error))
		return FALSE;

	if (self->dut_state == FU_PARADE_TP_DUT_STATE_HID_LOADER ||
	    self->dut_state == FU_PARADE_TP_DUT_STATE_TP_FW_BOOT ||
	    self->dut_state == FU_PARADE_TP_DUT_STATE_INVALID) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_BUSY,
			    "DUT state is still %s",
			    fu_parade_tp_dut_state_to_string(self->dut_state));
		return FALSE;
	}

	return TRUE;
}

static gboolean
fu_parade_tp_device_wait_for_exit_aux_cb(FuDevice *device, gpointer user_data, GError **error)
{
	FuParadeTpDevice *self = FU_PARADE_TP_DEVICE(device);

	if (!fu_parade_tp_device_detect_dut_state(self, error))
		return FALSE;

	if (self->dut_state == FU_PARADE_TP_DUT_STATE_AUX_UTILITY ||
	    self->dut_state == FU_PARADE_TP_DUT_STATE_AUX_PROGRAMMER ||
	    self->dut_state == FU_PARADE_TP_DUT_STATE_INVALID) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_BUSY,
			    "DUT state is still %s",
			    fu_parade_tp_dut_state_to_string(self->dut_state));
		return FALSE;
	}

	return TRUE;
}

static gboolean
fu_parade_tp_device_exit_hid_loader(FuParadeTpDevice *self, GError **error)
{
	if (self->dut_state != FU_PARADE_TP_DUT_STATE_HID_LOADER &&
	    self->dut_state != FU_PARADE_TP_DUT_STATE_TP_FW_BOOT) {
		return TRUE;
	}

	self->dut_state = FU_PARADE_TP_DUT_STATE_INVALID;
	if (!fu_parade_tp_device_pip_switch_image(self,
						  FU_PARADE_TP_PIP_IMAGE_ID_APPLICATION,
						  error)) {
		return FALSE;
	}

	if (!fu_device_retry_full(FU_DEVICE(self),
				  fu_parade_tp_device_wait_for_app_cb,
				  FU_PARADE_TP_POLL_STATE_ATTEMPTS,
				  FU_PARADE_TP_DETECT_STATE_DELAY,
				  NULL,
				  error)) {
		g_prefix_error_literal(error, "failed to leave bootloader: ");
		return FALSE;
	}

	return TRUE;
}

static gboolean
fu_parade_tp_device_exit_aux_mcu(FuParadeTpDevice *self, GError **error)
{
	if (self->dut_state != FU_PARADE_TP_DUT_STATE_AUX_UTILITY &&
	    self->dut_state != FU_PARADE_TP_DUT_STATE_AUX_PROGRAMMER) {
		return TRUE;
	}

	if (!fu_device_retry_full(FU_DEVICE(self),
				  fu_parade_tp_device_wait_for_exit_aux_cb,
				  FU_PARADE_TP_POLL_STATE_ATTEMPTS,
				  FU_PARADE_TP_DETECT_STATE_DELAY,
				  NULL,
				  error)) {
		g_prefix_error_literal(error, "failed to leave aux mcu: ");
		return FALSE;
	}

	return TRUE;
}

static gboolean
fu_parade_tp_device_enter_hid_loader(FuParadeTpDevice *self, GError **error)
{
	if (self->dut_state == FU_PARADE_TP_DUT_STATE_HID_LOADER)
		return TRUE;

	self->dut_state = FU_PARADE_TP_DUT_STATE_INVALID;
	if (!fu_parade_tp_device_pip_switch_image(self,
						  FU_PARADE_TP_PIP_IMAGE_ID_HID_LOADER,
						  error)) {
		return FALSE;
	}

	if (!fu_device_retry_full(FU_DEVICE(self),
				  fu_parade_tp_device_wait_for_loader_cb,
				  FU_PARADE_TP_POLL_STATE_ATTEMPTS,
				  FU_PARADE_TP_DETECT_STATE_DELAY,
				  NULL,
				  error)) {
		g_prefix_error_literal(error, "failed to enter bootloader: ");
		return FALSE;
	}

	return TRUE;
}

static gboolean
fu_parade_tp_device_enter_active_fw(FuParadeTpDevice *self, GError **error)
{
	if (self->dut_state == FU_PARADE_TP_DUT_STATE_TP_FW_ACTIVE)
		return TRUE;

	self->dut_state = FU_PARADE_TP_DUT_STATE_INVALID;
	if (!fu_parade_tp_device_detect_dut_state(self, error))
		return FALSE;
	if (!fu_parade_tp_device_exit_aux_mcu(self, error))
		return FALSE;
	if (!fu_parade_tp_device_exit_hid_loader(self, error))
		return FALSE;
	if (self->dut_state == FU_PARADE_TP_DUT_STATE_TP_FW_ACTIVE)
		return TRUE;
	if (!fu_parade_tp_device_pip_resume_scan(self, error))
		return FALSE;
	if (!fu_parade_tp_device_detect_dut_state(self, error))
		return FALSE;
	if (self->dut_state != FU_PARADE_TP_DUT_STATE_TP_FW_ACTIVE) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "DUT state is %s after resuming scanning",
			    fu_parade_tp_dut_state_to_string(self->dut_state));
		return FALSE;
	}
	return TRUE;
}

static gboolean
fu_parade_tp_device_enter_test_fw(FuParadeTpDevice *self, GError **error)
{
	if (self->dut_state == FU_PARADE_TP_DUT_STATE_TP_FW_TEST)
		return TRUE;

	self->dut_state = FU_PARADE_TP_DUT_STATE_INVALID;
	if (!fu_parade_tp_device_detect_dut_state(self, error))
		return FALSE;
	if (!fu_parade_tp_device_exit_aux_mcu(self, error))
		return FALSE;
	if (!fu_parade_tp_device_exit_hid_loader(self, error))
		return FALSE;
	if (self->dut_state == FU_PARADE_TP_DUT_STATE_TP_FW_TEST)
		return TRUE;
	if (!fu_parade_tp_device_pip_suspend_scan(self, error))
		return FALSE;
	if (!fu_parade_tp_device_detect_dut_state(self, error))
		return FALSE;
	if (self->dut_state != FU_PARADE_TP_DUT_STATE_TP_FW_TEST) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "DUT state is %s after suspending scanning",
			    fu_parade_tp_dut_state_to_string(self->dut_state));
		return FALSE;
	}
	return TRUE;
}

static gboolean
fu_parade_tp_device_write_file_chunks(FuParadeTpDevice *self,
				      FuParadeTpFileHandle file_handle,
				      FuChunkArray *chunks,
				      FuProgress *progress,
				      GError **error)
{
	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_set_steps(progress, fu_chunk_array_length(chunks));
	for (guint i = 0; i < fu_chunk_array_length(chunks); i++) {
		g_autoptr(FuChunk) chk = NULL;

		chk = fu_chunk_array_index(chunks, i, error);
		if (chk == NULL)
			return FALSE;
		if (!fu_parade_tp_device_pip_file_write(self,
							file_handle,
							fu_chunk_get_data(chk),
							fu_chunk_get_data_sz(chk),
							error)) {
			g_prefix_error(error,
				       "failed to write at offset 0x%x: ",
				       (guint)fu_chunk_get_address(chk));
			return FALSE;
		}
		fu_progress_step_done(progress);
	}
	return TRUE;
}

static gboolean
fu_parade_tp_device_write_file_contents(FuParadeTpDevice *self,
					FuParadeTpFileHandle file_handle,
					FuInputStream *stream,
					FuProgress *progress,
					GError **error)
{
	gsize streamsz = 0;
	g_autoptr(FuChunkArray) chunks = NULL;

	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_ERASE, 15, "erase");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 85, "write");

	if (!fu_input_stream_size(stream, &streamsz, error))
		return FALSE;

	chunks = fu_chunk_array_new_from_stream(stream,
						FU_CHUNK_ADDR_OFFSET_NONE,
						FU_CHUNK_PAGESZ_NONE,
						FU_PARADE_TP_WRITE_PACKET_MAX_SIZE,
						error);
	if (chunks == NULL)
		return FALSE;

	if (!fu_parade_tp_device_pip_file_erase_file(self, file_handle, error))
		return FALSE;
	if (!fu_parade_tp_device_pip_file_seek_pointer(self, file_handle, 0, 0, error))
		return FALSE;
	fu_progress_step_done(progress);

	if (!fu_parade_tp_device_write_file_chunks(self,
						   file_handle,
						   chunks,
						   fu_progress_get_child(progress),
						   error))
		return FALSE;

	fu_progress_step_done(progress);
	return TRUE;
}

static gboolean
fu_parade_tp_device_file_open_cb(FuDevice *device, GError **error)
{
	FuParadeTpDevice *self = FU_PARADE_TP_DEVICE(device);

	fu_device_remove_private_flag(FU_DEVICE(self), FU_PARADE_TP_DEVICE_FLAG_FILE_HANDLE_VALID);
	if (!fu_parade_tp_device_pip_file_open(self, self->file_id, &self->file_handle, error))
		return FALSE;
	fu_device_add_private_flag(FU_DEVICE(self), FU_PARADE_TP_DEVICE_FLAG_FILE_HANDLE_VALID);

	return TRUE;
}

static gboolean
fu_parade_tp_device_file_close_cb(FuDevice *device, GError **error)
{
	FuParadeTpDevice *self = FU_PARADE_TP_DEVICE(device);
	g_autoptr(GError) error_local = NULL;

	if (!fu_device_has_private_flag(FU_DEVICE(self),
					FU_PARADE_TP_DEVICE_FLAG_FILE_HANDLE_VALID))
		return TRUE;
	if (!fu_parade_tp_device_pip_file_close(self, self->file_handle, &error_local)) {
		if (g_error_matches(error_local, FWUPD_ERROR, FWUPD_ERROR_NOT_FOUND)) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_WRITE,
				    "failed to close file: %s",
				    error_local->message);
			return FALSE;
		}
		g_propagate_error(error, g_steal_pointer(&error_local));
		return FALSE;
	}
	fu_device_remove_private_flag(FU_DEVICE(self), FU_PARADE_TP_DEVICE_FLAG_FILE_HANDLE_VALID);
	return TRUE;
}

static gboolean
fu_parade_tp_device_write_file(FuParadeTpDevice *self,
			       FuParadeTpFileId file_id,
			       FuInputStream *stream,
			       FuProgress *progress,
			       gboolean *content_written,
			       GError **error)
{
	g_autoptr(FuDeviceLocker) locker = NULL;

	self->file_id = file_id;
	locker = fu_device_locker_new_full(FU_DEVICE(self),
					   fu_parade_tp_device_file_open_cb,
					   fu_parade_tp_device_file_close_cb,
					   error);
	if (locker == NULL)
		return FALSE;

	if (!fu_parade_tp_device_write_file_contents(self,
						     self->file_handle,
						     stream,
						     progress,
						     error))
		return FALSE;
	*content_written = TRUE;

	return fu_device_locker_close(locker, error);
}

static gboolean
fu_parade_tp_device_detach(FuDevice *device, FuProgress *progress, GError **error)
{
	FuParadeTpDevice *self = FU_PARADE_TP_DEVICE(device);

	if (!fu_parade_tp_device_detect_dut_state(self, error))
		return FALSE;
	if (!fu_parade_tp_device_enter_hid_loader(self, error)) {
		g_prefix_error_literal(error, "failed to switch to bootloader: ");
		return FALSE;
	}

	fu_device_add_flag(device, FWUPD_DEVICE_FLAG_IS_BOOTLOADER);
	return TRUE;
}

static gboolean
fu_parade_tp_device_calibrate(FuParadeTpDevice *self, GError **error)
{
	if (!fu_parade_tp_device_enter_test_fw(self, error)) {
		g_prefix_error_literal(error, "failed to enter test firmware: ");
		return FALSE;
	}
	if (!fu_parade_tp_device_pip_calibrate(self, error)) {
		g_prefix_error_literal(error, "failed to calibrate: ");
		return FALSE;
	}
	if (!fu_parade_tp_device_pip_init_baselines(self, error)) {
		g_prefix_error_literal(error, "failed to initialize baselines: ");
		return FALSE;
	}
	return TRUE;
}

static gboolean
fu_parade_tp_device_attach(FuDevice *device, FuProgress *progress, GError **error)
{
	FuParadeTpDevice *self = FU_PARADE_TP_DEVICE(device);
	gboolean calibrate =
	    fu_device_has_private_flag(FU_DEVICE(self), FU_PARADE_TP_DEVICE_FLAG_CALIBRATE);

	if (!fu_device_has_flag(device, FWUPD_DEVICE_FLAG_IS_BOOTLOADER) && !calibrate) {
		g_debug("already in runtime mode, skipping");
		return TRUE;
	}

	if (calibrate) {
		if (!fu_parade_tp_device_calibrate(self, error)) {
			g_autoptr(GError) error_local = NULL;

			if (fu_parade_tp_device_enter_active_fw(self, &error_local))
				fu_device_remove_flag(device, FWUPD_DEVICE_FLAG_IS_BOOTLOADER);
			else
				g_debug("failed to resume scanning: %s", error_local->message);
			return FALSE;
		}
		fu_device_remove_private_flag(FU_DEVICE(self), FU_PARADE_TP_DEVICE_FLAG_CALIBRATE);
	}

	if (!fu_parade_tp_device_enter_active_fw(self, error)) {
		g_prefix_error_literal(error, "failed to switch to application: ");
		return FALSE;
	}

	fu_device_remove_flag(device, FWUPD_DEVICE_FLAG_IS_BOOTLOADER);

	return TRUE;
}

static gboolean
fu_parade_tp_device_detect_version(FuParadeTpDevice *self, GError **error)
{
	FuDevice *device = FU_DEVICE(self);
	g_autofree gchar *version = NULL;
	g_autoptr(FuStructParadeTpPipRspGetSysInfo) st_sys_info = NULL;

	if (!fu_parade_tp_device_detect_dut_state(self, error))
		return FALSE;

	if (self->dut_state == FU_PARADE_TP_DUT_STATE_HID_LOADER) {
		fu_device_set_version(device, "0.0.0.0");
		self->ttpid = fu_device_get_pid(device);
		fu_device_add_flag(device, FWUPD_DEVICE_FLAG_IS_BOOTLOADER);
		return TRUE;
	}

	if (!fu_parade_tp_device_enter_active_fw(self, error))
		return FALSE;

	fu_device_remove_flag(device, FWUPD_DEVICE_FLAG_IS_BOOTLOADER);
	st_sys_info = fu_parade_tp_device_pip_get_sys_info(self, error);
	if (st_sys_info == NULL)
		return FALSE;

	version = g_strdup_printf(
	    "%u.%u.%u.%u",
	    fu_struct_parade_tp_pip_rsp_get_sys_info_get_fw_major(st_sys_info),
	    fu_struct_parade_tp_pip_rsp_get_sys_info_get_fw_minor(st_sys_info),
	    fu_struct_parade_tp_pip_rsp_get_sys_info_get_fw_rev_ctrl(st_sys_info),
	    fu_struct_parade_tp_pip_rsp_get_sys_info_get_fw_config_version(st_sys_info));
	fu_device_set_version(device, version);
	self->ttpid = fu_struct_parade_tp_pip_rsp_get_sys_info_get_touch_fw_product_id(st_sys_info);
	return TRUE;
}

static gboolean
fu_parade_tp_device_reload(FuDevice *device, GError **error)
{
	FuParadeTpDevice *self = FU_PARADE_TP_DEVICE(device);
	return fu_parade_tp_device_detect_version(self, error);
}

static gboolean
fu_parade_tp_device_setup(FuDevice *device, GError **error)
{
	FuParadeTpDevice *self = FU_PARADE_TP_DEVICE(device);

	self->dut_state = FU_PARADE_TP_DUT_STATE_INVALID;
	if (!FU_DEVICE_CLASS(fu_parade_tp_device_parent_class)->setup(device, error))
		return FALSE;

	return fu_parade_tp_device_detect_version(self, error);
}

static GPtrArray *
fu_parade_tp_device_get_images_for_ttpid(FuParadeTpDevice *self, FuFirmware *firmware)
{
	g_autoptr(GPtrArray) imgs_all = fu_firmware_get_images(firmware);
	g_autoptr(GPtrArray) imgs = g_ptr_array_new_with_free_func((GDestroyNotify)g_object_unref);

	for (guint i = 0; i < imgs_all->len; i++) {
		FuFirmware *img = g_ptr_array_index(imgs_all, i);
		guint16 ttpid = fu_parade_tp_image_get_ttpid(FU_PARADE_TP_IMAGE(img));

		if (ttpid != self->ttpid) {
			g_debug("skipping %s for TTPID 0x%04x", fu_firmware_get_id(img), ttpid);
			continue;
		}
		g_ptr_array_add(imgs, g_object_ref(img));
	}
	return g_steal_pointer(&imgs);
}

static FuFirmware *
fu_parade_tp_device_prepare_firmware(FuDevice *device,
				     FuInputStream *stream,
				     FuProgress *progress,
				     FuFirmwareParseFlags flags,
				     GError **error)
{
	FuParadeTpDevice *self = FU_PARADE_TP_DEVICE(device);
	g_autoptr(FuFirmware) firmware = fu_parade_tp_firmware_new();
	g_autoptr(GPtrArray) imgs = NULL;

	if (!fu_firmware_parse_stream(firmware, stream, 0x0, flags, error))
		return NULL;

	if (self->ttpid == 0x0) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "device TTPID is unknown, so no image can be selected");
		return NULL;
	}

	imgs = fu_parade_tp_device_get_images_for_ttpid(self, firmware);
	if (imgs->len == 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_FILE,
			    "firmware has no images for TTPID 0x%04x",
			    self->ttpid);
		return NULL;
	}
	return g_steal_pointer(&firmware);
}

static gboolean
fu_parade_tp_device_check_file_size(FuParadeTpDevice *self, FuFirmware *img, GError **error)
{
	gsize streamsz = 0;
	guint32 address = 0;
	guint32 file_size = 0;
	g_autoptr(FuDeviceLocker) locker = NULL;
	g_autoptr(FuInputStream) stream = NULL;

	stream = fu_firmware_get_stream(img, error);
	if (stream == NULL)
		return FALSE;
	if (!fu_input_stream_size(stream, &streamsz, error))
		return FALSE;

	self->file_id = (FuParadeTpFileId)fu_firmware_get_idx(img);
	locker = fu_device_locker_new_full(FU_DEVICE(self),
					   fu_parade_tp_device_file_open_cb,
					   fu_parade_tp_device_file_close_cb,
					   error);
	if (locker == NULL)
		return FALSE;
	if (!fu_parade_tp_device_pip_file_stats(self,
						self->file_handle,
						&address,
						&file_size,
						error))
		return FALSE;
	if (streamsz > file_size) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_FILE,
			    "%s is 0x%zx bytes but file ID %u is only 0x%x bytes",
			    fu_firmware_get_id(img),
			    streamsz,
			    self->file_id,
			    file_size);
		return FALSE;
	}
	return fu_device_locker_close(locker, error);
}

static gboolean
fu_parade_tp_device_write_image(FuParadeTpDevice *self,
				FuFirmware *img,
				FuProgress *progress,
				GError **error)
{
	gboolean calibrate = fu_parade_tp_image_get_image_type(FU_PARADE_TP_IMAGE(img)) ==
				 FU_PARADE_TP_IMAGE_TYPE_TOUCH_FW &&
			     (fu_parade_tp_image_get_image_options(FU_PARADE_TP_IMAGE(img)) &
			      FU_PARADE_TP_IMAGE_OPTION_CALIBRATE) != 0;
	gboolean content_written = FALSE;
	g_autoptr(FuInputStream) stream = NULL;

	stream = fu_firmware_get_stream(img, error);
	if (stream == NULL)
		return FALSE;
	g_info("writing %s to file ID %u",
	       fu_firmware_get_id(img),
	       (guint)fu_firmware_get_idx(img));
	if (!fu_parade_tp_device_write_file(self,
					    (FuParadeTpFileId)fu_firmware_get_idx(img),
					    stream,
					    progress,
					    &content_written,
					    error)) {
		if (calibrate && content_written &&
		    !fu_device_has_private_flag(FU_DEVICE(self),
						FU_PARADE_TP_DEVICE_FLAG_FILE_HANDLE_VALID))
			fu_device_add_private_flag(FU_DEVICE(self),
						   FU_PARADE_TP_DEVICE_FLAG_CALIBRATE);
		return FALSE;
	}
	if (calibrate)
		fu_device_add_private_flag(FU_DEVICE(self), FU_PARADE_TP_DEVICE_FLAG_CALIBRATE);
	return TRUE;
}

static gboolean
fu_parade_tp_device_write_firmware(FuDevice *device,
				   FuFirmware *firmware,
				   FuProgress *progress,
				   FwupdInstallFlags flags,
				   GError **error)
{
	FuParadeTpDevice *self = FU_PARADE_TP_DEVICE(device);
	g_autoptr(GPtrArray) imgs = fu_parade_tp_device_get_images_for_ttpid(self, firmware);

	for (guint i = 0; i < imgs->len; i++) {
		FuFirmware *img = g_ptr_array_index(imgs, i);
		if (!fu_parade_tp_device_check_file_size(self, img, error))
			return FALSE;
	}

	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_set_steps(progress, imgs->len);

	for (guint i = 0; i < imgs->len; i++) {
		FuFirmware *img = g_ptr_array_index(imgs, i);
		if (!fu_parade_tp_device_write_image(self,
						     img,
						     fu_progress_get_child(progress),
						     error)) {
			g_prefix_error(error, "failed to write %s: ", fu_firmware_get_id(img));
			return FALSE;
		}
		fu_progress_step_done(progress);
	}

	return TRUE;
}

static void
fu_parade_tp_device_set_progress(FuDevice *device, FuProgress *progress)
{
	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_add_step(progress, FWUPD_STATUS_DECOMPRESSING, 0, "prepare-fw");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 1, "detach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 89, "write");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 9, "attach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_BUSY, 1, "reload");
}

static void
fu_parade_tp_device_init(FuParadeTpDevice *self)
{
	fu_udev_device_add_open_flag(FU_UDEV_DEVICE(self), FU_IO_CHANNEL_OPEN_FLAG_WRITE);
	fu_udev_device_add_open_flag(FU_UDEV_DEVICE(self), FU_IO_CHANNEL_OPEN_FLAG_READ);
	fu_device_set_version_format(FU_DEVICE(self), FWUPD_VERSION_FORMAT_QUAD);
	fu_device_set_remove_delay(FU_DEVICE(self), FU_DEVICE_REMOVE_DELAY_RE_ENUMERATE);
	fu_device_add_protocol(FU_DEVICE(self), "com.paradetech.pip");
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_UPDATABLE);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_UNSIGNED_PAYLOAD);
	fu_device_add_icon(FU_DEVICE(self), FU_DEVICE_ICON_VIDEO_DISPLAY);
}

static void
fu_parade_tp_device_class_init(FuParadeTpDeviceClass *klass)
{
	FuDeviceClass *device_class = FU_DEVICE_CLASS(klass);
	device_class->setup = fu_parade_tp_device_setup;
	device_class->reload = fu_parade_tp_device_reload;
	device_class->attach = fu_parade_tp_device_attach;
	device_class->detach = fu_parade_tp_device_detach;
	device_class->prepare_firmware = fu_parade_tp_device_prepare_firmware;
	device_class->write_firmware = fu_parade_tp_device_write_firmware;
	device_class->set_progress = fu_parade_tp_device_set_progress;
	fu_device_register_private_flag(device_class, FU_PARADE_TP_DEVICE_FLAG_CALIBRATE);
	fu_device_register_private_flag(device_class, FU_PARADE_TP_DEVICE_FLAG_FILE_HANDLE_VALID);
}
