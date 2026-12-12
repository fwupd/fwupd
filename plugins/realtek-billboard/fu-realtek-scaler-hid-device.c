/*
 * Copyright 2026 Realtek Corporation
 * Copyright 2026 Shadow Zhang <shadow_zhang@realsil.com.cn>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#include "config.h"

#include "fu-realtek-scaler-hid-device.h"
#include "fu-realtek-scaler-hid-struct.h"

/* largest packet the device accepts for a single command, i.e. the command
 * header followed by up to 256 bytes of pure firmware data */
#define FU_REALTEK_SCALER_HID_MAX_PACKET_SIZE 288 /* bytes */

/* size of the fixed command header, so the payload starts here */
#define FU_REALTEK_SCALER_HID_HDR_SIZE 0x20 /* bytes */

/* max firmware data in a single WriteData packet, which is pure data and does
 * not include the header */
#define FU_REALTEK_SCALER_HID_MAX_DATA_SIZE                                                        \
	(FU_REALTEK_SCALER_HID_MAX_PACKET_SIZE - FU_REALTEK_SCALER_HID_HDR_SIZE) /* 256 bytes */

/* control transfer timeout */
#define FU_REALTEK_SCALER_HID_TRANSACTION_TIMEOUT 5000 /* ms */

/* the device erases the target bank after acknowledging Start, so wait before
 * streaming the first data packet */
#define FU_REALTEK_SCALER_HID_START_DELAY 1000 /* ms */

/* gap between the WriteData packets, as the device has a single packet buffer
 * that is only released once its main loop has copied the data out */
#define FU_REALTEK_SCALER_HID_WRITE_DELAY 10 /* ms */

/* how long to wait between polls for the new version after the reset */
#define FU_REALTEK_SCALER_HID_RETRY_DELAY 2000 /* ms */

/* how many times to poll the device for the new version after the reset */
#define FU_REALTEK_SCALER_HID_RETRY_MAX 5 /* times */

struct _FuRealtekScalerHidDevice {
	FuHidDevice parent_instance;

	/* set once FW Update Finish has been acknowledged */
	gboolean firmware_written;
};

G_DEFINE_TYPE(FuRealtekScalerHidDevice, fu_realtek_scaler_hid_device, FU_TYPE_HID_DEVICE)

/**
 * fu_realtek_scaler_hid_device_send:
 * @self: a #FuRealtekScalerHidDevice
 * @buf: (array length=bufsz): the packet to send
 * @bufsz: size of @buf
 * @error: (nullable): optional return location for an error
 *
 * Sends a packet to the device using a HID output report.
 *
 * Returns: %TRUE on success
 **/
static gboolean
fu_realtek_scaler_hid_device_send(FuRealtekScalerHidDevice *self,
				  const guint8 *buf,
				  gsize bufsz,
				  GError **error)
{
	g_autofree guint8 *buf_tmp = NULL;

	g_return_val_if_fail(buf != NULL, FALSE);
	g_return_val_if_fail(bufsz > 0, FALSE);
	g_return_val_if_fail(bufsz <= FU_REALTEK_SCALER_HID_MAX_PACKET_SIZE, FALSE);

	/* the report id is not used, so the command header starts at byte zero, and
	 * the packet is always the full size with the unused tail zeroed as the
	 * device reads the real length out of the header */
	buf_tmp = g_malloc0(FU_REALTEK_SCALER_HID_MAX_PACKET_SIZE);
	if (!fu_memcpy_safe(buf_tmp,
			    FU_REALTEK_SCALER_HID_MAX_PACKET_SIZE,
			    0x0, /* dst */
			    buf,
			    bufsz,
			    0x0, /* src */
			    bufsz,
			    error))
		return FALSE;
	if (!fu_hid_device_set_report(FU_HID_DEVICE(self),
				      0x0,
				      buf_tmp,
				      FU_REALTEK_SCALER_HID_MAX_PACKET_SIZE,
				      FU_REALTEK_SCALER_HID_TRANSACTION_TIMEOUT,
				      FU_HID_DEVICE_FLAG_NONE,
				      error)) {
		g_prefix_error_literal(error, "failed to send packet: ");
		return FALSE;
	}

	/* success */
	return TRUE;
}

/**
 * fu_realtek_scaler_hid_device_recv:
 * @self: a #FuRealtekScalerHidDevice
 * @buf: (out caller-allocates) (array length=bufsz): buffer for the reply
 * @bufsz: size of @buf, which has to match the data block length that was sent
 * @error: (nullable): optional return location for an error
 *
 * Receives a reply from the device using a HID input report.
 *
 * Returns: %TRUE on success
 **/
