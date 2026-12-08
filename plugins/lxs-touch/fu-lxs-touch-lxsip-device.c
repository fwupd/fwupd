/*
 * Copyright 2026 JS Park <mameforever2@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-lxs-touch-lxsip-device.h"
#include "fu-lxs-touch-lxsip-firmware.h"
#include "fu-lxs-touch-struct.h"

struct _FuLxsTouchLxsipDevice {
	FuLxsTouchHidDevice parent_instance;
};

G_DEFINE_TYPE(FuLxsTouchLxsipDevice, fu_lxs_touch_lxsip_device, FU_TYPE_LXS_TOUCH_HID_DEVICE)

#define FU_LXS_TOUCH_LXSIP_PROTOCOL_NAME_LXSIP "LXSIP"
#define FU_LXS_TOUCH_LXSIP_PROTOCOL_NAME_DFUP  "DFUP"

/* the bootloader needs some time after the switch, then the name is polled until it shows up */
#define FU_LXS_TOUCH_LXSIP_DFUP_WAIT_MS	      500
#define FU_LXS_TOUCH_LXSIP_DFUP_POLL_COUNT    10
#define FU_LXS_TOUCH_LXSIP_DFUP_POLL_DELAY_MS 100

/* the device does not answer for a while after the reset */
#define FU_LXS_TOUCH_LXSIP_RESET_WAIT_MS 3000

#define FU_LXS_TOUCH_LXSIP_READY_POLL_COUNT    1000
#define FU_LXS_TOUCH_LXSIP_READY_POLL_DELAY_MS 1

/* the firmware is written in blocks of 4KB, staged in the SRAM buffer 48 bytes at a time */
#define FU_LXS_TOUCH_LXSIP_WRITE_BLOCK_SIZE    4096
#define FU_LXS_TOUCH_LXSIP_WRITE_BLOCK_RETRIES 3
#define FU_LXS_TOUCH_LXSIP_TRANSMIT_UNIT       48
#define FU_LXS_TOUCH_LXSIP_TRANSMIT_DELAY_MS   1

static const gchar *
fu_lxs_touch_lxsip_device_status_to_string(guint8 status)
{
	const gchar *tmp = fu_lxs_touch_lxsip_status_to_string(status);
	return tmp != NULL ? tmp : "unknown";
}

static gchar *
fu_lxs_touch_lxsip_device_get_protocol_name(FuLxsTouchLxsipDevice *self, GError **error)
{
	guint8 buf[FU_STRUCT_LXS_TOUCH_LXSIP_INTERFACE_SIZE] = {0};
	g_autofree gchar *protocol_name = NULL;
	g_autoptr(FuStructLxsTouchLxsipInterface) st = NULL;

	if (!fu_lxs_touch_hid_device_read_data(FU_LXS_TOUCH_HID_DEVICE(self),
					       FU_LXS_TOUCH_LXSIP_REG_INFO_INTERFACE,
					       buf,
					       sizeof(buf),
					       error))
		return NULL;
	st = fu_struct_lxs_touch_lxsip_interface_parse(buf, sizeof(buf), 0x0, error);
	if (st == NULL)
		return NULL;

	/* a device that speaks another protocol has no name here */
	protocol_name = fu_struct_lxs_touch_lxsip_interface_get_protocol_name(st);
	if (protocol_name == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "no protocol name");
		return NULL;
	}
	return g_steal_pointer(&protocol_name);
}

