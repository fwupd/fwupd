/*
 * Copyright 2026 Aaron Ye <aaron_ye@ilitek.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-ilitek-tddi-device.h"
#include "fu-ilitek-tddi-firmware.h"
#include "fu-ilitek-tddi-struct.h"

/* every command is sent as a feature report of at least this size */
#define FU_ILITEK_TDDI_DEVICE_CMD_SIZE_MIN 16
/* replies longer than this need the 03 B4 form */
#define FU_ILITEK_TDDI_DEVICE_SHORT_READ_LEN_MAX 93
/* bytes added to the requested read length: report ID, packet ID and length */
#define FU_ILITEK_TDDI_DEVICE_RES_OVERHEAD 3
/* delay after a command that has no reply, in ms */
#define FU_ILITEK_TDDI_DEVICE_CMD_DELAY 2
/* after turning off the touch reports, before the AP can be disturbed by an ICE read, in ms */
#define FU_ILITEK_TDDI_DEVICE_REPORTS_OFF_DELAY 100
/* tries to read the chip ID, and the time for the AP to restart in between, in ms */
#define FU_ILITEK_TDDI_DEVICE_CHIP_ID_RETRIES	  3
#define FU_ILITEK_TDDI_DEVICE_CHIP_ID_RETRY_DELAY 300
/* how long to wait for each reply report, in ms */
#define FU_ILITEK_TDDI_DEVICE_READ_TIMEOUT 600
/* touch reports and empty reset reports that may arrive before the reply */
#define FU_ILITEK_TDDI_DEVICE_STALE_REPORTS_MAX 10
/* GetAllInformation reply length, as the daemon */
#define FU_ILITEK_TDDI_DEVICE_ALL_INFO_READ_LEN 97
/* how long the IC may take before it signals that a long reply is ready, in ms */
#define FU_ILITEK_TDDI_DEVICE_LONG_READ_TIMEOUT 5000
/* size of the feature report that holds a long reply */
#define FU_ILITEK_TDDI_DEVICE_LONG_RES_SIZE 300
/* the daemon waits this long before it reads a long reply again, in ms */
#define FU_ILITEK_TDDI_DEVICE_LONG_RES_RETRY_DELAY 1000
/* GetCoreVersion reply: cmd, then 4 version bytes; the bootloader returns zeros */
#define FU_ILITEK_TDDI_DEVICE_CORE_VERSION_READ_LEN 5
/* GetBootloaderVersion reply: cmd, then 4 version bytes */
#define FU_ILITEK_TDDI_DEVICE_BL_VERSION_READ_LEN 5
/* time for the IC to switch between AP and bootloader, in ms */
#define FU_ILITEK_TDDI_DEVICE_MODE_CHANGE_DELAY 100
/* time for the IC to boot after a whole chip reset, in ms */
#define FU_ILITEK_TDDI_DEVICE_RESET_DELAY 270

/* values used with the ICE registers */
#define FU_ILITEK_TDDI_DEVICE_CRC_STATUS_DONE 0x02
#define FU_ILITEK_TDDI_DEVICE_FLASH_KEY	      0x66AA55
#define FU_ILITEK_TDDI_DEVICE_FLASH_DUMMY     0xFF

/* SPI flash geometry and timing, as the daemon */
#define FU_ILITEK_TDDI_DEVICE_FLASH_SECTOR_SIZE	       0x1000
#define FU_ILITEK_TDDI_DEVICE_FLASH_STATUS_BUSY	       0x03 /* WIP and WEL */
#define FU_ILITEK_TDDI_DEVICE_FLASH_WRITE_ENABLE_DELAY 30   /* ms */
#define FU_ILITEK_TDDI_DEVICE_FLASH_DONE_DELAY	       20   /* ms, after erasing or writing */
#define FU_ILITEK_TDDI_DEVICE_FLASH_BUSY_RETRIES       100
#define FU_ILITEK_TDDI_DEVICE_ERASE_RETRIES	       25
#define FU_ILITEK_TDDI_DEVICE_CRC_RETRIES	       100
#define FU_ILITEK_TDDI_DEVICE_POLL_DELAY	       4 /* ms */
#define FU_ILITEK_TDDI_DEVICE_SPI_STATUS_READ_LEN      2 /* cmd, then the status byte */
#define FU_ILITEK_TDDI_DEVICE_CRC_SIZE		       4

struct _FuIlitekTddiDevice {
	FuHidrawDevice parent_instance;
	guint32 fw_mp_version;
	guint32 chip_id;
	guint32 flash_id;
	guint32 flash_lock_mask;
	guint32 flash_lock_value;
	guint32 flash_unlock_mask;
	guint32 flash_unlock_value;
	guint32 flash_otp_mask;
};

G_DEFINE_TYPE(FuIlitekTddiDevice, fu_ilitek_tddi_device, FU_TYPE_HIDRAW_DEVICE)

static void
fu_ilitek_tddi_device_to_string(FuDevice *device, guint idt, GString *str)
{
	FuIlitekTddiDevice *self = FU_ILITEK_TDDI_DEVICE(device);
	fwupd_codec_string_append_hex(str, idt, "FwMpVersion", self->fw_mp_version);
	fwupd_codec_string_append_hex(str, idt, "ChipId", self->chip_id);
	fwupd_codec_string_append_hex(str, idt, "FlashId", self->flash_id);
	fwupd_codec_string_append_hex(str, idt, "FlashLockMask", self->flash_lock_mask);
	fwupd_codec_string_append_hex(str, idt, "FlashLockValue", self->flash_lock_value);
	fwupd_codec_string_append_hex(str, idt, "FlashUnlockMask", self->flash_unlock_mask);
	fwupd_codec_string_append_hex(str, idt, "FlashUnlockValue", self->flash_unlock_value);
	fwupd_codec_string_append_hex(str, idt, "FlashOtpMask", self->flash_otp_mask);
}

/* send 03 B3 wlen rlen cascade + payload; the cascade byte selects the master IC */
static gboolean
fu_ilitek_tddi_device_send_cmd(FuIlitekTddiDevice *self,
			       const guint8 *buf,
			       gsize bufsz,
			       gsize read_len,
			       GError **error)
{
	g_autoptr(FuStructIlitekTddiHidCmd) st = fu_struct_ilitek_tddi_hid_cmd_new();

	if (bufsz == 0 || bufsz > G_MAXUINT8) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "invalid command size 0x%x",
			    (guint)bufsz);
		return FALSE;
	}
	if (read_len > FU_ILITEK_TDDI_DEVICE_SHORT_READ_LEN_MAX) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "read length 0x%x needs a long command",
			    (guint)read_len);
		return FALSE;
	}

	fu_struct_ilitek_tddi_hid_cmd_set_write_len(st, bufsz);
	fu_struct_ilitek_tddi_hid_cmd_set_read_len(st, read_len);
	g_byte_array_append(st->buf, buf, bufsz);
	if (st->buf->len < FU_ILITEK_TDDI_DEVICE_CMD_SIZE_MIN)
		fu_byte_array_set_size(st->buf, FU_ILITEK_TDDI_DEVICE_CMD_SIZE_MIN, 0x0);
	fu_dump_raw(G_LOG_DOMAIN, "HidWrite", st->buf->data, st->buf->len);
	if (!fu_hidraw_device_set_feature(FU_HIDRAW_DEVICE(self),
					  st->buf->data,
					  st->buf->len,
					  FU_IOCTL_FLAG_NONE,
					  error)) {
		g_prefix_error(error, "failed to send cmd 0x%02x: ", buf[0]);
		return FALSE;
	}

	/* the IC needs a short gap before the next command */
	if (read_len == 0)
		fu_device_sleep(FU_DEVICE(self), FU_ILITEK_TDDI_DEVICE_CMD_DELAY);
	return TRUE;
}

/* read the reply to @cmd, skipping touch and reset reports; returns the data after the cmd byte;
 * with @zero_reply_ok an all-zero reply is accepted too, which is how the bootloader answers
 * commands it does not know, including the cmd byte */