static gboolean
fu_realtek_scaler_hid_device_recv(FuRealtekScalerHidDevice *self,
				  guint8 *buf,
				  gsize bufsz,
				  GError **error)
{
	g_return_val_if_fail(buf != NULL, FALSE);
	g_return_val_if_fail(bufsz > 0, FALSE);
	g_return_val_if_fail(bufsz <= FU_REALTEK_SCALER_HID_MAX_PACKET_SIZE, FALSE);

	if (!fu_hid_device_get_report(FU_HID_DEVICE(self),
				      0x0,
				      buf,
				      bufsz,
				      FU_REALTEK_SCALER_HID_TRANSACTION_TIMEOUT,
				      FU_HID_DEVICE_FLAG_NONE,
				      error)) {
		g_prefix_error_literal(error, "failed to receive packet: ");
		return FALSE;
	}

	/* success */
	return TRUE;
}

/**
 * fu_realtek_scaler_hid_device_send_hdr:
 * @self: a #FuRealtekScalerHidDevice
 * @direction: the #FuRealtekScalerHidDirection of the command
 * @cmd: the #FuRealtekScalerHidCmd to send
 * @opcode: the opcode within @cmd, or zero if the command has no opcode
 * @data_block_len: the length of the data following the header, or the length
 *                  of the reply that is expected for a Read command
 * @data: (nullable) (array length=data_sz): data to append to the header
 * @data_sz: size of @data
 * @error: (nullable): optional return location for an error
 *
 * Sends the 32 byte command header, optionally followed by a data stage.
 *
 * Returns: %TRUE on success
 **/
static gboolean
fu_realtek_scaler_hid_device_send_hdr(FuRealtekScalerHidDevice *self,
				      FuRealtekScalerHidDirection direction,
				      FuRealtekScalerHidCmd cmd,
				      guint8 opcode,
				      guint32 data_block_len,
				      const guint8 *data,
				      gsize data_sz,
				      GError **error)
{
	gsize bufsz = FU_REALTEK_SCALER_HID_HDR_SIZE + data_sz;
	g_autoptr(FuStructRealtekScalerHidHdr) st = fu_struct_realtek_scaler_hid_hdr_new();
	g_autofree guint8 *buf = NULL;

	g_return_val_if_fail(data != NULL || data_sz == 0, FALSE);

	/* the header and the data stage travel as one packet */
	if (bufsz > FU_REALTEK_SCALER_HID_MAX_PACKET_SIZE) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "command data stage of 0x%x bytes does not fit in a 0x%x byte packet",
			    (guint)data_sz,
			    (guint)FU_REALTEK_SCALER_HID_MAX_PACKET_SIZE);
		return FALSE;
	}

	fu_struct_realtek_scaler_hid_hdr_set_direction(st, direction);
	fu_struct_realtek_scaler_hid_hdr_set_cmd(st, cmd);
	fu_struct_realtek_scaler_hid_hdr_set_opcode(st, opcode);
	fu_struct_realtek_scaler_hid_hdr_set_data_block_len(st, data_block_len);

	/* the data stage is part of the same packet, so build it as one buffer */
	buf = g_malloc0(bufsz);
	if (!fu_memcpy_safe(buf,
			    bufsz,
			    0x0, /* dst */
			    st->buf->data,
			    st->buf->len,
			    0x0, /* src */
			    st->buf->len,
			    error))
		return FALSE;
	if (data_sz > 0) {
		if (!fu_memcpy_safe(buf,
				    bufsz,
				    FU_REALTEK_SCALER_HID_HDR_SIZE, /* dst */
				    data,
				    data_sz,
				    0x0, /* src */
				    data_sz,
				    error))
			return FALSE;
	}
	return fu_realtek_scaler_hid_device_send(self, buf, bufsz, error);
}

/**
 * fu_realtek_scaler_hid_device_check_result:
 * @st: a #FuStructRealtekScalerHidResultRsp
 * @cmd: the #FuRealtekScalerHidCmd that was sent
 * @opcode: the opcode within @cmd that was sent
 * @what: a human readable name for the command, used in the error message
 * @error: (nullable): optional return location for an error
 *
 * Checks that the reply echoes the command that was sent, and that the one byte
 * result of a command that only reports success or failure is success.
 *
 * Returns: %TRUE if the device reported success
 **/