static gboolean
fu_lxs_touch_lxsip_device_ensure_mode(FuLxsTouchLxsipDevice *self, GError **error)
{
	g_autofree gchar *protocol_name = NULL;

	protocol_name = fu_lxs_touch_lxsip_device_get_protocol_name(self, error);
	if (protocol_name == NULL)
		return FALSE;
	if (g_str_has_prefix(protocol_name, FU_LXS_TOUCH_LXSIP_PROTOCOL_NAME_DFUP)) {
		fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_IS_BOOTLOADER);
	} else if (g_strcmp0(protocol_name, FU_LXS_TOUCH_LXSIP_PROTOCOL_NAME_LXSIP) == 0) {
		fu_device_remove_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_IS_BOOTLOADER);
	} else {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "unknown protocol name %s",
			    protocol_name);
		return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_lxs_touch_lxsip_device_ensure_version(FuLxsTouchLxsipDevice *self, GError **error)
{
	guint8 buf[FU_STRUCT_LXS_TOUCH_LXSIP_VERSION_SIZE] = {0};
	g_autofree gchar *version = NULL;
	g_autofree gchar *version_bootloader = NULL;
	g_autoptr(FuStructLxsTouchLxsipVersion) st = NULL;

	if (!fu_lxs_touch_hid_device_read_data(FU_LXS_TOUCH_HID_DEVICE(self),
					       FU_LXS_TOUCH_LXSIP_REG_INFO_VERSION,
					       buf,
					       sizeof(buf),
					       error))
		return FALSE;
	st = fu_struct_lxs_touch_lxsip_version_parse(buf, sizeof(buf), 0x0, error);
	if (st == NULL)
		return FALSE;

	/* application version only, the config is part of the application image. A bootloader
	 * without an application reads the registers as 0xFF, which would be newer than every
	 * release and so the update would be refused as a downgrade: use the lowest version */
	if (fu_device_has_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_IS_BOOTLOADER) &&
	    fu_struct_lxs_touch_lxsip_version_get_app_major(st) == G_MAXUINT8 &&
	    fu_struct_lxs_touch_lxsip_version_get_app_minor(st) == G_MAXUINT8) {
		version = g_strdup("00.00");
	} else {
		version = g_strdup_printf("%02X.%02X",
					  fu_struct_lxs_touch_lxsip_version_get_app_major(st),
					  fu_struct_lxs_touch_lxsip_version_get_app_minor(st));
	}
	fu_device_set_version(FU_DEVICE(self), version);

	/* bootloader version: informational only, not used for comparison, and not known when the
	 * registers are 0xFF */
	if (fu_struct_lxs_touch_lxsip_version_get_boot_major(st) != G_MAXUINT8 ||
	    fu_struct_lxs_touch_lxsip_version_get_boot_minor(st) != G_MAXUINT8) {
		version_bootloader =
		    g_strdup_printf("%02X.%02X",
				    fu_struct_lxs_touch_lxsip_version_get_boot_major(st),
				    fu_struct_lxs_touch_lxsip_version_get_boot_minor(st));
		fu_device_set_version_bootloader(FU_DEVICE(self), version_bootloader);
	}

	/* success */
	return TRUE;
}

static gboolean
fu_lxs_touch_lxsip_device_setup(FuDevice *device, GError **error)
{
	FuLxsTouchLxsipDevice *self = FU_LXS_TOUCH_LXSIP_DEVICE(device);

	if (!fu_lxs_touch_lxsip_device_ensure_mode(self, error))
		return FALSE;
	if (!fu_lxs_touch_lxsip_device_ensure_version(self, error))
		return FALSE;

	/* success */
	return TRUE;
}