static GByteArray *
fu_ilitek_tddi_device_read_res(FuIlitekTddiDevice *self,
			       guint8 cmd,
			       gsize read_len,
			       gboolean zero_reply_ok,
			       GError **error)
{
	gsize bufsz = read_len + FU_ILITEK_TDDI_DEVICE_RES_OVERHEAD;
	g_autofree guint8 *buf = g_malloc0(bufsz);

	for (guint i = 0; i < FU_ILITEK_TDDI_DEVICE_STALE_REPORTS_MAX; i++) {
		gsize bytes_read = 0;
		guint8 packet_id;
		g_autoptr(FuStructIlitekTddiHidRes) st_res = NULL;
		g_autoptr(GByteArray) data = NULL;
		g_autoptr(GError) error_local = NULL;

		if (!fu_udev_device_read(FU_UDEV_DEVICE(self),
					 buf,
					 bufsz,
					 &bytes_read,
					 FU_ILITEK_TDDI_DEVICE_READ_TIMEOUT,
					 FU_IO_CHANNEL_FLAG_SINGLE_SHOT,
					 error)) {
			g_prefix_error(error, "failed to read reply to cmd 0x%02x: ", cmd);
			return NULL;
		}
		fu_dump_raw(G_LOG_DOMAIN, "HidRead", buf, bytes_read);

		st_res = fu_struct_ilitek_tddi_hid_res_parse(buf, bytes_read, 0x0, &error_local);
		if (st_res == NULL) {
			g_debug("ignoring report: %s", error_local->message);
			continue;
		}
		packet_id = fu_struct_ilitek_tddi_hid_res_get_packet_id(st_res);
		if (packet_id != FU_ILITEK_TDDI_PACKET_ID_SHORT_CMD &&
		    packet_id != FU_ILITEK_TDDI_PACKET_ID_CASCADE_SHORT_CMD) {
			g_debug("ignoring report with packet ID 0x%02x", packet_id);
			continue;
		}
		if (fu_struct_ilitek_tddi_hid_res_get_cmd(st_res) != cmd &&
		    !(zero_reply_ok && fu_struct_ilitek_tddi_hid_res_get_cmd(st_res) == 0x0)) {
			g_debug("ignoring reply to cmd 0x%02x",
				fu_struct_ilitek_tddi_hid_res_get_cmd(st_res));
			continue;
		}
		if (bytes_read < bufsz) {
			g_debug(
			    "ignoring truncated reply to cmd 0x%02x, got 0x%x bytes, expected 0x%x",
			    cmd,
			    (guint)bytes_read,
			    (guint)bufsz);
			continue;
		}

		data = g_byte_array_new();
		g_byte_array_append(data,
				    buf + FU_STRUCT_ILITEK_TDDI_HID_RES_SIZE,
				    bytes_read - FU_STRUCT_ILITEK_TDDI_HID_RES_SIZE);
		return g_steal_pointer(&data);
	}

	g_set_error(error,
		    FWUPD_ERROR,
		    FWUPD_ERROR_INVALID_DATA,
		    "no reply to cmd 0x%02x within %u reports",
		    cmd,
		    (guint)FU_ILITEK_TDDI_DEVICE_STALE_REPORTS_MAX);
	return NULL;
}

/* wait for the 03 A4 input report that says a long reply is ready; touch reports and
 * replies left over from earlier commands can arrive first and are skipped */
static gboolean
fu_ilitek_tddi_device_wait_long_res(FuIlitekTddiDevice *self, guint8 cmd, GError **error)
{
	g_autoptr(GTimer) timer = g_timer_new();

	while (TRUE) {
		gsize bytes_read = 0;
		guint elapsed_ms = g_timer_elapsed(timer, NULL) * 1000;
		guint8 notify[FU_ILITEK_TDDI_DEVICE_CMD_SIZE_MIN] = {0};

		if (elapsed_ms >= FU_ILITEK_TDDI_DEVICE_LONG_READ_TIMEOUT) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_TIMED_OUT,
				    "no reply to cmd 0x%02x",
				    cmd);
			return FALSE;
		}
		if (!fu_udev_device_read(FU_UDEV_DEVICE(self),
					 notify,
					 sizeof(notify),
					 &bytes_read,
					 FU_ILITEK_TDDI_DEVICE_LONG_READ_TIMEOUT - elapsed_ms,
					 FU_IO_CHANNEL_FLAG_SINGLE_SHOT,
					 error)) {
			g_prefix_error(error, "no reply to cmd 0x%02x: ", cmd);
			return FALSE;
		}
		fu_dump_raw(G_LOG_DOMAIN, "HidRead", notify, bytes_read);
		if (bytes_read >= 2 && notify[0] == FU_ILITEK_TDDI_REPORT_ID_CMD &&
		    notify[1] == FU_ILITEK_TDDI_PACKET_ID_LONG_CMD)
			return TRUE;
		g_debug("ignoring input report 0x%02x", notify[0]);
	}
}

/* 03 B4 wlen rlen cascade + payload; the IC sends an input report when the reply is
 * ready, which is then fetched as feature report 0x05 */
static GByteArray *
fu_ilitek_tddi_device_long_cmd(FuIlitekTddiDevice *self,
			       const guint8 *buf,
			       gsize bufsz,
			       gsize read_len,
			       GError **error)
{
	g_autoptr(FuStructIlitekTddiHidLongCmd) st = fu_struct_ilitek_tddi_hid_long_cmd_new();
	g_autoptr(GByteArray) res = g_byte_array_new();

	fu_struct_ilitek_tddi_hid_long_cmd_set_write_len(st, bufsz);
	fu_struct_ilitek_tddi_hid_long_cmd_set_read_len(st, read_len);
	g_byte_array_append(st->buf, buf, bufsz);
	if (st->buf->len < FU_ILITEK_TDDI_DEVICE_CMD_SIZE_MIN)
		fu_byte_array_set_size(st->buf, FU_ILITEK_TDDI_DEVICE_CMD_SIZE_MIN, 0x0);
	fu_dump_raw(G_LOG_DOMAIN, "HidWrite", st->buf->data, st->buf->len);
	if (!fu_hidraw_device_set_feature(FU_HIDRAW_DEVICE(self),
					  st->buf->data,
					  st->buf->len,
					  FU_IOCTL_FLAG_NONE,
					  error)) {
		g_prefix_error(error, "failed to send cmd 0x%02x: ", buf[0]);
		return NULL;
	}
	if (!fu_ilitek_tddi_device_wait_long_res(self, buf[0], error))
		return NULL;

	/* the daemon tries a second time after a delay, as the read sometimes fails */
	fu_byte_array_set_size(res, FU_ILITEK_TDDI_DEVICE_LONG_RES_SIZE, 0x0);
	for (guint i = 0;; i++) {
		g_autoptr(GError) error_local = NULL;

		res->data[0] = FU_ILITEK_TDDI_REPORT_ID_LONG;
		if (fu_hidraw_device_get_feature(FU_HIDRAW_DEVICE(self),
						 res->data,
						 res->len,
						 FU_IOCTL_FLAG_NONE,
						 &error_local))
			break;
		if (i > 0) {
			g_propagate_prefixed_error(error,
						   g_steal_pointer(&error_local),
						   "failed to read reply to cmd 0x%02x: ",
						   buf[0]);
			return NULL;
		}
		g_debug("retrying reply to cmd 0x%02x: %s", buf[0], error_local->message);
		fu_device_sleep(FU_DEVICE(self), FU_ILITEK_TDDI_DEVICE_LONG_RES_RETRY_DELAY);
	}
	fu_dump_raw(G_LOG_DOMAIN, "HidGetFeature", res->data, read_len + 2);
	return g_steal_pointer(&res);
}