static gboolean
fu_realtek_scaler_hid_device_check_result(FuStructRealtekScalerHidResultRsp *st,
					  FuRealtekScalerHidCmd cmd,
					  guint8 opcode,
					  const gchar *what,
					  GError **error)
{
	FuRealtekScalerHidCmdResult result = fu_struct_realtek_scaler_hid_result_rsp_get_result(st);

	/* the result byte on its own says nothing about which command it belongs
	 * to, so check the echo before believing it */
	if (fu_struct_realtek_scaler_hid_result_rsp_get_cmd(st) != cmd) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "%s returned an unexpected cmd 0x%02x",
			    what,
			    (guint)fu_struct_realtek_scaler_hid_result_rsp_get_cmd(st));
		return FALSE;
	}
	if (fu_struct_realtek_scaler_hid_result_rsp_get_opcode(st) != opcode) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "%s returned an unexpected opcode 0x%02x",
			    what,
			    (guint)fu_struct_realtek_scaler_hid_result_rsp_get_opcode(st));
		return FALSE;
	}
	if (result == FU_REALTEK_SCALER_HID_CMD_RESULT_SUCCESS)
		return TRUE;
	if (result == FU_REALTEK_SCALER_HID_CMD_RESULT_FAIL) {
		g_set_error(error, FWUPD_ERROR, FWUPD_ERROR_WRITE, "%s failed", what);
		return FALSE;
	}
	g_set_error(error,
		    FWUPD_ERROR,
		    FWUPD_ERROR_INVALID_DATA,
		    "%s returned an invalid result 0x%02x",
		    what,
		    (guint)result);
	return FALSE;
}

/**
 * fu_realtek_scaler_hid_device_get_fw_version:
 * @self: a #FuRealtekScalerHidDevice
 * @major: (out): the major version
 * @minor: (out): the minor version
 * @error: (nullable): optional return location for an error
 *
 * Gets the firmware version from the device.
 *
 * Returns: %TRUE on success
 **/
static gboolean
fu_realtek_scaler_hid_device_get_fw_version(FuRealtekScalerHidDevice *self,
					    guint8 *major,
					    guint8 *minor,
					    GError **error)
{
	guint8 buf[FU_STRUCT_REALTEK_SCALER_HID_FW_VERSION_RSP_SIZE] = {0x0};
	g_autoptr(FuStructRealtekScalerHidFwVersionRsp) st = NULL;

	g_return_val_if_fail(major != NULL, FALSE);
	g_return_val_if_fail(minor != NULL, FALSE);

	if (!fu_realtek_scaler_hid_device_send_hdr(self,
						   FU_REALTEK_SCALER_HID_DIRECTION_READ,
						   FU_REALTEK_SCALER_HID_CMD_GET_FW_VERSION,
						   0x0,
						   sizeof(buf),
						   NULL,
						   0x0,
						   error)) {
		g_prefix_error_literal(error, "failed to request FW version: ");
		return FALSE;
	}
	if (!fu_realtek_scaler_hid_device_recv(self, buf, sizeof(buf), error)) {
		g_prefix_error_literal(error, "failed to read FW version: ");
		return FALSE;
	}
	st = fu_struct_realtek_scaler_hid_fw_version_rsp_parse(buf, sizeof(buf), 0x0, error);
	if (st == NULL)
		return FALSE;
	if (fu_struct_realtek_scaler_hid_fw_version_rsp_get_cmd(st) !=
	    FU_REALTEK_SCALER_HID_CMD_GET_FW_VERSION) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "unexpected FW version reply cmd 0x%02x",
			    (guint)fu_struct_realtek_scaler_hid_fw_version_rsp_get_cmd(st));
		return FALSE;
	}
	*major = fu_struct_realtek_scaler_hid_fw_version_rsp_get_major(st);
	*minor = fu_struct_realtek_scaler_hid_fw_version_rsp_get_minor(st);

	/* success */
	return TRUE;
}

/**
 * fu_realtek_scaler_hid_device_get_project_id_address_info:
 * @self: a #FuRealtekScalerHidDevice
 * @address: (out): the offset of the Project ID within the firmware image
 * @length: (out): the length of the Project ID in bytes
 * @error: (nullable): optional return location for an error
 *
 * Gets the offset and length of the Project ID within the firmware image.
 *
 * Returns: %TRUE on success
 **/
static gboolean
fu_realtek_scaler_hid_device_get_project_id_address_info(FuRealtekScalerHidDevice *self,
							 guint32 *address,
							 guint8 *length,
							 GError **error)
{
	guint8 buf[FU_STRUCT_REALTEK_SCALER_HID_PROJECT_ID_ADDRESS_INFO_RSP_SIZE] = {0x0};
	g_autoptr(FuStructRealtekScalerHidProjectIdAddressInfoRsp) st = NULL;

	g_return_val_if_fail(address != NULL, FALSE);
	g_return_val_if_fail(length != NULL, FALSE);

	if (!fu_realtek_scaler_hid_device_send_hdr(
		self,
		FU_REALTEK_SCALER_HID_DIRECTION_READ,
		FU_REALTEK_SCALER_HID_CMD_PROJECT_ID,
		FU_REALTEK_SCALER_HID_PROJECT_ID_OP_GET_ADDRESS_INFO,
		sizeof(buf),
		NULL,
		0x0,
		error)) {
		g_prefix_error_literal(error, "failed to request project ID address info: ");
		return FALSE;
	}
	if (!fu_realtek_scaler_hid_device_recv(self, buf, sizeof(buf), error)) {
		g_prefix_error_literal(error, "failed to read project ID address info: ");
		return FALSE;
	}
	st = fu_struct_realtek_scaler_hid_project_id_address_info_rsp_parse(buf,
									    sizeof(buf),
									    0x0,
									    error);
	if (st == NULL)
		return FALSE;
	if (fu_struct_realtek_scaler_hid_project_id_address_info_rsp_get_cmd(st) !=
	    FU_REALTEK_SCALER_HID_CMD_PROJECT_ID) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "unexpected project ID address info reply cmd");
		return FALSE;
	}
	if (fu_struct_realtek_scaler_hid_project_id_address_info_rsp_get_opcode(st) !=
	    FU_REALTEK_SCALER_HID_PROJECT_ID_OP_GET_ADDRESS_INFO) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "unexpected project ID address info reply opcode");
		return FALSE;
	}
	*address = fu_struct_realtek_scaler_hid_project_id_address_info_rsp_get_address(st);
	*length = fu_struct_realtek_scaler_hid_project_id_address_info_rsp_get_length(st);
	if (*length == 0) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "device returned a zero project ID length");
		return FALSE;
	}

	/* success */
	return TRUE;
}