static gboolean
fu_lxs_touch_lxsip_device_wait_ready_cb(FuDevice *device, gpointer user_data, GError **error)
{
	FuLxsTouchLxsipDevice *self = FU_LXS_TOUCH_LXSIP_DEVICE(device);
	guint8 buf[FU_STRUCT_LXS_TOUCH_LXSIP_GETTER_SIZE] = {0};
	g_autoptr(FuStructLxsTouchLxsipGetter) st = NULL;

	if (!fu_lxs_touch_hid_device_read_data(FU_LXS_TOUCH_HID_DEVICE(self),
					       FU_LXS_TOUCH_LXSIP_REG_CTRL_GETTER,
					       buf,
					       sizeof(buf),
					       error))
		return FALSE;
	st = fu_struct_lxs_touch_lxsip_getter_parse(buf, sizeof(buf), 0x0, error);
	if (st == NULL)
		return FALSE;
	if (fu_struct_lxs_touch_lxsip_getter_get_ready_status(st) !=
	    FU_LXS_TOUCH_READY_STATUS_READY) {
		g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_INTERNAL, "device not ready");
		return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_lxs_touch_lxsip_device_wait_ready(FuLxsTouchLxsipDevice *self, GError **error)
{
	return fu_lxs_touch_hid_device_poll(FU_LXS_TOUCH_HID_DEVICE(self),
					    fu_lxs_touch_lxsip_device_wait_ready_cb,
					    NULL,
					    FU_LXS_TOUCH_LXSIP_READY_POLL_COUNT,
					    FU_LXS_TOUCH_LXSIP_READY_POLL_DELAY_MS,
					    error);
}

static gboolean
fu_lxs_touch_lxsip_device_set_mode(FuLxsTouchLxsipDevice *self,
				   FuLxsTouchLxsipMode mode,
				   GError **error)
{
	guint8 buf[1] = {mode};

	return fu_lxs_touch_hid_device_write(FU_LXS_TOUCH_HID_DEVICE(self),
					     FU_LXS_TOUCH_LXSIP_REG_CTRL_SETTER,
					     buf,
					     sizeof(buf),
					     error);
}

/* writes a command to the flash IAP control register and returns the status of the device */
static gboolean
fu_lxs_touch_lxsip_device_iap_cmd(FuLxsTouchLxsipDevice *self,
				  FuLxsTouchLxsipCmd cmd,
				  guint32 addr,
				  guint16 size,
				  guint8 *status,
				  GError **error)
{
	guint8 buf[FU_STRUCT_LXS_TOUCH_LXSIP_IAP_CMD_SIZE] = {0};
	g_autoptr(FuStructLxsTouchLxsipIapCmd) st_req = fu_struct_lxs_touch_lxsip_iap_cmd_new();
	g_autoptr(FuStructLxsTouchLxsipIapCmd) st_res = NULL;

	fu_struct_lxs_touch_lxsip_iap_cmd_set_addr(st_req, addr);
	fu_struct_lxs_touch_lxsip_iap_cmd_set_size(st_req, size);
	fu_struct_lxs_touch_lxsip_iap_cmd_set_cmd(st_req, cmd);
	if (!fu_lxs_touch_hid_device_write(FU_LXS_TOUCH_HID_DEVICE(self),
					   FU_LXS_TOUCH_LXSIP_REG_FLASH_IAP_CTRL,
					   st_req->buf->data,
					   st_req->buf->len,
					   error))
		return FALSE;
	if (!fu_lxs_touch_lxsip_device_wait_ready(self, error))
		return FALSE;
	if (!fu_lxs_touch_hid_device_read_data(FU_LXS_TOUCH_HID_DEVICE(self),
					       FU_LXS_TOUCH_LXSIP_REG_FLASH_IAP_CTRL,
					       buf,
					       sizeof(buf),
					       error))
		return FALSE;
	st_res = fu_struct_lxs_touch_lxsip_iap_cmd_parse(buf, sizeof(buf), 0x0, error);
	if (st_res == NULL)
		return FALSE;
	*status = fu_struct_lxs_touch_lxsip_iap_cmd_get_status(st_res);

	/* success */
	return TRUE;
}

static gboolean
fu_lxs_touch_lxsip_device_wait_dfup_cb(FuDevice *device, gpointer user_data, GError **error)
{
	FuLxsTouchLxsipDevice *self = FU_LXS_TOUCH_LXSIP_DEVICE(device);
	g_autofree gchar *protocol_name = NULL;

	protocol_name = fu_lxs_touch_lxsip_device_get_protocol_name(self, error);
	if (protocol_name == NULL)
		return FALSE;
	if (!g_str_has_prefix(protocol_name, FU_LXS_TOUCH_LXSIP_PROTOCOL_NAME_DFUP)) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "device not in DFUP mode, protocol name is %s",
			    protocol_name);
		return FALSE;
	}

	/* success */
	return TRUE;
}

/* the engine does not attach a device when it could not be detached, so a device that was
 * switched to the bootloader would stay there without a touch screen: it is reset, which can
 * fail too, as the device may not answer. The error of the detach is what is reported */
static void
fu_lxs_touch_lxsip_device_detach_recover(FuLxsTouchLxsipDevice *self)
{
	g_autoptr(GError) error_local = NULL;

	if (!fu_lxs_touch_lxsip_device_set_mode(self,
						FU_LXS_TOUCH_LXSIP_MODE_WATCHDOG_RESET,
						&error_local)) {
		g_debug("cannot reset the device: %s", error_local->message);
		return;
	}
	fu_device_sleep(FU_DEVICE(self), FU_LXS_TOUCH_LXSIP_RESET_WAIT_MS);
}