/* 2F -> TP, firmware, core, panel and pen information in one reply */
static gboolean
fu_ilitek_tddi_device_ensure_all_info(FuIlitekTddiDevice *self, GError **error)
{
	const guint8 buf[] = {FU_ILITEK_TDDI_CMD_GET_ALL_INFORMATION};
	g_autoptr(GByteArray) res = NULL;
	g_autoptr(FuStructIlitekTddiAllInfo) st = NULL;

	res = fu_ilitek_tddi_device_long_cmd(self,
					     buf,
					     sizeof(buf),
					     FU_ILITEK_TDDI_DEVICE_ALL_INFO_READ_LEN,
					     error);
	if (res == NULL)
		return FALSE;
	st = fu_struct_ilitek_tddi_all_info_parse(res->data, res->len, 0x0, error);
	if (st == NULL)
		return FALSE;
	fu_device_set_version_raw(FU_DEVICE(self),
				  fu_struct_ilitek_tddi_all_info_get_fw_version(st));
	self->fw_mp_version = fu_struct_ilitek_tddi_all_info_get_mp_version(st);
	return TRUE;
}

/* 03 A3 03 00 01 24 xx: the touch report switch only accepts the form without a cascade byte */
static gboolean
fu_ilitek_tddi_device_set_reports(FuIlitekTddiDevice *self, gboolean enable, GError **error)
{
	const guint8 buf[] = {
	    FU_ILITEK_TDDI_CMD_HID_REPORT_CTRL,
	    FU_ILITEK_TDDI_CTRL_HID_REPORT,
	    enable ? FU_ILITEK_TDDI_CTRL_STATE_ENABLE : FU_ILITEK_TDDI_CTRL_STATE_DISABLE,
	};
	g_autoptr(FuStructIlitekTddiHidLegacyCmd) st = fu_struct_ilitek_tddi_hid_legacy_cmd_new();

	fu_struct_ilitek_tddi_hid_legacy_cmd_set_write_len(st, sizeof(buf));
	g_byte_array_append(st->buf, buf, sizeof(buf));
	fu_byte_array_set_size(st->buf, FU_ILITEK_TDDI_DEVICE_CMD_SIZE_MIN, 0x0);
	fu_dump_raw(G_LOG_DOMAIN, "HidWrite", st->buf->data, st->buf->len);
	if (!fu_hidraw_device_set_feature(FU_HIDRAW_DEVICE(self),
					  st->buf->data,
					  st->buf->len,
					  FU_IOCTL_FLAG_NONE,
					  error)) {
		g_prefix_error(error, "failed to %s reports: ", enable ? "enable" : "disable");
		return FALSE;
	}
	fu_device_sleep(FU_DEVICE(self), FU_ILITEK_TDDI_DEVICE_CMD_DELAY);
	return TRUE;
}

/* used when there is already an error to return */
static void
fu_ilitek_tddi_device_restore_reports(FuIlitekTddiDevice *self)
{
	g_autoptr(GError) error_local = NULL;
	if (!fu_ilitek_tddi_device_set_reports(self, TRUE, &error_local))
		g_warning("%s", error_local->message);
}

/* ICE write: 25 addr[3] value[size], little endian */
static gboolean
fu_ilitek_tddi_device_ice_write(FuIlitekTddiDevice *self,
				guint32 addr,
				guint32 value,
				gsize size,
				GError **error)
{
	g_autoptr(FuStructIlitekTddiIceCmd) st = fu_struct_ilitek_tddi_ice_cmd_new();

	g_return_val_if_fail(size >= 1 && size <= sizeof(guint32), FALSE);

	fu_struct_ilitek_tddi_ice_cmd_set_addr(st, addr);
	for (gsize i = 0; i < size; i++)
		fu_byte_array_append_uint8(st->buf, (value >> (8 * i)) & 0xFF);
	if (!fu_ilitek_tddi_device_send_cmd(self, st->buf->data, st->buf->len, 0, error)) {
		g_prefix_error(error, "failed to write register 0x%05x: ", addr);
		return FALSE;
	}
	return TRUE;
}

static gboolean
fu_ilitek_tddi_device_ice_write_u8(FuIlitekTddiDevice *self,
				   guint32 addr,
				   guint8 value,
				   GError **error)
{
	return fu_ilitek_tddi_device_ice_write(self, addr, value, sizeof(value), error);
}

/* ICE read: 25 addr[3], the reply has the value in its first @size bytes, little endian */
static gboolean
fu_ilitek_tddi_device_ice_read(FuIlitekTddiDevice *self,
			       guint32 addr,
			       guint32 *value,
			       gsize size,
			       GError **error)
{
	gsize read_len = size + FU_STRUCT_ILITEK_TDDI_ICE_CMD_SIZE;
	g_autoptr(FuStructIlitekTddiIceCmd) st = fu_struct_ilitek_tddi_ice_cmd_new();
	g_autoptr(GByteArray) res = NULL;

	g_return_val_if_fail(size >= 1 && size <= sizeof(guint32), FALSE);

	fu_struct_ilitek_tddi_ice_cmd_set_addr(st, addr);
	if (!fu_ilitek_tddi_device_send_cmd(self, st->buf->data, st->buf->len, read_len, error))
		return FALSE;
	res = fu_ilitek_tddi_device_read_res(self, FU_ILITEK_TDDI_CMD_ICE, read_len, FALSE, error);
	if (res == NULL) {
		g_prefix_error(error, "failed to read register 0x%05x: ", addr);
		return FALSE;
	}
	if (res->len < size) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "register 0x%05x: reply too short",
			    addr);
		return FALSE;
	}
	*value = 0;
	for (gsize i = 0; i < size; i++)
		*value |= (guint32)res->data[i] << (8 * i);
	return TRUE;
}

/* F6 23, then 23: the bootloader replies with zeros, the AP with its core version */
static gboolean
fu_ilitek_tddi_device_ensure_mode(FuIlitekTddiDevice *self, GError **error)
{
	const guint8 buf_ctrl[] = {
	    FU_ILITEK_TDDI_CMD_READ_DATA_CTRL,
	    FU_ILITEK_TDDI_CMD_GET_CORE_VERSION,
	};
	const guint8 buf_cmd[] = {FU_ILITEK_TDDI_CMD_GET_CORE_VERSION};
	gboolean is_zero = TRUE;
	g_autoptr(GByteArray) res = NULL;

	if (!fu_ilitek_tddi_device_send_cmd(self, buf_ctrl, sizeof(buf_ctrl), 0, error))
		return FALSE;
	if (!fu_ilitek_tddi_device_send_cmd(self,
					    buf_cmd,
					    sizeof(buf_cmd),
					    FU_ILITEK_TDDI_DEVICE_CORE_VERSION_READ_LEN,
					    error))
		return FALSE;
	res = fu_ilitek_tddi_device_read_res(self,
					     FU_ILITEK_TDDI_CMD_GET_CORE_VERSION,
					     FU_ILITEK_TDDI_DEVICE_CORE_VERSION_READ_LEN,
					     TRUE,
					     error);
	if (res == NULL)
		return FALSE;
	for (guint i = 0; i < res->len; i++) {
		if (res->data[i] != 0x0) {
			is_zero = FALSE;
			break;
		}
	}
	if (is_zero)
		fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_IS_BOOTLOADER);
	else
		fu_device_remove_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_IS_BOOTLOADER);
	return TRUE;
}

/* 81 -> bootloader version, big endian; zero means the bootloader is not running */
static gboolean
fu_ilitek_tddi_device_ensure_bl_version(FuIlitekTddiDevice *self, GError **error)
{
	const guint8 buf[] = {FU_ILITEK_TDDI_CMD_GET_BOOTLOADER_VERSION};
	guint32 version_raw = 0;
	g_autofree gchar *version = NULL;
	g_autoptr(GByteArray) res = NULL;

	if (!fu_ilitek_tddi_device_send_cmd(self,
					    buf,
					    sizeof(buf),
					    FU_ILITEK_TDDI_DEVICE_BL_VERSION_READ_LEN,
					    error))
		return FALSE;
	res = fu_ilitek_tddi_device_read_res(self,
					     FU_ILITEK_TDDI_CMD_GET_BOOTLOADER_VERSION,
					     FU_ILITEK_TDDI_DEVICE_BL_VERSION_READ_LEN,
					     TRUE,
					     error);
	if (res == NULL)
		return FALSE;
	if (!fu_memread_uint32_safe(res->data, res->len, 0x0, &version_raw, G_BIG_ENDIAN, error))
		return FALSE;
	if (version_raw == 0) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "bootloader version was zero");
		return FALSE;
	}
	version = fu_version_from_uint32(version_raw, FWUPD_VERSION_FORMAT_QUAD);
	fu_device_set_version_bootloader(FU_DEVICE(self), version);
	return TRUE;
}