/**
 * fu_realtek_scaler_hid_device_set_verify_project_id:
 * @self: a #FuRealtekScalerHidDevice
 * @buf: (array length=bufsz): the Project ID to verify
 * @bufsz: size of @buf
 * @error: (nullable): optional return location for an error
 *
 * Sends the Project ID for verification. The device replies with no data.
 *
 * Returns: %TRUE on success
 **/
static gboolean
fu_realtek_scaler_hid_device_set_verify_project_id(FuRealtekScalerHidDevice *self,
						   const guint8 *buf,
						   gsize bufsz,
						   GError **error)
{
	g_return_val_if_fail(buf != NULL, FALSE);
	g_return_val_if_fail(bufsz > 0, FALSE);

	if (!fu_realtek_scaler_hid_device_send_hdr(self,
						   FU_REALTEK_SCALER_HID_DIRECTION_WRITE,
						   FU_REALTEK_SCALER_HID_CMD_PROJECT_ID,
						   FU_REALTEK_SCALER_HID_PROJECT_ID_OP_SET_VERIFY,
						   bufsz,
						   buf,
						   bufsz,
						   error)) {
		g_prefix_error_literal(error, "failed to set verify project ID: ");
		return FALSE;
	}

	/* success */
	return TRUE;
}

/**
 * fu_realtek_scaler_hid_device_get_verify_project_id_result:
 * @self: a #FuRealtekScalerHidDevice
 * @error: (nullable): optional return location for an error
 *
 * Gets the result of the Project ID verification, failing if the device
 * rejected it.
 *
 * Returns: %TRUE if the Project ID was verified
 **/
static gboolean
fu_realtek_scaler_hid_device_get_verify_project_id_result(FuRealtekScalerHidDevice *self,
							  GError **error)
{
	guint8 buf[FU_STRUCT_REALTEK_SCALER_HID_RESULT_RSP_SIZE] = {0x0};
	g_autoptr(FuStructRealtekScalerHidResultRsp) st = NULL;

	if (!fu_realtek_scaler_hid_device_send_hdr(
		self,
		FU_REALTEK_SCALER_HID_DIRECTION_READ,
		FU_REALTEK_SCALER_HID_CMD_PROJECT_ID,
		FU_REALTEK_SCALER_HID_PROJECT_ID_OP_GET_VERIFY_RESULT,
		sizeof(buf),
		NULL,
		0x0,
		error)) {
		g_prefix_error_literal(error, "failed to request verify project ID result: ");
		return FALSE;
	}
	if (!fu_realtek_scaler_hid_device_recv(self, buf, sizeof(buf), error)) {
		g_prefix_error_literal(error, "failed to read verify project ID result: ");
		return FALSE;
	}
	st = fu_struct_realtek_scaler_hid_result_rsp_parse(buf, sizeof(buf), 0x0, error);
	if (st == NULL)
		return FALSE;
	if (!fu_realtek_scaler_hid_device_check_result(
		st,
		FU_REALTEK_SCALER_HID_CMD_PROJECT_ID,
		(guint8)FU_REALTEK_SCALER_HID_PROJECT_ID_OP_GET_VERIFY_RESULT,
		"project ID verification",
		error))
		return FALSE;

	/* success */
	return TRUE;
}

/**
 * fu_realtek_scaler_hid_device_fw_update_cmd:
 * @self: a #FuRealtekScalerHidDevice
 * @opcode: the #FuRealtekScalerHidFwUpdateOp to send
 * @what: a human readable name for the command, used in the error message
 * @error: (nullable): optional return location for an error
 *
 * Sends a FwUpdate command that only reports success or failure.
 *
 * Returns: %TRUE if the device accepted the command
 **/