static gboolean
fu_lxs_touch_lxsip_device_detach(FuDevice *device, FuProgress *progress, GError **error)
{
	FuLxsTouchLxsipDevice *self = FU_LXS_TOUCH_LXSIP_DEVICE(device);

	if (fu_device_has_flag(device, FWUPD_DEVICE_FLAG_IS_BOOTLOADER))
		return TRUE;
	if (!fu_lxs_touch_lxsip_device_set_mode(self, FU_LXS_TOUCH_LXSIP_MODE_DFUP, error)) {
		g_prefix_error_literal(error, "failed to enter DFUP mode: ");
		return FALSE;
	}
	if (!fu_lxs_touch_lxsip_device_wait_ready(self, error)) {
		g_prefix_error_literal(error, "failed to enter DFUP mode: ");
		fu_lxs_touch_lxsip_device_detach_recover(self);
		return FALSE;
	}
	fu_device_sleep(device, FU_LXS_TOUCH_LXSIP_DFUP_WAIT_MS);
	if (!fu_device_retry_full(device,
				  fu_lxs_touch_lxsip_device_wait_dfup_cb,
				  FU_LXS_TOUCH_LXSIP_DFUP_POLL_COUNT,
				  FU_LXS_TOUCH_LXSIP_DFUP_POLL_DELAY_MS,
				  NULL,
				  error)) {
		g_prefix_error_literal(error, "failed to enter DFUP mode: ");
		fu_lxs_touch_lxsip_device_detach_recover(self);
		return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_lxs_touch_lxsip_device_attach(FuDevice *device, FuProgress *progress, GError **error)
{
	FuLxsTouchLxsipDevice *self = FU_LXS_TOUCH_LXSIP_DEVICE(device);
	g_autofree gchar *protocol_name = NULL;
	g_autoptr(GError) error_local = NULL;

	/* there is nothing to leave when the application is running, a device that cannot be
	 * read is reset too, as this is also called to recover from a failed update */
	protocol_name = fu_lxs_touch_lxsip_device_get_protocol_name(self, &error_local);
	if (protocol_name != NULL &&
	    !g_str_has_prefix(protocol_name, FU_LXS_TOUCH_LXSIP_PROTOCOL_NAME_DFUP)) {
		g_debug("already in application mode");
		return TRUE;
	}
	if (error_local != NULL)
		g_debug("cannot read the protocol name: %s", error_local->message);
	g_clear_error(&error_local);

	/* I2C HID devices do not disconnect/reconnect after the reset, the same /dev/hidrawN node
	 * remains. Wait for the device to settle. */
	if (!fu_lxs_touch_lxsip_device_set_mode(self,
						FU_LXS_TOUCH_LXSIP_MODE_WATCHDOG_RESET,
						&error_local)) {
		if (!g_error_matches(error_local, FWUPD_ERROR, FWUPD_ERROR_BUSY)) {
			g_propagate_prefixed_error(error,
						   g_steal_pointer(&error_local),
						   "failed to reset the device: ");
			return FALSE;
		}
		g_debug("ignoring watchdog reset failure: %s", error_local->message);
	}
	fu_device_sleep(device, FU_LXS_TOUCH_LXSIP_RESET_WAIT_MS);

	/* success */
	return TRUE;
}

static gboolean
fu_lxs_touch_lxsip_device_write_block(FuLxsTouchLxsipDevice *self, FuChunk *chk, GError **error)
{
	g_autoptr(GPtrArray) blocks = NULL;
	guint8 status = 0;

	/* stage the block in the SRAM buffer */
	blocks = fu_chunk_array_new(fu_chunk_get_data(chk),
				    fu_chunk_get_data_sz(chk),
				    FU_LXS_TOUCH_LXSIP_REG_PARAMETER_BUFFER,
				    FU_CHUNK_PAGESZ_NONE,
				    FU_LXS_TOUCH_LXSIP_TRANSMIT_UNIT,
				    error);
	if (blocks == NULL)
		return FALSE;
	for (guint i = 0; i < blocks->len; i++) {
		FuChunk *blk = g_ptr_array_index(blocks, i);
		if (!fu_lxs_touch_hid_device_write(FU_LXS_TOUCH_HID_DEVICE(self),
						   fu_chunk_get_address(blk),
						   fu_chunk_get_data(blk),
						   fu_chunk_get_data_sz(blk),
						   error))
			return FALSE;
		fu_device_sleep(FU_DEVICE(self), FU_LXS_TOUCH_LXSIP_TRANSMIT_DELAY_MS);
	}

	/* write the block to flash */
	if (!fu_lxs_touch_lxsip_device_iap_cmd(self,
					       FU_LXS_TOUCH_LXSIP_CMD_FLASH_4KB_UPDATE,
					       fu_chunk_get_address(chk),
					       fu_chunk_get_data_sz(chk),
					       &status,
					       error)) {
		g_prefix_error(error,
			       "flash write at 0x%x failed: ",
			       (guint)fu_chunk_get_address(chk));
		return FALSE;
	}
	if (status != FU_LXS_TOUCH_LXSIP_STATUS_IAP_4K_WRITE_SUCCESS) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_WRITE,
			    "flash write at 0x%x failed: %s (0x%02x)",
			    (guint)fu_chunk_get_address(chk),
			    fu_lxs_touch_lxsip_device_status_to_string(status),
			    status);
		return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_lxs_touch_lxsip_device_write_block_cb(FuDevice *device, gpointer user_data, GError **error)
{
	FuLxsTouchLxsipDevice *self = FU_LXS_TOUCH_LXSIP_DEVICE(device);
	FuChunk *chk = (FuChunk *)user_data;
	return fu_lxs_touch_lxsip_device_write_block(self, chk, error);
}

static gboolean
fu_lxs_touch_lxsip_device_write_blocks(FuLxsTouchLxsipDevice *self,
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
		if (!fu_device_retry(FU_DEVICE(self),
				     fu_lxs_touch_lxsip_device_write_block_cb,
				     FU_LXS_TOUCH_LXSIP_WRITE_BLOCK_RETRIES,
				     chk,
				     error))
			return FALSE;
		fu_progress_step_done(progress);
	}

	/* success */
	return TRUE;
}

static gboolean
fu_lxs_touch_lxsip_device_check_result(guint8 status, GError **error)
{
	switch (status) {
	case FU_LXS_TOUCH_LXSIP_STATUS_IAP_TOTAL_CODE_SUCCESS:
	case FU_LXS_TOUCH_LXSIP_STATUS_IAP_1ST_APP_CONFIG_SUCCESS:
	case FU_LXS_TOUCH_LXSIP_STATUS_IAP_1ST_CONFIG_ONLY_SUCCESS:
	case FU_LXS_TOUCH_LXSIP_STATUS_IAP_2ND_APP_CONFIG_SUCCESS:
	case FU_LXS_TOUCH_LXSIP_STATUS_IAP_2ND_CONFIG_ONLY_SUCCESS:
		return TRUE;
	default:
		break;
	}
	g_set_error(error,
		    FWUPD_ERROR,
		    FWUPD_ERROR_WRITE,
		    "firmware update failed: %s (0x%02x)",
		    fu_lxs_touch_lxsip_device_status_to_string(status),
		    status);
	return FALSE;
}

static gboolean
fu_lxs_touch_lxsip_device_write_firmware(FuDevice *device,
					 FuFirmware *firmware,
					 FuProgress *progress,
					 FwupdInstallFlags flags,
					 GError **error)
{
	FuLxsTouchLxsipDevice *self = FU_LXS_TOUCH_LXSIP_DEVICE(device);
	guint32 fw_offset = fu_lxs_touch_firmware_get_offset(FU_LXS_TOUCH_FIRMWARE(firmware));
	g_autofree gchar *protocol_name = NULL;
	g_autoptr(FuChunk) chk_last = NULL;
	g_autoptr(FuChunkArray) chunks = NULL;
	g_autoptr(FuInputStream) stream = NULL;
	guint8 status = 0;

	/* verify in DFUP mode */
	protocol_name = fu_lxs_touch_lxsip_device_get_protocol_name(self, error);
	if (protocol_name == NULL)
		return FALSE;
	if (!g_str_has_prefix(protocol_name, FU_LXS_TOUCH_LXSIP_PROTOCOL_NAME_DFUP)) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INTERNAL,
				    "device not in DFUP mode");
		return FALSE;
	}

	/* enter IAP mode */
	if (!fu_lxs_touch_lxsip_device_iap_cmd(self,
					       FU_LXS_TOUCH_LXSIP_CMD_ENTER_IAP,
					       0x0,
					       0x0,
					       &status,
					       error)) {
		g_prefix_error_literal(error, "failed to enter IAP mode: ");
		return FALSE;
	}
	if (status != FU_LXS_TOUCH_LXSIP_STATUS_IAP_ENTER_SUCCESS) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_WRITE,
			    "failed to enter IAP mode: %s (0x%02x)",
			    fu_lxs_touch_lxsip_device_status_to_string(status),
			    status);
		return FALSE;
	}

	/* send chunks */
	stream = fu_firmware_get_stream(firmware, error);
	if (stream == NULL)
		return FALSE;
	chunks = fu_chunk_array_new_from_stream(stream,
						fw_offset,
						0x0,
						FU_LXS_TOUCH_LXSIP_WRITE_BLOCK_SIZE,
						error);
	if (chunks == NULL)
		return FALSE;
	if (fu_chunk_array_length(chunks) == 0) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_FILE,
				    "no firmware data");
		return FALSE;
	}
	if (!fu_lxs_touch_lxsip_device_write_blocks(self, chunks, progress, error))
		return FALSE;

	/* exit IAP mode, which verifies the image and reports the result. The address and size
	 * of the last block are sent again, like the vendor's tool does */
	chk_last = fu_chunk_array_index(chunks, fu_chunk_array_length(chunks) - 1, error);
	if (chk_last == NULL)
		return FALSE;
	if (!fu_lxs_touch_lxsip_device_iap_cmd(self,
					       FU_LXS_TOUCH_LXSIP_CMD_EXIT_IAP,
					       fu_chunk_get_address(chk_last),
					       fu_chunk_get_data_sz(chk_last),
					       &status,
					       error)) {
		g_prefix_error_literal(error, "failed to exit IAP mode: ");
		return FALSE;
	}
	return fu_lxs_touch_lxsip_device_check_result(status, error);
}