/* the chip ID is split over two registers on newer chips such as the ILI79900A */
static gboolean
fu_ilitek_tddi_device_ensure_chip_id(FuIlitekTddiDevice *self, GError **error)
{
	guint32 pid = 0;

	if (!fu_ilitek_tddi_device_ice_read(self, FU_ILITEK_TDDI_REG_PID, &pid, 4, error))
		return FALSE;
	if (pid == 0) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "chip ID was zero");
		return FALSE;
	}
	if ((pid >> 28) == 0xF) {
		guint32 pid2 = 0;
		if (!fu_ilitek_tddi_device_ice_read(self, FU_ILITEK_TDDI_REG_PID2, &pid2, 4, error))
			return FALSE;
		self->chip_id = ((pid2 & 0xFFFF) << 12) + ((pid & 0x0FFF0000) >> 16);
	} else {
		self->chip_id = pid >> 16;
	}
	g_debug("PID 0x%08x, chip ID 0x%x", pid, self->chip_id);
	return TRUE;
}

/* send a SPI flash opcode through the ICE registers, keeping the flash selected */
static gboolean
fu_ilitek_tddi_device_flash_begin(FuIlitekTddiDevice *self, guint8 opcode, GError **error)
{
	if (!fu_ilitek_tddi_device_ice_write_u8(self, FU_ILITEK_TDDI_REG_FLASH_CS, 0x0, error))
		return FALSE;
	if (!fu_ilitek_tddi_device_ice_write(self,
					     FU_ILITEK_TDDI_REG_FLASH_KEY,
					     FU_ILITEK_TDDI_DEVICE_FLASH_KEY,
					     3,
					     error))
		return FALSE;
	return fu_ilitek_tddi_device_ice_write_u8(self, FU_ILITEK_TDDI_REG_FLASH_TX, opcode, error);
}

static gboolean
fu_ilitek_tddi_device_flash_end(FuIlitekTddiDevice *self, GError **error)
{
	return fu_ilitek_tddi_device_ice_write_u8(self, FU_ILITEK_TDDI_REG_FLASH_CS, 0x1, error);
}

/* flash addresses are 24 bit, big endian */
static gboolean
fu_ilitek_tddi_device_flash_write_addr(FuIlitekTddiDevice *self, guint32 addr, GError **error)
{
	guint8 buf[3] = {0};

	fu_memwrite_uint24(buf, addr, G_BIG_ENDIAN);
	for (guint i = 0; i < sizeof(buf); i++) {
		if (!fu_ilitek_tddi_device_ice_write_u8(self,
							FU_ILITEK_TDDI_REG_FLASH_TX,
							buf[i],
							error))
			return FALSE;
	}
	return TRUE;
}

/* clock one byte out of the SPI flash */
static gboolean
fu_ilitek_tddi_device_flash_read_byte(FuIlitekTddiDevice *self, guint8 *value, GError **error)
{
	guint32 tmp = 0;

	if (!fu_ilitek_tddi_device_ice_write_u8(self,
						FU_ILITEK_TDDI_REG_FLASH_TX,
						FU_ILITEK_TDDI_DEVICE_FLASH_DUMMY,
						error))
		return FALSE;
	if (!fu_ilitek_tddi_device_ice_read(self, FU_ILITEK_TDDI_REG_FLASH_RX, &tmp, 1, error))
		return FALSE;
	*value = tmp;
	return TRUE;
}

/* JEDEC ID, used to load the flash protection settings from the quirk file */
static gboolean
fu_ilitek_tddi_device_ensure_flash_id(FuIlitekTddiDevice *self, GError **error)
{
	guint8 buf[3] = {0};

	if (!fu_ilitek_tddi_device_flash_begin(self, FU_ILITEK_TDDI_SPI_CMD_READ_JEDEC_ID, error))
		return FALSE;
	for (guint i = 0; i < sizeof(buf); i++) {
		if (!fu_ilitek_tddi_device_flash_read_byte(self, &buf[i], error))
			return FALSE;
	}
	if (!fu_ilitek_tddi_device_flash_end(self, error))
		return FALSE;
	self->flash_id = fu_memread_uint24(buf, G_BIG_ENDIAN);
	return TRUE;
}

static gboolean
fu_ilitek_tddi_device_wait_for_bootloader_cb(FuDevice *device, gpointer user_data, GError **error)
{
	FuIlitekTddiDevice *self = FU_ILITEK_TDDI_DEVICE(device);

	if (!fu_ilitek_tddi_device_ensure_mode(self, error))
		return FALSE;
	if (!fu_device_has_flag(device, FWUPD_DEVICE_FLAG_IS_BOOTLOADER)) {
		g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_BUSY, "still in runtime mode");
		return FALSE;
	}
	return TRUE;
}

/* also used after attach, so that the new version is shown */
static gboolean
fu_ilitek_tddi_device_reload(FuDevice *device, GError **error)
{
	FuIlitekTddiDevice *self = FU_ILITEK_TDDI_DEVICE(device);
	g_autoptr(GError) error_local = NULL;

	/* not every AP replies to the bootloader check, so only trust a zero reply */
	if (!fu_ilitek_tddi_device_ensure_mode(self, &error_local)) {
		g_debug("assuming runtime mode: %s", error_local->message);
		fu_device_remove_flag(device, FWUPD_DEVICE_FLAG_IS_BOOTLOADER);
	}

	/* an interrupted update leaves the IC in the bootloader: offer any firmware */
	if (fu_device_has_flag(device, FWUPD_DEVICE_FLAG_IS_BOOTLOADER)) {
		if (!fu_ilitek_tddi_device_ensure_bl_version(self, error))
			return FALSE;
		fu_device_set_version_raw(device, 0x0);
		return TRUE;
	}

	/* AP firmware version, as the daemon after an update */
	if (!fu_ilitek_tddi_device_ensure_all_info(self, error))
		return FALSE;

	/* success */
	return TRUE;
}

/* an ICE read while the AP is reporting touches can make the IC restart, which also turns the
 * reports back on */
static gboolean
fu_ilitek_tddi_device_ensure_chip_id_cb(FuDevice *device, gpointer user_data, GError **error)
{
	FuIlitekTddiDevice *self = FU_ILITEK_TDDI_DEVICE(device);

	if (!fu_device_has_flag(device, FWUPD_DEVICE_FLAG_IS_BOOTLOADER)) {
		if (!fu_ilitek_tddi_device_set_reports(self, FALSE, error))
			return FALSE;
		fu_device_sleep(device, FU_ILITEK_TDDI_DEVICE_REPORTS_OFF_DELAY);
	}
	return fu_ilitek_tddi_device_ensure_chip_id(self, error);
}

/* different ILITEK chips can share a HID product ID, so the firmware has to match the chip ID
 * too; in runtime mode the touch reports are turned off while the registers are read */