static gboolean
fu_realtek_scaler_hid_device_fw_update_cmd(FuRealtekScalerHidDevice *self,
					   FuRealtekScalerHidFwUpdateOp opcode,
					   const gchar *what,
					   GError **error)
{
	guint8 buf[FU_STRUCT_REALTEK_SCALER_HID_RESULT_RSP_SIZE] = {0x0};
	g_autoptr(FuStructRealtekScalerHidResultRsp) st = NULL;

	if (!fu_realtek_scaler_hid_device_send_hdr(self,
						   FU_REALTEK_SCALER_HID_DIRECTION_READ,
						   FU_REALTEK_SCALER_HID_CMD_FW_UPDATE,
						   opcode,
						   sizeof(buf),
						   NULL,
						   0x0,
						   error)) {
		g_prefix_error(error, "failed to request %s: ", what);
		return FALSE;
	}
	if (!fu_realtek_scaler_hid_device_recv(self, buf, sizeof(buf), error)) {
		g_prefix_error(error, "failed to read %s result: ", what);
		return FALSE;
	}
	st = fu_struct_realtek_scaler_hid_result_rsp_parse(buf, sizeof(buf), 0x0, error);
	if (st == NULL)
		return FALSE;
	if (!fu_realtek_scaler_hid_device_check_result(st,
						       FU_REALTEK_SCALER_HID_CMD_FW_UPDATE,
						       (guint8)opcode,
						       what,
						       error))
		return FALSE;

	/* success */
	return TRUE;
}

/**
 * fu_realtek_scaler_hid_device_fw_update_write_data:
 * @self: a #FuRealtekScalerHidDevice
 * @buf: (array length=bufsz): the firmware data to write
 * @bufsz: size of @buf
 * @fw_total_len: the total size of the firmware image
 * @fw_offset: the offset of @buf within the firmware image
 * @error: (nullable): optional return location for an error
 *
 * Writes a chunk of firmware data. The device replies with no data.
 *
 * Returns: %TRUE on success
 **/
static gboolean
fu_realtek_scaler_hid_device_fw_update_write_data(FuRealtekScalerHidDevice *self,
						  const guint8 *buf,
						  gsize bufsz,
						  guint32 fw_total_len,
						  guint32 fw_offset,
						  GError **error)
{
	gsize pkt_sz = FU_REALTEK_SCALER_HID_HDR_SIZE + bufsz;
	g_autoptr(FuStructRealtekScalerHidWriteDataHdr) st =
	    fu_struct_realtek_scaler_hid_write_data_hdr_new();
	g_autofree guint8 *pkt = NULL;

	g_return_val_if_fail(buf != NULL, FALSE);
	g_return_val_if_fail(bufsz > 0, FALSE);
	g_return_val_if_fail(bufsz <= FU_REALTEK_SCALER_HID_MAX_DATA_SIZE, FALSE);

	fu_struct_realtek_scaler_hid_write_data_hdr_set_data_block_len(st, bufsz);
	fu_struct_realtek_scaler_hid_write_data_hdr_set_fw_total_len(st, fw_total_len);
	fu_struct_realtek_scaler_hid_write_data_hdr_set_fw_offset(st, fw_offset);

	pkt = g_malloc0(pkt_sz);
	if (!fu_memcpy_safe(pkt,
			    pkt_sz,
			    0x0, /* dst */
			    st->buf->data,
			    st->buf->len,
			    0x0, /* src */
			    st->buf->len,
			    error))
		return FALSE;
	if (!fu_memcpy_safe(pkt,
			    pkt_sz,
			    FU_REALTEK_SCALER_HID_HDR_SIZE, /* dst */
			    buf,
			    bufsz,
			    0x0, /* src */
			    bufsz,
			    error))
		return FALSE;
	if (!fu_realtek_scaler_hid_device_send(self, pkt, pkt_sz, error)) {
		g_prefix_error(error,
			       "failed to write 0x%x bytes at 0x%x: ",
			       (guint)bufsz,
			       fw_offset);
		return FALSE;
	}

	/* success */
	return TRUE;
}

/**
 * fu_realtek_scaler_hid_device_reset:
 * @self: a #FuRealtekScalerHidDevice
 * @error: (nullable): optional return location for an error
 *
 * Resets the device. The command has no data stage and no reply.
 *
 * Returns: %TRUE on success
 **/
static gboolean
fu_realtek_scaler_hid_device_reset(FuRealtekScalerHidDevice *self, GError **error)
{
	if (!fu_realtek_scaler_hid_device_send_hdr(self,
						   FU_REALTEK_SCALER_HID_DIRECTION_WRITE,
						   FU_REALTEK_SCALER_HID_CMD_RESET,
						   0x0,
						   0x0,
						   NULL,
						   0x0,
						   error)) {
		g_prefix_error_literal(error, "failed to reset: ");
		return FALSE;
	}

	/* success */
	return TRUE;
}