static void
fu_lxs_touch_lxsip_device_set_progress(FuDevice *device, FuProgress *progress)
{
	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_add_step(progress, FWUPD_STATUS_DECOMPRESSING, 0, "prepare-firmware");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 5, "detach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 75, "write");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 18, "attach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_BUSY, 2, "reload");
}

static void
fu_lxs_touch_lxsip_device_init(FuLxsTouchLxsipDevice *self)
{
	fu_device_set_remove_delay(FU_DEVICE(self), FU_DEVICE_REMOVE_DELAY_RE_ENUMERATE);
	fu_device_add_protocol(FU_DEVICE(self), "com.lxsemicon.touch");
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_UPDATABLE);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_UNSIGNED_PAYLOAD);
	fu_device_add_icon(FU_DEVICE(self), FU_DEVICE_ICON_INPUT_TOUCHPAD);
	fu_device_set_version_format(FU_DEVICE(self), FWUPD_VERSION_FORMAT_PLAIN);
	fu_device_set_install_duration(FU_DEVICE(self), 30);
	fu_device_set_firmware_gtype(FU_DEVICE(self), FU_TYPE_LXS_TOUCH_LXSIP_FIRMWARE);
}

static void
fu_lxs_touch_lxsip_device_class_init(FuLxsTouchLxsipDeviceClass *klass)
{
	FuDeviceClass *device_class = FU_DEVICE_CLASS(klass);
	device_class->setup = fu_lxs_touch_lxsip_device_setup;
	device_class->reload = fu_lxs_touch_lxsip_device_setup;
	device_class->detach = fu_lxs_touch_lxsip_device_detach;
	device_class->attach = fu_lxs_touch_lxsip_device_attach;
	device_class->write_firmware = fu_lxs_touch_lxsip_device_write_firmware;
	device_class->set_progress = fu_lxs_touch_lxsip_device_set_progress;
}