static gboolean
fu_ilitek_tddi_device_ensure_chip_instance_id(FuIlitekTddiDevice *self, GError **error)
{
	FuDevice *device = FU_DEVICE(self);
	gboolean in_runtime = !fu_device_has_flag(device, FWUPD_DEVICE_FLAG_IS_BOOTLOADER);
	g_autofree gchar *chip_id = NULL;
	g_autoptr(GError) error_local = NULL;

	if (!fu_device_retry_full(device,
				  fu_ilitek_tddi_device_ensure_chip_id_cb,
				  FU_ILITEK_TDDI_DEVICE_CHIP_ID_RETRIES,
				  FU_ILITEK_TDDI_DEVICE_CHIP_ID_RETRY_DELAY,
				  NULL,
				  &error_local)) {
		if (in_runtime)
			fu_ilitek_tddi_device_restore_reports(self);
		g_propagate_error(error, g_steal_pointer(&error_local));
		return FALSE;
	}
	if (in_runtime) {
		if (!fu_ilitek_tddi_device_set_reports(self, TRUE, error))
			return FALSE;
	}

	chip_id = g_strdup_printf("%X", self->chip_id);
	fu_device_add_instance_strup(device, "CHIP", chip_id);
	return fu_device_build_instance_id(device, error, "HIDRAW", "VEN", "DEV", "CHIP", NULL);
}

static gboolean
fu_ilitek_tddi_device_setup(FuDevice *device, GError **error)
{
	FuIlitekTddiDevice *self = FU_ILITEK_TDDI_DEVICE(device);

	/* HidrawDevice->setup */
	if (!FU_DEVICE_CLASS(fu_ilitek_tddi_device_parent_class)->setup(device, error))
		return FALSE;

	/* also sets the bootloader flag */
	if (!fu_ilitek_tddi_device_reload(device, error))
		return FALSE;
	return fu_ilitek_tddi_device_ensure_chip_instance_id(self, error);
}

static gchar *
fu_ilitek_tddi_device_convert_version(FuDevice *device, guint64 version_raw)
{
	return fu_version_from_uint32(version_raw, fu_device_get_version_format(device));
}

/* write enable, needed before every status register write */
static gboolean
fu_ilitek_tddi_device_flash_write_enable(FuIlitekTddiDevice *self, GError **error)
{
	if (!fu_ilitek_tddi_device_flash_begin(self, FU_ILITEK_TDDI_SPI_CMD_WRITE_ENABLE, error))
		return FALSE;
	if (!fu_ilitek_tddi_device_flash_end(self, error))
		return FALSE;
	fu_device_sleep(FU_DEVICE(self), FU_ILITEK_TDDI_DEVICE_FLASH_WRITE_ENABLE_DELAY);
	return TRUE;
}

static gboolean
fu_ilitek_tddi_device_flash_wait_ready_cb(FuDevice *device, gpointer user_data, GError **error)
{
	FuIlitekTddiDevice *self = FU_ILITEK_TDDI_DEVICE(device);
	guint8 status = 0;

	if (!fu_ilitek_tddi_device_flash_begin(self, FU_ILITEK_TDDI_SPI_CMD_READ_STATUS, error))
		return FALSE;
	if (!fu_ilitek_tddi_device_flash_read_byte(self, &status, error))
		return FALSE;
	if (!fu_ilitek_tddi_device_flash_end(self, error))
		return FALSE;
	if ((status & FU_ILITEK_TDDI_DEVICE_FLASH_STATUS_BUSY) != 0) {
		g_set_error(error, FWUPD_ERROR, FWUPD_ERROR_BUSY, "flash busy: 0x%02x", status);
		return FALSE;
	}
	return TRUE;
}

/* all status registers, the first one in the lowest byte */
static gboolean
fu_ilitek_tddi_device_flash_read_status(FuIlitekTddiDevice *self, guint32 *status, GError **error)
{
	const guint8 opcodes[] = {
	    FU_ILITEK_TDDI_SPI_CMD_READ_STATUS,
	    FU_ILITEK_TDDI_SPI_CMD_READ_STATUS2,
	    FU_ILITEK_TDDI_SPI_CMD_READ_STATUS3,
	};

	*status = 0;
	for (guint i = 0; i < G_N_ELEMENTS(opcodes); i++) {
		guint8 tmp = 0;
		if (!fu_ilitek_tddi_device_flash_begin(self, opcodes[i], error))
			return FALSE;
		if (!fu_ilitek_tddi_device_flash_read_byte(self, &tmp, error))
			return FALSE;
		if (!fu_ilitek_tddi_device_flash_end(self, error))
			return FALSE;
		*status |= (guint32)tmp << (8 * i);
	}
	return TRUE;
}

static gboolean
fu_ilitek_tddi_device_flash_write_status(FuIlitekTddiDevice *self, guint32 status, GError **error)
{
	const guint8 opcodes[] = {
	    FU_ILITEK_TDDI_SPI_CMD_WRITE_STATUS,
	    FU_ILITEK_TDDI_SPI_CMD_WRITE_STATUS2,
	    FU_ILITEK_TDDI_SPI_CMD_WRITE_STATUS3,
	};

	for (guint i = 0; i < G_N_ELEMENTS(opcodes); i++) {
		if (!fu_ilitek_tddi_device_flash_write_enable(self, error))
			return FALSE;
		if (!fu_ilitek_tddi_device_flash_begin(self, opcodes[i], error))
			return FALSE;
		if (!fu_ilitek_tddi_device_ice_write_u8(self,
							FU_ILITEK_TDDI_REG_FLASH_TX,
							(status >> (8 * i)) & 0xFF,
							error))
			return FALSE;
		if (!fu_ilitek_tddi_device_flash_end(self, error))
			return FALSE;
		if (!fu_device_retry_full(FU_DEVICE(self),
					  fu_ilitek_tddi_device_flash_wait_ready_cb,
					  FU_ILITEK_TDDI_DEVICE_FLASH_BUSY_RETRIES,
					  0,
					  NULL,
					  error))
			return FALSE;
	}
	return TRUE;
}

/* unlocked leaves the bootloader area protected, using the bits from the quirk file */
static gboolean
fu_ilitek_tddi_device_flash_set_locked(FuIlitekTddiDevice *self, gboolean locked, GError **error)
{
	guint32 mask = locked ? self->flash_lock_mask : self->flash_unlock_mask;
	guint32 value = locked ? self->flash_lock_value : self->flash_unlock_value;
	guint32 status = 0;
	guint32 status_new;
	guint32 status_check = 0;

	if (!fu_ilitek_tddi_device_flash_read_status(self, &status, error))
		return FALSE;
	if ((status & self->flash_otp_mask) != 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "flash status register is OTP locked: 0x%06x",
			    status);
		return FALSE;
	}
	status_new = (status & ~mask) | (value & mask);
	g_debug("flash status 0x%06x -> 0x%06x", status, status_new);
	if (!fu_ilitek_tddi_device_flash_write_status(self, status_new, error))
		return FALSE;
	if (!fu_ilitek_tddi_device_flash_read_status(self, &status_check, error))
		return FALSE;
	if ((status_check & mask) != (status_new & mask)) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_WRITE,
			    "failed to %s flash, status 0x%06x, expected 0x%06x",
			    locked ? "lock" : "unlock",
			    status_check,
			    status_new);
		return FALSE;
	}
	return TRUE;
}

static gboolean
fu_ilitek_tddi_device_set_quirk_kv(FuDevice *device,
				   const gchar *key,
				   const gchar *value,
				   GError **error)
{
	FuIlitekTddiDevice *self = FU_ILITEK_TDDI_DEVICE(device);
	guint32 *value_u32 = NULL;

	if (g_strcmp0(key, "IlitekTddiFlashLockMask") == 0)
		value_u32 = &self->flash_lock_mask;
	else if (g_strcmp0(key, "IlitekTddiFlashLockValue") == 0)
		value_u32 = &self->flash_lock_value;
	else if (g_strcmp0(key, "IlitekTddiFlashUnlockMask") == 0)
		value_u32 = &self->flash_unlock_mask;
	else if (g_strcmp0(key, "IlitekTddiFlashUnlockValue") == 0)
		value_u32 = &self->flash_unlock_value;
	else if (g_strcmp0(key, "IlitekTddiFlashOtpMask") == 0)
		value_u32 = &self->flash_otp_mask;
	if (value_u32 != NULL) {
		guint64 tmp = 0;
		if (!fu_strtoull(value, &tmp, 0x0, G_MAXUINT32, FU_INTEGER_BASE_AUTO, error))
			return FALSE;
		*value_u32 = tmp;
		return TRUE;
	}

	/* failed */
	g_set_error_literal(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "quirk key not supported");
	return FALSE;
}