/**
 * fu_realtek_scaler_hid_device_verify_project_id:
 * @self: a #FuRealtekScalerHidDevice
 * @stream: an input stream with the firmware image
 * @error: (nullable): optional return location for an error
 *
 * Reads the Project ID out of the firmware image at the address reported by the
 * device, sends it back for verification and checks the device accepted it.
 *
 * Returns: %TRUE if the Project ID was verified
 **/
static gboolean
fu_realtek_scaler_hid_device_verify_project_id(FuRealtekScalerHidDevice *self,
					       FuInputStream *stream,
					       GError **error)
{
	guint32 address = 0x0;
	guint8 length = 0x0;
	gsize streamsz = 0x0;
	g_autofree guint8 *buf = NULL;

	/* the address and length differ for each project, so ask the device */
	if (!fu_realtek_scaler_hid_device_get_project_id_address_info(self,
								      &address,
								      &length,
								      error))
		return FALSE;

	/* make sure the address the device reported can be used to seek in the
	 * image we were given, as the two are often in different address spaces */
	if (!fu_input_stream_size(stream, &streamsz, error))
		return FALSE;
	if ((guint64)address + (guint64)length > (guint64)streamsz) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "project ID at 0x%x + 0x%x is outside the 0x%" G_GSIZE_MODIFIER
			    "x byte image",
			    (guint)address,
			    (guint)length,
			    streamsz);
		return FALSE;
	}

	/* the Project ID is embedded in the firmware image at the reported offset */
	buf = g_malloc0(length);
	if (!fu_input_stream_read_safe(stream,
				       buf,
				       length,
				       0x0,	/* dst */
				       address, /* src */
				       length,
				       error)) {
		g_prefix_error(error, "failed to read project ID from 0x%x: ", address);
		return FALSE;
	}
	if (!fu_realtek_scaler_hid_device_set_verify_project_id(self, buf, length, error))
		return FALSE;
	if (!fu_realtek_scaler_hid_device_get_verify_project_id_result(self, error)) {
		g_prefix_error_literal(error, "project ID verification rejected: ");
		return FALSE;
	}

	/* success */
	return TRUE;
}

/**
 * fu_realtek_scaler_hid_device_check_firmware:
 * @device: a #FuDevice
 * @firmware: a #FuFirmware
 * @flags: parse flags, unused
 * @error: (nullable): optional return location for an error
 *
 * Checks that the image was built for the same project as the one the device is
 * running, so a mismatch is rejected before the flash is erased.
 *
 * Returns: %TRUE if the image is for this device
 **/
static gboolean
fu_realtek_scaler_hid_device_check_firmware(FuDevice *device,
					    FuFirmware *firmware,
					    FuFirmwareParseFlags flags,
					    GError **error)
{
	FuRealtekScalerHidDevice *self = FU_REALTEK_SCALER_HID_DEVICE(device);
	g_autoptr(FuDeviceLocker) locker = NULL;
	g_autoptr(FuInputStream) stream = NULL;

	/* the install flow only opens the device around ->write_firmware(), but the
	 * project ID has to be read from the running image before that */
	locker = fu_device_locker_new(device, error);
	if (locker == NULL)
		return FALSE;

	/* the device only accepts an image for the project it was built for */
	stream = fu_firmware_get_stream(firmware, error);
	if (stream == NULL)
		return FALSE;
	if (!fu_realtek_scaler_hid_device_verify_project_id(self, stream, error)) {
		g_prefix_error_literal(error, "failed to verify project ID: ");
		return FALSE;
	}

	/* success */
	return TRUE;
}

/**
 * fu_realtek_scaler_hid_device_write_firmware_data:
 * @self: a #FuRealtekScalerHidDevice
 * @stream: an input stream with the firmware image
 * @progress: a #FuProgress
 * @error: (nullable): optional return location for an error
 *
 * Streams the firmware image to the device in chunks of at most
 * %FU_REALTEK_SCALER_HID_MAX_DATA_SIZE bytes.
 *
 * Returns: %TRUE on success
 **/
static gboolean
fu_realtek_scaler_hid_device_write_firmware_data(FuRealtekScalerHidDevice *self,
						 FuInputStream *stream,
						 FuProgress *progress,
						 GError **error)
{
	gsize streamsz = 0;
	g_autoptr(FuChunkArray) chunks = NULL;

	if (!fu_input_stream_size(stream, &streamsz, error))
		return FALSE;

	/* the device reports the image size as a 32 bit field */
	if (streamsz > G_MAXUINT32) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "firmware image of 0x%" G_GSIZE_MODIFIER
			    "x bytes is too large for the device",
			    streamsz);
		return FALSE;
	}
	chunks = fu_chunk_array_new_from_stream(stream,
						FU_CHUNK_ADDR_OFFSET_NONE,
						FU_CHUNK_PAGESZ_NONE,
						FU_REALTEK_SCALER_HID_MAX_DATA_SIZE,
						error);
	if (chunks == NULL)
		return FALSE;

	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_set_steps(progress, fu_chunk_array_length(chunks));
	for (guint i = 0; i < fu_chunk_array_length(chunks); i++) {
		g_autoptr(FuChunk) chk = fu_chunk_array_index(chunks, i, error);

		if (chk == NULL)
			return FALSE;
		if (!fu_realtek_scaler_hid_device_fw_update_write_data(
			self,
			fu_chunk_get_data(chk),
			fu_chunk_get_data_sz(chk),
			(guint32)streamsz,
			(guint32)fu_chunk_get_address(chk),
			error))
			return FALSE;
		fu_device_sleep(FU_DEVICE(self), FU_REALTEK_SCALER_HID_WRITE_DELAY);
		fu_progress_step_done(progress);
	}

	/* success */
	return TRUE;
}