/* the CFI instance ID is shared with other plugins, so only use the keys from this one rather
 * than adding it to the device, which would also set the name of the flash part */
static gboolean
fu_ilitek_tddi_device_load_flash_quirks(FuIlitekTddiDevice *self, GError **error)
{
	FuDevice *device = FU_DEVICE(self);
	const gchar *keys[] = {
	    "IlitekTddiFlashLockMask",
	    "IlitekTddiFlashLockValue",
	    "IlitekTddiFlashUnlockMask",
	    "IlitekTddiFlashUnlockValue",
	    "IlitekTddiFlashOtpMask",
	};
	g_autofree gchar *instance_id = NULL;
	g_autofree gchar *guid = NULL;

	instance_id = g_strdup_printf("CFI\\FLASHID_%06X", self->flash_id);
	guid = fwupd_guid_hash_string(instance_id);
	for (guint i = 0; i < G_N_ELEMENTS(keys); i++) {
		const gchar *value =
		    fu_context_lookup_quirk_by_id(fu_device_get_context(device), guid, keys[i]);
		if (value == NULL)
			continue;
		if (!fu_ilitek_tddi_device_set_quirk_kv(device, keys[i], value, error)) {
			g_prefix_error(error, "invalid %s for %s: ", keys[i], instance_id);
			return FALSE;
		}
	}
	return TRUE;
}

/* the flash protection bits differ between flash parts */
static gboolean
fu_ilitek_tddi_device_flash_has_quirks(FuIlitekTddiDevice *self)
{
	return self->flash_lock_mask != 0 && self->flash_unlock_mask != 0;
}

static gboolean
fu_ilitek_tddi_device_flash_unlock(FuIlitekTddiDevice *self, GError **error)
{
	if (!fu_ilitek_tddi_device_load_flash_quirks(self, error))
		return FALSE;
	if (!fu_ilitek_tddi_device_flash_has_quirks(self)) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "no complete quirk entry for flash 0x%06x",
			    self->flash_id);
		return FALSE;
	}
	return fu_ilitek_tddi_device_flash_set_locked(self, FALSE, error);
}

/* also called by the engine when the write failed, so the flash is always locked again;
 * the whole chip reset boots the AP from flash and turns touch reports back on */
static gboolean
fu_ilitek_tddi_device_attach(FuDevice *device, FuProgress *progress, GError **error)
{
	FuIlitekTddiDevice *self = FU_ILITEK_TDDI_DEVICE(device);
	g_autoptr(GError) error_lock = NULL;

	/* like the vendor updater, only change the flash protection in bootloader mode */
	if (fu_device_has_flag(device, FWUPD_DEVICE_FLAG_IS_BOOTLOADER) &&
	    fu_ilitek_tddi_device_flash_has_quirks(self)) {
		if (!fu_ilitek_tddi_device_flash_set_locked(self, TRUE, &error_lock))
			g_debug("resetting with unlocked flash: %s", error_lock->message);
	}

	if (!fu_ilitek_tddi_device_ice_write(self,
					     FU_ILITEK_TDDI_REG_CHIP_RESET,
					     FU_ILITEK_TDDI_REG_CHIP_RESET_KEY,
					     4,
					     error)) {
		g_prefix_error_literal(error, "failed to reset: ");
		return FALSE;
	}
	fu_device_sleep(device, FU_ILITEK_TDDI_DEVICE_RESET_DELAY);
	fu_device_remove_flag(device, FWUPD_DEVICE_FLAG_IS_BOOTLOADER);

	/* the touch works again, but the flash is not protected */
	if (error_lock != NULL) {
		g_propagate_prefixed_error(error,
					   g_steal_pointer(&error_lock),
					   "failed to lock flash: ");
		return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_ilitek_tddi_device_detach(FuDevice *device, FuProgress *progress, GError **error)
{
	FuIlitekTddiDevice *self = FU_ILITEK_TDDI_DEVICE(device);
	gboolean in_runtime = !fu_device_has_flag(device, FWUPD_DEVICE_FLAG_IS_BOOTLOADER);

	/* touch reports would be mixed with the replies */
	if (in_runtime) {
		if (!fu_ilitek_tddi_device_set_reports(self, FALSE, error))
			return FALSE;
	}

	/* 8E: AP to bootloader; the device stays on the same hidraw node */
	if (in_runtime) {
		const guint8 buf[] = {FU_ILITEK_TDDI_CMD_SET_BOOTLOADER_MODE};
		if (!fu_ilitek_tddi_device_send_cmd(self, buf, sizeof(buf), 0, error)) {
			fu_ilitek_tddi_device_restore_reports(self);
			return FALSE;
		}
		fu_device_sleep(device, FU_ILITEK_TDDI_DEVICE_MODE_CHANGE_DELAY);
	}
	if (!fu_device_retry_full(device,
				  fu_ilitek_tddi_device_wait_for_bootloader_cb,
				  5,
				  FU_ILITEK_TDDI_DEVICE_MODE_CHANGE_DELAY,
				  NULL,
				  error)) {
		g_prefix_error_literal(error, "failed to enter bootloader: ");
		if (in_runtime)
			fu_ilitek_tddi_device_restore_reports(self);
		return FALSE;
	}

	/* like the vendor updater, only access the flash in bootloader mode; the engine only
	 * attaches after a failed write, not after a failed detach */
	if (!fu_ilitek_tddi_device_ensure_bl_version(self, error) ||
	    !fu_ilitek_tddi_device_ensure_flash_id(self, error) ||
	    !fu_ilitek_tddi_device_flash_unlock(self, error)) {
		g_autoptr(GError) error_local = NULL;
		g_prefix_error_literal(error, "failed to prepare flash: ");
		if (!fu_ilitek_tddi_device_attach(device, progress, &error_local))
			g_warning("failed to attach: %s", error_local->message);
		return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_ilitek_tddi_device_erase_wait_cb(FuDevice *device, gpointer user_data, GError **error)
{
	FuIlitekTddiDevice *self = FU_ILITEK_TDDI_DEVICE(device);
	const guint8 buf[] = {
	    FU_ILITEK_TDDI_CMD_SPI_PASSTHROUGH,
	    FU_ILITEK_TDDI_SPI_CMD_READ_STATUS,
	    FU_ILITEK_TDDI_DEVICE_FLASH_DUMMY,
	};
	g_autoptr(GByteArray) res = NULL;

	if (!fu_ilitek_tddi_device_send_cmd(self,
					    buf,
					    sizeof(buf),
					    FU_ILITEK_TDDI_DEVICE_SPI_STATUS_READ_LEN,
					    error))
		return FALSE;
	res = fu_ilitek_tddi_device_read_res(self,
					     FU_ILITEK_TDDI_CMD_SPI_PASSTHROUGH,
					     FU_ILITEK_TDDI_DEVICE_SPI_STATUS_READ_LEN,
					     FALSE,
					     error);
	if (res == NULL)
		return FALSE;
	if (res->len < 1) {
		g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA, "no status");
		return FALSE;
	}
	if ((res->data[0] & FU_ILITEK_TDDI_DEVICE_FLASH_STATUS_BUSY) != 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_BUSY,
			    "flash busy: 0x%02x",
			    res->data[0]);
		return FALSE;
	}
	return TRUE;
}

/* the bootloader forwards 84 xx to the SPI flash: write enable, sector erase, wait */
static gboolean
fu_ilitek_tddi_device_erase_sector(FuIlitekTddiDevice *self, guint32 addr, GError **error)
{
	const guint8 buf_we[] = {
	    FU_ILITEK_TDDI_CMD_SPI_PASSTHROUGH,
	    FU_ILITEK_TDDI_SPI_CMD_WRITE_ENABLE,
	};
	guint8 buf_erase[] = {
	    FU_ILITEK_TDDI_CMD_SPI_PASSTHROUGH,
	    FU_ILITEK_TDDI_SPI_CMD_SECTOR_ERASE,
	    0x0,
	    0x0,
	    0x0,
	};

	fu_memwrite_uint24(buf_erase + 2, addr, G_BIG_ENDIAN);
	if (!fu_ilitek_tddi_device_send_cmd(self, buf_we, sizeof(buf_we), 0, error))
		return FALSE;
	if (!fu_ilitek_tddi_device_send_cmd(self, buf_erase, sizeof(buf_erase), 0, error))
		return FALSE;
	if (!fu_device_retry_full(FU_DEVICE(self),
				  fu_ilitek_tddi_device_erase_wait_cb,
				  FU_ILITEK_TDDI_DEVICE_ERASE_RETRIES,
				  FU_ILITEK_TDDI_DEVICE_POLL_DELAY,
				  NULL,
				  error)) {
		g_prefix_error(error, "failed to erase 0x%06x: ", addr);
		return FALSE;
	}
	return TRUE;
}

static gboolean
fu_ilitek_tddi_device_erase(FuIlitekTddiDevice *self,
			    GPtrArray *imgs,
			    FuProgress *progress,
			    GError **error)
{
	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_set_steps(progress, imgs->len);
	for (guint i = 0; i < imgs->len; i++) {
		FuFirmware *img = g_ptr_array_index(imgs, i);
		guint32 start = fu_firmware_get_addr(img);
		guint32 end = start + fu_firmware_get_size(img) - 1;

		g_debug("erasing %s: 0x%06x to 0x%06x", fu_firmware_get_id(img), start, end);
		for (guint32 addr = start & ~(FU_ILITEK_TDDI_DEVICE_FLASH_SECTOR_SIZE - 1);
		     addr <= end;
		     addr += FU_ILITEK_TDDI_DEVICE_FLASH_SECTOR_SIZE) {
			if (!fu_ilitek_tddi_device_erase_sector(self, addr, error))
				return FALSE;
		}
		fu_progress_step_done(progress);
	}
	fu_device_sleep(FU_DEVICE(self), FU_ILITEK_TDDI_DEVICE_FLASH_DONE_DELAY);
	return TRUE;
}

/* one 2 KiB page as a single feature report; the bootloader does not reply */
static gboolean
fu_ilitek_tddi_device_write_page(FuIlitekTddiDevice *self, FuChunk *chk, GError **error)
{
	guint8 checksum = 0;
	g_autoptr(FuStructIlitekTddiProgramPage) st = fu_struct_ilitek_tddi_program_page_new();
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GBytes) blob_chk = fu_chunk_get_bytes(chk);

	/* unwritten flash is 0xFF, so padding with it leaves the rest of the page alone */
	blob = fu_bytes_pad(blob_chk, FU_STRUCT_ILITEK_TDDI_PROGRAM_PAGE_SIZE_DATA, 0xFF);
	fu_struct_ilitek_tddi_program_page_set_addr(st, fu_chunk_get_address(chk));
	if (!fu_struct_ilitek_tddi_program_page_set_data(st,
							 g_bytes_get_data(blob, NULL),
							 g_bytes_get_size(blob),
							 error))
		return FALSE;

	/* as the daemon: the sum stops one byte before the checksum, skipping the last data byte */
	for (guint i = 0; i < st->buf->len - 2; i++)
		checksum += st->buf->data[i];
	fu_struct_ilitek_tddi_program_page_set_checksum(st, (guint8)(0x100 - checksum));

	if (!fu_hidraw_device_set_feature(FU_HIDRAW_DEVICE(self),
					  st->buf->data,
					  st->buf->len,
					  FU_IOCTL_FLAG_RETRY,
					  error)) {
		g_prefix_error(error, "failed to write 0x%06x: ", (guint)fu_chunk_get_address(chk));
		return FALSE;
	}
	fu_device_sleep(FU_DEVICE(self), FU_ILITEK_TDDI_DEVICE_POLL_DELAY);
	return TRUE;
}

static gboolean
fu_ilitek_tddi_device_program(FuIlitekTddiDevice *self,
			      GPtrArray *imgs,
			      FuProgress *progress,
			      GError **error)
{
	g_autoptr(FuStructIlitekTddiProgramPrepare) st_prepare =
	    fu_struct_ilitek_tddi_program_prepare_new();

	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_set_steps(progress, imgs->len);

	/* 80 08 80 00: 8 KiB part size, sent once */
	if (!fu_ilitek_tddi_device_send_cmd(self,
					    st_prepare->buf->data,
					    st_prepare->buf->len,
					    0,
					    error))
		return FALSE;

	for (guint i = 0; i < imgs->len; i++) {
		FuFirmware *img = g_ptr_array_index(imgs, i);
		g_autoptr(FuChunkArray) chunks = NULL;
		g_autoptr(GBytes) blob = NULL;

		blob = fu_firmware_get_bytes(img, error);
		if (blob == NULL)
			return FALSE;
		chunks = fu_chunk_array_new_from_bytes(blob,
						       fu_firmware_get_addr(img),
						       FU_CHUNK_PAGESZ_NONE,
						       FU_STRUCT_ILITEK_TDDI_PROGRAM_PAGE_SIZE_DATA,
						       error);
		if (chunks == NULL)
			return FALSE;
		g_debug("writing %s: %u pages",
			fu_firmware_get_id(img),
			fu_chunk_array_length(chunks));
		for (guint j = 0; j < fu_chunk_array_length(chunks); j++) {
			g_autoptr(FuChunk) chk = fu_chunk_array_index(chunks, j, error);
			if (chk == NULL)
				return FALSE;
			if (!fu_ilitek_tddi_device_write_page(self, chk, error))
				return FALSE;
		}
		fu_progress_step_done(progress);
	}
	fu_device_sleep(FU_DEVICE(self), FU_ILITEK_TDDI_DEVICE_FLASH_DONE_DELAY);
	return TRUE;
}

static gboolean
fu_ilitek_tddi_device_hw_crc_wait_cb(FuDevice *device, gpointer user_data, GError **error)
{
	FuIlitekTddiDevice *self = FU_ILITEK_TDDI_DEVICE(device);
	guint32 status = 0;

	if (!fu_ilitek_tddi_device_ice_read(self, FU_ILITEK_TDDI_REG_CRC_STATUS, &status, 1, error))
		return FALSE;
	if ((status & FU_ILITEK_TDDI_DEVICE_CRC_STATUS_DONE) == 0) {
		g_set_error(error, FWUPD_ERROR, FWUPD_ERROR_BUSY, "crc busy: 0x%02x", status);
		return FALSE;
	}
	return TRUE;
}

/* let the IC compute the CRC of @size bytes of flash at @addr, using a dual read (3B) */
static gboolean
fu_ilitek_tddi_device_read_hw_crc(FuIlitekTddiDevice *self,
				  guint32 addr,
				  guint32 size,
				  guint32 *crc,
				  GError **error)
{
	g_autoptr(GError) error_wait = NULL;

	if (!fu_ilitek_tddi_device_flash_begin(self, FU_ILITEK_TDDI_SPI_CMD_FAST_READ_DUAL, error))
		return FALSE;
	if (!fu_ilitek_tddi_device_flash_write_addr(self, addr, error))
		return FALSE;
	if (!fu_ilitek_tddi_device_ice_write_u8(self, FU_ILITEK_TDDI_REG_FLASH_DUAL, 0x1, error))
		return FALSE;
	if (!fu_ilitek_tddi_device_ice_write_u8(self,
						FU_ILITEK_TDDI_REG_FLASH_TX,
						FU_ILITEK_TDDI_DEVICE_FLASH_DUMMY,
						error))
		return FALSE;
	if (!fu_ilitek_tddi_device_ice_write(self, FU_ILITEK_TDDI_REG_CRC_LEN, size, 3, error))
		return FALSE;
	if (!fu_ilitek_tddi_device_ice_write_u8(self,
						FU_ILITEK_TDDI_REG_CRC_STATUS,
						FU_ILITEK_TDDI_DEVICE_CRC_STATUS_DONE,
						error))
		return FALSE;
	if (!fu_ilitek_tddi_device_ice_write_u8(self, FU_ILITEK_TDDI_REG_CRC_ENABLE, 0x0, error))
		return FALSE;
	if (!fu_ilitek_tddi_device_ice_write_u8(self, FU_ILITEK_TDDI_REG_CRC_ENABLE, 0x1, error))
		return FALSE;
	if (!fu_ilitek_tddi_device_ice_write_u8(self,
						FU_ILITEK_TDDI_REG_FLASH_RX,
						FU_ILITEK_TDDI_DEVICE_FLASH_DUMMY,
						error))
		return FALSE;

	/* deselect the flash even if the CRC never finishes */
	if (!fu_device_retry_full(FU_DEVICE(self),
				  fu_ilitek_tddi_device_hw_crc_wait_cb,
				  FU_ILITEK_TDDI_DEVICE_CRC_RETRIES,
				  0,
				  NULL,
				  &error_wait))
		g_debug("CRC not finished: %s", error_wait->message);
	if (!fu_ilitek_tddi_device_flash_end(self, error))
		return FALSE;
	if (!fu_ilitek_tddi_device_ice_write_u8(self, FU_ILITEK_TDDI_REG_FLASH_DUAL, 0x0, error))
		return FALSE;
	if (error_wait != NULL) {
		g_propagate_prefixed_error(error,
					   g_steal_pointer(&error_wait),
					   "failed to compute CRC at 0x%06x: ",
					   addr);
		return FALSE;
	}
	return fu_ilitek_tddi_device_ice_read(self, FU_ILITEK_TDDI_REG_CRC_RESULT, crc, 4, error);
}

/* read the CRC stored in the last 4 bytes of a block, big endian */
static gboolean
fu_ilitek_tddi_device_read_flash_crc(FuIlitekTddiDevice *self,
				     guint32 addr,
				     guint32 *crc,
				     GError **error)
{
	guint8 buf[4] = {0};

	if (!fu_ilitek_tddi_device_flash_begin(self, FU_ILITEK_TDDI_SPI_CMD_READ_DATA, error))
		return FALSE;
	if (!fu_ilitek_tddi_device_flash_write_addr(self, addr, error))
		return FALSE;
	for (guint i = 0; i < sizeof(buf); i++) {
		if (!fu_ilitek_tddi_device_flash_read_byte(self, &buf[i], error))
			return FALSE;
	}
	if (!fu_ilitek_tddi_device_flash_end(self, error))
		return FALSE;
	*crc = fu_memread_uint32(buf, G_BIG_ENDIAN);
	return TRUE;
}

/* the CRC the IC computes must match both the CRC in flash and the one in the file */
static gboolean
fu_ilitek_tddi_device_verify(FuIlitekTddiDevice *self,
			     GPtrArray *imgs,
			     FuProgress *progress,
			     GError **error)
{
	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_set_steps(progress, imgs->len);
	for (guint i = 0; i < imgs->len; i++) {
		FuFirmware *img = g_ptr_array_index(imgs, i);
		guint32 start = fu_firmware_get_addr(img);
		guint32 size = fu_firmware_get_size(img) - FU_ILITEK_TDDI_DEVICE_CRC_SIZE;
		guint32 crc_file = 0;
		guint32 crc_flash = 0;
		guint32 crc_hw = 0;
		g_autoptr(GBytes) blob = NULL;

		blob = fu_firmware_get_bytes(img, error);
		if (blob == NULL)
			return FALSE;
		if (!fu_memread_uint32_safe(g_bytes_get_data(blob, NULL),
					    g_bytes_get_size(blob),
					    size,
					    &crc_file,
					    G_BIG_ENDIAN,
					    error))
			return FALSE;
		if (!fu_ilitek_tddi_device_read_hw_crc(self, start, size, &crc_hw, error))
			return FALSE;
		if (!fu_ilitek_tddi_device_read_flash_crc(self, start + size, &crc_flash, error))
			return FALSE;
		g_debug("%s: hw crc 0x%08x, flash crc 0x%08x, file crc 0x%08x",
			fu_firmware_get_id(img),
			crc_hw,
			crc_flash,
			crc_file);
		if (crc_hw != crc_file || crc_flash != crc_file) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_WRITE,
				    "%s crc mismatch: hw 0x%08x, flash 0x%08x, file 0x%08x",
				    fu_firmware_get_id(img),
				    crc_hw,
				    crc_flash,
				    crc_file);
			return FALSE;
		}
		fu_progress_step_done(progress);
	}
	return TRUE;
}