/**
 * fu_realtek_scaler_hid_device_write_firmware:
 * @device: a #FuDevice
 * @firmware: a #FuFirmware
 * @progress: a #FuProgress
 * @flags: install flags, e.g. %FWUPD_INSTALL_FLAG_FORCE
 * @error: (nullable): optional return location for an error
 *
 * Writes new firmware to the device.
 *
 * Returns: %TRUE on success
 **/
static gboolean
fu_realtek_scaler_hid_device_write_firmware(FuDevice *device,
					    FuFirmware *firmware,
					    FuProgress *progress,
					    FwupdInstallFlags flags,
					    GError **error)
{
	FuRealtekScalerHidDevice *self = FU_REALTEK_SCALER_HID_DEVICE(device);
	g_autoptr(FuInputStream) stream = NULL;

	/* the engine also calls ->attach() after a *failed* update, and the device
	 * is still running the old image then, so only reset it once the new image
	 * has actually been committed */
	self->firmware_written = FALSE;

	/* progress */
	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 95, NULL);
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_BUSY, 5, "finish");

	/* the payload is the raw flash contents; the Project ID has already been
	 * verified in ->check_firmware() before the update was started */
	stream = fu_firmware_get_stream(firmware, error);
	if (stream == NULL)
		return FALSE;

	/* erase the flash and get ready for the data */
	if (!fu_realtek_scaler_hid_device_fw_update_cmd(self,
							FU_REALTEK_SCALER_HID_FW_UPDATE_OP_START,
							"FW update start",
							error))
		return FALSE;

	/* the erase happens in the device main loop after the Start is
	 * acknowledged, so give it time to finish before the first packet */
	fu_device_sleep(FU_DEVICE(self), FU_REALTEK_SCALER_HID_START_DELAY);

	/* stream the image */
	if (!fu_realtek_scaler_hid_device_write_firmware_data(self,
							      stream,
							      fu_progress_get_child(progress),
							      error)) {
		g_prefix_error_literal(error, "failed to write FW update data: ");
		return FALSE;
	}
	fu_progress_step_done(progress);

	/* commit the image and let the device check it */
	if (!fu_realtek_scaler_hid_device_fw_update_cmd(self,
							FU_REALTEK_SCALER_HID_FW_UPDATE_OP_FINISH,
							"FW update finish",
							error))
		return FALSE;
	fu_progress_step_done(progress);

	/* the device is now running the new image, so ->attach() may reset it */
	self->firmware_written = TRUE;

	/* success */
	return TRUE;
}

/**
 * fu_realtek_scaler_hid_device_ensure_version_cb:
 * @device: a #FuDevice
 * @user_data: (nullable): user data
 * @error: (nullable): optional return location for an error
 *
 * Reads the firmware version, used both when the device is added and after it
 * has re-enumerated.
 *
 * Returns: %TRUE on success
 **/
static gboolean
fu_realtek_scaler_hid_device_ensure_version_cb(FuDevice *device, gpointer user_data, GError **error)
{
	FuRealtekScalerHidDevice *self = FU_REALTEK_SCALER_HID_DEVICE(device);
	guint8 major = 0x0;
	guint8 minor = 0x0;
	g_autofree gchar *version = NULL;

	if (!fu_realtek_scaler_hid_device_get_fw_version(self, &major, &minor, error)) {
		g_prefix_error_literal(error, "failed to read FW version: ");
		return FALSE;
	}
	version = g_strdup_printf("%u.%u.0.0", (guint)major, (guint)minor);
	fu_device_set_version(device, version);

	/* success */
	return TRUE;
}

/**
 * fu_realtek_scaler_hid_device_reload:
 * @device: a #FuDevice
 * @error: (nullable): optional return location for an error
 *
 * Re-reads the firmware version after the device has re-enumerated, retrying
 * while the device is still starting up.
 *
 * Returns: %TRUE on success
 **/