static gboolean
fu_ilitek_tddi_device_write_firmware(FuDevice *device,
				     FuFirmware *firmware,
				     FuProgress *progress,
				     FwupdInstallFlags flags,
				     GError **error)
{
	FuIlitekTddiDevice *self = FU_ILITEK_TDDI_DEVICE(device);
	g_autoptr(GPtrArray) imgs = fu_firmware_get_images(firmware);

	/* progress */
	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_ERASE, 16, NULL);
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 75, NULL);
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_VERIFY, 9, NULL);

	if (!fu_ilitek_tddi_device_erase(self, imgs, fu_progress_get_child(progress), error))
		return FALSE;
	fu_progress_step_done(progress);
	if (!fu_ilitek_tddi_device_program(self, imgs, fu_progress_get_child(progress), error))
		return FALSE;
	fu_progress_step_done(progress);
	if (!fu_ilitek_tddi_device_verify(self, imgs, fu_progress_get_child(progress), error))
		return FALSE;
	fu_progress_step_done(progress);

	/* success */
	return TRUE;
}

static void
fu_ilitek_tddi_device_set_progress(FuDevice *device, FuProgress *progress)
{
	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_add_step(progress, FWUPD_STATUS_DECOMPRESSING, 14, "prepare-fw");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 4, "detach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 77, "write");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 5, "attach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_BUSY, 0, "reload");
}

static void
fu_ilitek_tddi_device_init(FuIlitekTddiDevice *self)
{
	fu_device_set_version_format(FU_DEVICE(self), FWUPD_VERSION_FORMAT_QUAD);
	fu_device_set_remove_delay(FU_DEVICE(self), FU_DEVICE_REMOVE_DELAY_RE_ENUMERATE);
	fu_device_add_protocol(FU_DEVICE(self), "tw.com.ilitek.tddi");
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_UPDATABLE);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_UNSIGNED_PAYLOAD);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_INTERNAL);
	fu_device_add_icon(FU_DEVICE(self), FU_DEVICE_ICON_VIDEO_DISPLAY);
	fu_device_set_summary(FU_DEVICE(self), "Touch controller");
	fu_device_set_firmware_gtype(FU_DEVICE(self), FU_TYPE_ILITEK_TDDI_FIRMWARE);
	fu_udev_device_add_open_flag(FU_UDEV_DEVICE(self), FU_IO_CHANNEL_OPEN_FLAG_READ);
	fu_udev_device_add_open_flag(FU_UDEV_DEVICE(self), FU_IO_CHANNEL_OPEN_FLAG_WRITE);
	fu_udev_device_add_open_flag(FU_UDEV_DEVICE(self), FU_IO_CHANNEL_OPEN_FLAG_NONBLOCK);
}

static void
fu_ilitek_tddi_device_class_init(FuIlitekTddiDeviceClass *klass)
{
	FuDeviceClass *device_class = FU_DEVICE_CLASS(klass);
	device_class->to_string = fu_ilitek_tddi_device_to_string;
	device_class->setup = fu_ilitek_tddi_device_setup;
	device_class->reload = fu_ilitek_tddi_device_reload;
	device_class->attach = fu_ilitek_tddi_device_attach;
	device_class->detach = fu_ilitek_tddi_device_detach;
	device_class->write_firmware = fu_ilitek_tddi_device_write_firmware;
	device_class->set_quirk_kv = fu_ilitek_tddi_device_set_quirk_kv;
	device_class->set_progress = fu_ilitek_tddi_device_set_progress;
	device_class->convert_version = fu_ilitek_tddi_device_convert_version;
}