static gboolean
fu_realtek_scaler_hid_device_reload(FuDevice *device, GError **error)
{
	/* the device may still be starting up when the replug has been seen */
	return fu_device_retry_full(device,
				    fu_realtek_scaler_hid_device_ensure_version_cb,
				    FU_REALTEK_SCALER_HID_RETRY_MAX,
				    FU_REALTEK_SCALER_HID_RETRY_DELAY,
				    NULL,
				    error);
}

/**
 * fu_realtek_scaler_hid_device_attach:
 * @device: a #FuDevice
 * @progress: a #FuProgress
 * @error: (nullable): optional return location for an error
 *
 * Starts the device running the new image and asks the daemon to wait for it to
 * re-enumerate before it is queried again.
 *
 * Returns: %TRUE on success
 **/
static gboolean
fu_realtek_scaler_hid_device_attach(FuDevice *device, FuProgress *progress, GError **error)
{
	FuRealtekScalerHidDevice *self = FU_REALTEK_SCALER_HID_DEVICE(device);
	g_autoptr(GError) error_local = NULL;

	/* the engine also calls ->attach() to recover after a *failed* update,
	 * and the device is still running the old image then, so do not reset it
	 * as it would never come back on the bus */
	if (!self->firmware_written)
		return TRUE;

	/* run the image that was just committed, the device ignores a failed
	 * reset as it may already have reset itself when the update finished */
	if (!fu_realtek_scaler_hid_device_reset(self, &error_local))
		g_debug("ignoring reset failure: %s", error_local->message);

	/* the reset takes the device off the bus, so wait for it to come back
	 * before the new version is read back in ->reload() */
	fu_device_add_flag(device, FWUPD_DEVICE_FLAG_WAIT_FOR_REPLUG);

	/* success */
	return TRUE;
}

/**
 * fu_realtek_scaler_hid_device_set_progress:
 * @device: a #FuDevice
 * @progress: a #FuProgress
 *
 * Sets the progress steps for the update flow.
 **/
static void
fu_realtek_scaler_hid_device_set_progress(FuDevice *device, FuProgress *progress)
{
	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_add_step(progress, FWUPD_STATUS_DECOMPRESSING, 0, "prepare-fw");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 0, "detach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 98, "write");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 2, "attach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_BUSY, 0, "reload");
}

/**
 * fu_realtek_scaler_hid_device_setup:
 * @device: a #FuDevice
 * @error: (nullable): optional return location for an error
 *
 * Sets up the device, reading the firmware version.
 *
 * Returns: %TRUE on success
 **/
static gboolean
fu_realtek_scaler_hid_device_setup(FuDevice *device, GError **error)
{
	/* FuHidDevice->setup */
	if (!FU_DEVICE_CLASS(fu_realtek_scaler_hid_device_parent_class)->setup(device, error))
		return FALSE;

	/* the device may still be starting up if it has just re-enumerated, and a
	 * single version request would stop it being added at all */
	if (!fu_device_retry_full(device,
				  fu_realtek_scaler_hid_device_ensure_version_cb,
				  FU_REALTEK_SCALER_HID_RETRY_MAX,
				  FU_REALTEK_SCALER_HID_RETRY_DELAY,
				  NULL,
				  error)) {
		g_prefix_error_literal(error, "failed to read FW version: ");
		return FALSE;
	}

	/* success */
	return TRUE;
}

/**
 * fu_realtek_scaler_hid_device_init:
 * @self: a #FuRealtekScalerHidDevice
 *
 * Initializes the device instance.
 **/
static void
fu_realtek_scaler_hid_device_init(FuRealtekScalerHidDevice *self)
{
	fu_device_add_protocol(FU_DEVICE(self), "com.realtek.scaler-hid");
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_UPDATABLE);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_UNSIGNED_PAYLOAD);
	fu_device_set_version_format(FU_DEVICE(self), FWUPD_VERSION_FORMAT_QUAD);
	/* the reset reboots the scaler, so it takes much longer to come back on
	 * the bus than the re-enumerate default of 10 seconds */
	fu_device_set_remove_delay(FU_DEVICE(self), FU_DEVICE_REMOVE_DELAY_USER_REPLUG);
}

/**
 * fu_realtek_scaler_hid_device_class_init:
 * @klass: a #FuRealtekScalerHidDeviceClass
 *
 * Initializes the device class, registering the vfuncs.
 **/
static void
fu_realtek_scaler_hid_device_class_init(FuRealtekScalerHidDeviceClass *klass)
{
	FuDeviceClass *device_class = FU_DEVICE_CLASS(klass);
	device_class->setup = fu_realtek_scaler_hid_device_setup;
	device_class->check_firmware = fu_realtek_scaler_hid_device_check_firmware;
	device_class->write_firmware = fu_realtek_scaler_hid_device_write_firmware;
	device_class->attach = fu_realtek_scaler_hid_device_attach;
	device_class->reload = fu_realtek_scaler_hid_device_reload;
	device_class->set_progress = fu_realtek_scaler_hid_device_set_progress;
}
