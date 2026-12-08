/*
 * Copyright 2026 JS Park <mameforever2@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-lxs-touch-device.h"
#include "fu-lxs-touch-firmware.h"
#include "fu-lxs-touch-struct.h"

typedef struct {
	guint8 x_size;
	guint8 y_size;
} FuLxsTouchDevicePrivate;

G_DEFINE_TYPE_WITH_PRIVATE(FuLxsTouchDevice, fu_lxs_touch_device, FU_TYPE_LXS_TOUCH_HID_DEVICE)
#define GET_PRIVATE(o) ((FuLxsTouchDevicePrivate *)fu_lxs_touch_device_get_instance_private(o))

#define FU_LXS_TOUCH_RESET_WAIT_MS	  3000
#define FU_LXS_TOUCH_DFUP_WAIT_MS	  500
#define FU_LXS_TOUCH_READY_POLL_COUNT	  5000
#define FU_LXS_TOUCH_READY_POLL_DELAY_MS  1
#define FU_LXS_TOUCH_RESULT_POLL_COUNT	  1000
#define FU_LXS_TOUCH_RESULT_POLL_DELAY_MS 10
#define FU_LXS_TOUCH_DFUP_POLL_COUNT	  20
#define FU_LXS_TOUCH_DFUP_POLL_DELAY_MS	  250

/* the application jumps to the bootloader, which is not there for 3 to 5 seconds: it is given this
 * long before the protocol name is polled to see that it is */
#define FU_LXS_TOUCH_DFUP_JUMP_WAIT_MS 3000

/* the setter, which ends with the DFUP flag */
#define FU_LXS_TOUCH_SETTER_SIZE                                                                   \
	(FU_LXS_TOUCH_REG_CTRL_DFUP_FLAG - FU_LXS_TOUCH_REG_CTRL_SETTER + 1)

#define FU_LXS_TOUCH_PROTOCOL_NAME_SWIP "SWIP"
#define FU_LXS_TOUCH_PROTOCOL_NAME_DFUP "DFUP"

#define FU_LXS_TOUCH_DOWNLOAD_CHUNK_SIZE_NORMAL 128
#define FU_LXS_TOUCH_DOWNLOAD_CHUNK_SIZE_4K	4096
#define FU_LXS_TOUCH_TRANSMIT_UNIT_NORMAL	16
#define FU_LXS_TOUCH_TRANSMIT_UNIT_4K		48

static void
fu_lxs_touch_device_to_string(FuDevice *device, guint idt, GString *str)
{
	FuLxsTouchDevice *self = FU_LXS_TOUCH_DEVICE(device);
	FuLxsTouchDevicePrivate *priv = GET_PRIVATE(self);
	fwupd_codec_string_append_int(str, idt, "XSize", priv->x_size);
	fwupd_codec_string_append_int(str, idt, "YSize", priv->y_size);
}

static gboolean
fu_lxs_touch_device_wait_ready_cb(FuDevice *device, gpointer user_data, GError **error)
{
	FuLxsTouchDevice *self = FU_LXS_TOUCH_DEVICE(device);
	guint8 buf[8] = {0};
	g_autoptr(FuStructLxsTouchGetter) st = NULL;

	if (!fu_lxs_touch_hid_device_read_data(FU_LXS_TOUCH_HID_DEVICE(self),
					       FU_LXS_TOUCH_REG_CTRL_GETTER,
					       buf,
					       sizeof(buf),
					       error))
		return FALSE;
	st = fu_struct_lxs_touch_getter_parse(buf, sizeof(buf), 0x0, error);
	if (st == NULL)
		return FALSE;
	if (fu_struct_lxs_touch_getter_get_ready_status(st) != FU_LXS_TOUCH_READY_STATUS_READY) {
		g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_INTERNAL, "device not ready");
		return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_lxs_touch_device_wait_ready(FuLxsTouchDevice *self, GError **error)
{
	return fu_lxs_touch_hid_device_poll(FU_LXS_TOUCH_HID_DEVICE(self),
					    fu_lxs_touch_device_wait_ready_cb,
					    NULL,
					    FU_LXS_TOUCH_READY_POLL_COUNT,
					    FU_LXS_TOUCH_READY_POLL_DELAY_MS,
					    error);
}

static void
fu_lxs_touch_device_set_version_core_ver(FuLxsTouchDevice *self, FuStructLxsTouchVersion *st_ver)
{
	guint16 core_ver = fu_struct_lxs_touch_version_get_core_ver(st_ver);
	guint16 boot_ver = fu_struct_lxs_touch_version_get_boot_ver(st_ver);
	g_autofree gchar *version = NULL;
	g_autofree gchar *version_bootloader = NULL;

	/* the application is the core version, as MSB.LSB with two digits each, so that the plain
	 * comparison of the strings is the numeric one. A bootloader reports it as 0xFFFF, which
	 * would be newer than every release and so the update would be refused as a downgrade: use
	 * the lowest version. The words after it are not looked at, the bootloader only has the
	 * boot, application and parameter ones */
	if (fu_device_has_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_IS_BOOTLOADER) &&
	    core_ver == G_MAXUINT16)
		version = g_strdup("00.00");
	else
		version =
		    g_strdup_printf("%02X.%02X", (guint)(core_ver >> 8), (guint)(core_ver & 0xFF));
	fu_device_set_version(FU_DEVICE(self), version);

	/* bootloader version: informational only, not used for comparison, and not known when the
	 * register is 0xFF */
	if (boot_ver != G_MAXUINT16)
		version_bootloader =
		    g_strdup_printf("%02X.%02X", (guint)(boot_ver >> 8), (guint)(boot_ver & 0xFF));
	fu_device_set_version_bootloader(FU_DEVICE(self), version_bootloader);
}

static gboolean
fu_lxs_touch_device_ensure_version(FuLxsTouchDevice *self, GError **error)
{
	guint8 buf[8] = {0};
	g_autofree gchar *version = NULL;
	g_autofree gchar *version_bootloader = NULL;
	g_autoptr(FuStructLxsTouchVersion) st_ver = NULL;

	if (!fu_lxs_touch_hid_device_read_data(FU_LXS_TOUCH_HID_DEVICE(self),
					       FU_LXS_TOUCH_REG_INFO_VERSION,
					       buf,
					       sizeof(buf),
					       error))
		return FALSE;
	st_ver = fu_struct_lxs_touch_version_parse(buf, sizeof(buf), 0x0, error);
	if (st_ver == NULL)
		return FALSE;
	if (fu_device_has_private_flag(FU_DEVICE(self),
				       FU_LXS_TOUCH_DEVICE_FLAG_CORE_VERSION_ONLY)) {
		fu_lxs_touch_device_set_version_core_ver(self, st_ver);
		return TRUE;
	}
	/* application version only: core.app.param (excludes boot from comparison). A bootloader
	 * without an application reads the registers as 0xFF, which would be newer than every
	 * release and so the update would be refused as a downgrade: use the lowest version */
	if (fu_device_has_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_IS_BOOTLOADER) &&
	    fu_struct_lxs_touch_version_get_core_ver(st_ver) == G_MAXUINT16 &&
	    fu_struct_lxs_touch_version_get_app_ver(st_ver) == G_MAXUINT16 &&
	    fu_struct_lxs_touch_version_get_param_ver(st_ver) == G_MAXUINT16) {
		version = g_strdup("0000.0000.0000");
	} else {
		version = g_strdup_printf("%04X.%04X.%04X",
					  fu_struct_lxs_touch_version_get_core_ver(st_ver),
					  fu_struct_lxs_touch_version_get_app_ver(st_ver),
					  fu_struct_lxs_touch_version_get_param_ver(st_ver));
	}
	fu_device_set_version(FU_DEVICE(self), version);

	/* bootloader version: informational only, not used for comparison, and not known when the
	 * register is 0xFF */
	if (fu_struct_lxs_touch_version_get_boot_ver(st_ver) != G_MAXUINT16) {
		version_bootloader =
		    g_strdup_printf("%04X", fu_struct_lxs_touch_version_get_boot_ver(st_ver));
	}
	fu_device_set_version_bootloader(FU_DEVICE(self), version_bootloader);

	/* success */
	return TRUE;
}

static gboolean
fu_lxs_touch_device_ensure_mode(FuLxsTouchDevice *self, GError **error)
{
	g_autoptr(FuStructLxsTouchInterface) st = NULL;
	g_autofree gchar *protocol_name = NULL;
	guint8 buf[8] = {0};

	if (!fu_lxs_touch_hid_device_read_data(FU_LXS_TOUCH_HID_DEVICE(self),
					       FU_LXS_TOUCH_REG_INFO_INTERFACE,
					       buf,
					       sizeof(buf),
					       error))
		return FALSE;

	st = fu_struct_lxs_touch_interface_parse(buf, sizeof(buf), 0x0, error);
	if (st == NULL)
		return FALSE;

	protocol_name = fu_struct_lxs_touch_interface_get_protocol_name(st);
	if (protocol_name == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "no protocol name");
		return FALSE;
	}
	if (g_str_has_prefix(protocol_name, FU_LXS_TOUCH_PROTOCOL_NAME_DFUP)) {
		fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_IS_BOOTLOADER);
	} else if (g_str_has_prefix(protocol_name, FU_LXS_TOUCH_PROTOCOL_NAME_SWIP)) {
		fu_device_remove_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_IS_BOOTLOADER);
	} else {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "unknown protocol mode");
		return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_lxs_touch_device_ensure_panel_info(FuLxsTouchDevice *self, GError **error)
{
	g_autoptr(FuStructLxsTouchPanel) st = NULL;
	guint8 buf[8] = {0};

	if (fu_device_has_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_IS_BOOTLOADER))
		return TRUE;

	if (!fu_lxs_touch_hid_device_read_data(FU_LXS_TOUCH_HID_DEVICE(self),
					       FU_LXS_TOUCH_REG_INFO_PANEL,
					       buf,
					       sizeof(buf),
					       error))
		return FALSE;
	st = fu_struct_lxs_touch_panel_parse(buf, sizeof(buf), 0x0, error);
	if (st == NULL)
		return FALSE;
	GET_PRIVATE(self)->x_size = fu_struct_lxs_touch_panel_get_x_node(st);
	GET_PRIVATE(self)->y_size = fu_struct_lxs_touch_panel_get_y_node(st);

	/* success */
	return TRUE;
}

static gboolean
fu_lxs_touch_device_ensure_4k_mode(FuLxsTouchDevice *self, GError **error)
{
	guint8 buf[8] = {0};
	g_autoptr(FuStructLxsTouchFlashIapCmd) st_req = fu_struct_lxs_touch_flash_iap_cmd_new();
	g_autoptr(FuStructLxsTouchFlashIapCmd) st_res = NULL;

	fu_struct_lxs_touch_flash_iap_cmd_set_cmd(st_req, FU_LXS_TOUCH_CMD_FLASH_4KB_UPDATE_MODE);
	if (!fu_lxs_touch_hid_device_write(FU_LXS_TOUCH_HID_DEVICE(self),
					   FU_LXS_TOUCH_REG_FLASH_IAP_CTRL_CMD,
					   st_req->buf->data,
					   st_req->buf->len,
					   error))
		return FALSE;
	if (!fu_lxs_touch_device_wait_ready(self, error))
		return FALSE;
	if (!fu_lxs_touch_hid_device_read_data(FU_LXS_TOUCH_HID_DEVICE(self),
					       FU_LXS_TOUCH_REG_FLASH_IAP_CTRL_CMD,
					       buf,
					       sizeof(buf),
					       error))
		return FALSE;
	st_res = fu_struct_lxs_touch_flash_iap_cmd_parse(buf, sizeof(buf), 0x0, error);
	if (st_res == NULL)
		return FALSE;
	if (fu_struct_lxs_touch_flash_iap_cmd_get_status(st_res) != 0)
		fu_device_add_private_flag(FU_DEVICE(self), FU_LXS_TOUCH_DEVICE_FLAG_USE_4K_MODE);
	else
		fu_device_remove_private_flag(FU_DEVICE(self),
					      FU_LXS_TOUCH_DEVICE_FLAG_USE_4K_MODE);

	/* success */
	return TRUE;
}

static gboolean
fu_lxs_touch_device_set_mode(FuLxsTouchDevice *self, FuLxsTouchMode mode, GError **error)
{
	g_autoptr(FuStructLxsTouchSetter) st = NULL;
	guint8 buf[FU_STRUCT_LXS_TOUCH_SETTER_SIZE] = {0};

	if (!fu_lxs_touch_hid_device_read_data(FU_LXS_TOUCH_HID_DEVICE(self),
					       FU_LXS_TOUCH_REG_CTRL_SETTER,
					       buf,
					       sizeof(buf),
					       NULL)) {
		st = fu_struct_lxs_touch_setter_new();
		fu_struct_lxs_touch_setter_set_mode(st, mode);
	} else {
		st = fu_struct_lxs_touch_setter_parse(buf, sizeof(buf), 0x0, error);
		if (st == NULL)
			return FALSE;
		fu_struct_lxs_touch_setter_set_mode(st, mode);
	}

	if (!fu_lxs_touch_hid_device_write(FU_LXS_TOUCH_HID_DEVICE(self),
					   FU_LXS_TOUCH_REG_CTRL_SETTER,
					   st->buf->data,
					   st->buf->len,
					   error))
		return FALSE;

	if (mode == FU_LXS_TOUCH_MODE_DFUP)
		fu_device_sleep(FU_DEVICE(self), FU_LXS_TOUCH_DFUP_WAIT_MS);

	if (!fu_lxs_touch_device_wait_ready(self, error))
		return FALSE;

	if (mode == FU_LXS_TOUCH_MODE_DFUP) {
		if (!fu_lxs_touch_device_ensure_4k_mode(self, error))
			return FALSE;
	}

	return TRUE;
}

static gchar *
fu_lxs_touch_device_get_protocol_name(FuLxsTouchDevice *self, GError **error)
{
	guint8 buf[8] = {0};
	g_autofree gchar *protocol_name = NULL;
	g_autoptr(FuStructLxsTouchInterface) st = NULL;

	if (!fu_lxs_touch_hid_device_read_data(FU_LXS_TOUCH_HID_DEVICE(self),
					       FU_LXS_TOUCH_REG_INFO_INTERFACE,
					       buf,
					       sizeof(buf),
					       error))
		return NULL;
	st = fu_struct_lxs_touch_interface_parse(buf, sizeof(buf), 0x0, error);
	if (st == NULL)
		return NULL;

	/* a name of zero bytes is not a name: without an error the retry of a caller would stop */
	protocol_name = fu_struct_lxs_touch_interface_get_protocol_name(st);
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
fu_lxs_touch_device_wait_dfup_cb(FuDevice *device, gpointer user_data, GError **error)
{
	FuLxsTouchDevice *self = FU_LXS_TOUCH_DEVICE(device);
	g_autofree gchar *protocol_name = NULL;

	protocol_name = fu_lxs_touch_device_get_protocol_name(self, error);
	if (protocol_name == NULL)
		return FALSE;
	if (!g_str_has_prefix(protocol_name, FU_LXS_TOUCH_PROTOCOL_NAME_DFUP)) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "device is still in %s mode",
			    protocol_name);
		return FALSE;
	}

	/* success */
	return TRUE;
}

/* the application of the SW47702 jumps to the bootloader when it is told to. That is not there for
 * a while, and a reconnect would be needed that I2C HID does not need, so the protocol name is
 * polled after a delay, and not read at once like the SW42101 can. It does not jump with the mode
 * alone: the DFUP flag of the setter has to be written too, which is done on its own, as the
 * vendor's tool does. READY is not read. Like the tool, nothing is written when the setter already
 * has the mode */
static gboolean
fu_lxs_touch_device_ensure_dfup(FuLxsTouchDevice *self, GError **error)
{
	guint8 buf[FU_LXS_TOUCH_SETTER_SIZE] = {0};
	guint8 flag = 0x01;
	guint8 mode_before;
	g_autoptr(GError) error_flag = NULL;

	/* the whole setter is written back with what the device had in it: a setter that cannot
	 * be read is not written, as the bytes that are not known would be set to zero */
	if (!fu_lxs_touch_hid_device_read_data(FU_LXS_TOUCH_HID_DEVICE(self),
					       FU_LXS_TOUCH_REG_CTRL_SETTER,
					       buf,
					       sizeof(buf),
					       error))
		return FALSE;
	mode_before = buf[0];
	if (mode_before == FU_LXS_TOUCH_MODE_DFUP)
		return TRUE;
	buf[0] = FU_LXS_TOUCH_MODE_DFUP;
	if (!fu_lxs_touch_hid_device_write(FU_LXS_TOUCH_HID_DEVICE(self),
					   FU_LXS_TOUCH_REG_CTRL_SETTER,
					   buf,
					   sizeof(buf),
					   error))
		return FALSE;
	if (!fu_lxs_touch_hid_device_write(FU_LXS_TOUCH_HID_DEVICE(self),
					   FU_LXS_TOUCH_REG_CTRL_DFUP_FLAG,
					   &flag,
					   sizeof(flag),
					   &error_flag)) {
		g_autoptr(GError) error_restore = NULL;

		/* the mode is not enough for the application to jump, and a setter that has it
		 * would make the next try think that the device is on its way: put it back */
		buf[0] = mode_before;
		if (!fu_lxs_touch_hid_device_write(FU_LXS_TOUCH_HID_DEVICE(self),
						   FU_LXS_TOUCH_REG_CTRL_SETTER,
						   buf,
						   sizeof(buf),
						   &error_restore))
			g_debug("cannot put the mode back: %s", error_restore->message);
		g_propagate_error(error, g_steal_pointer(&error_flag));
		return FALSE;
	}

	/* the application copies the bootloader and jumps to it */
	fu_device_sleep(FU_DEVICE(self), FU_LXS_TOUCH_DFUP_JUMP_WAIT_MS);
	return fu_lxs_touch_hid_device_poll(FU_LXS_TOUCH_HID_DEVICE(self),
					    fu_lxs_touch_device_wait_dfup_cb,
					    NULL,
					    FU_LXS_TOUCH_DFUP_POLL_COUNT,
					    FU_LXS_TOUCH_DFUP_POLL_DELAY_MS,
					    error);
}

static gboolean
fu_lxs_touch_device_setup(FuDevice *device, GError **error)
{
	FuLxsTouchDevice *self = FU_LXS_TOUCH_DEVICE(device);

	if (!fu_lxs_touch_device_ensure_mode(self, error))
		return FALSE;
	/* the version register is readable regardless of protocol mode, but fwupd
	 * requires every device to report a version before an install can proceed --
	 * so this must not be skipped while the device is in DFUP/bootloader mode */
	if (!fu_lxs_touch_device_ensure_version(self, error))
		return FALSE;
	if (!fu_device_has_flag(device, FWUPD_DEVICE_FLAG_IS_BOOTLOADER)) {
		if (!fu_lxs_touch_device_ensure_panel_info(self, error))
			return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_lxs_touch_device_detach(FuDevice *device, FuProgress *progress, GError **error)
{
	FuLxsTouchDevice *self = FU_LXS_TOUCH_DEVICE(device);
	gboolean ret;

	if (fu_device_has_flag(device, FWUPD_DEVICE_FLAG_IS_BOOTLOADER))
		return TRUE;
	if (fu_device_has_private_flag(device, FU_LXS_TOUCH_DEVICE_FLAG_DFUP_FLAG))
		ret = fu_lxs_touch_device_ensure_dfup(self, error);
	else
		ret = fu_lxs_touch_device_set_mode(self, FU_LXS_TOUCH_MODE_DFUP, error);
	if (!ret) {
		g_prefix_error_literal(error, "failed to enter DFUP mode: ");
		return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_lxs_touch_device_write_normal_chunk(FuLxsTouchDevice *self, FuChunk *chk, GError **error)
{
	g_autoptr(FuStructLxsTouchFlashIapCmd) st_req = fu_struct_lxs_touch_flash_iap_cmd_new();
	g_autoptr(GPtrArray) blocks = NULL;

	blocks = fu_chunk_array_new(fu_chunk_get_data(chk),
				    fu_chunk_get_data_sz(chk),
				    FU_LXS_TOUCH_REG_PARAMETER_BUFFER,
				    FU_CHUNK_PAGESZ_NONE,
				    FU_LXS_TOUCH_TRANSMIT_UNIT_NORMAL,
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
	}
	fu_struct_lxs_touch_flash_iap_cmd_set_addr(st_req, fu_chunk_get_address(chk));
	fu_struct_lxs_touch_flash_iap_cmd_set_size(st_req, fu_chunk_get_data_sz(chk));
	fu_struct_lxs_touch_flash_iap_cmd_set_status(st_req, 0);
	fu_struct_lxs_touch_flash_iap_cmd_set_cmd(st_req, FU_LXS_TOUCH_CMD_FLASH_WRITE);
	if (!fu_lxs_touch_hid_device_write(FU_LXS_TOUCH_HID_DEVICE(self),
					   FU_LXS_TOUCH_REG_FLASH_IAP_CTRL_CMD,
					   st_req->buf->data,
					   st_req->buf->len,
					   error))
		return FALSE;
	if (!fu_lxs_touch_device_wait_ready(self, error)) {
		g_prefix_error_literal(error, "flash write failed: ");
		return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_lxs_touch_device_write_normal_chunks(FuLxsTouchDevice *self,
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
		if (!fu_lxs_touch_device_write_normal_chunk(self, chk, error))
			return FALSE;
		fu_progress_step_done(progress);
	}

	/* success */
	return TRUE;
}

static gboolean
fu_lxs_touch_device_write_4k_chunk(FuLxsTouchDevice *self, FuChunk *chk, GError **error)
{
	g_autoptr(FuStructLxsTouchFlashIapCmd) st_req = fu_struct_lxs_touch_flash_iap_cmd_new();
	g_autoptr(GPtrArray) blocks = NULL;

	blocks = fu_chunk_array_new(fu_chunk_get_data(chk),
				    fu_chunk_get_data_sz(chk),
				    FU_LXS_TOUCH_REG_PARAMETER_BUFFER,
				    FU_CHUNK_PAGESZ_NONE,
				    FU_LXS_TOUCH_TRANSMIT_UNIT_4K,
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
	}
	fu_struct_lxs_touch_flash_iap_cmd_set_addr(st_req, fu_chunk_get_address(chk));
	fu_struct_lxs_touch_flash_iap_cmd_set_size(st_req, fu_chunk_get_data_sz(chk));
	fu_struct_lxs_touch_flash_iap_cmd_set_cmd(st_req, FU_LXS_TOUCH_CMD_FLASH_WRITE);
	if (!fu_lxs_touch_hid_device_write(FU_LXS_TOUCH_HID_DEVICE(self),
					   FU_LXS_TOUCH_REG_FLASH_IAP_CTRL_CMD,
					   st_req->buf->data,
					   st_req->buf->len,
					   error))
		return FALSE;
	if (!fu_lxs_touch_device_wait_ready(self, error)) {
		g_prefix_error_literal(error, "flash write failed in 4K mode: ");
		return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_lxs_touch_device_write_4k_chunk_cb(FuDevice *device, gpointer user_data, GError **error)
{
	FuLxsTouchDevice *self = FU_LXS_TOUCH_DEVICE(device);
	FuChunk *chk = (FuChunk *)user_data;
	return fu_lxs_touch_device_write_4k_chunk(self, chk, error);
}

static gboolean
fu_lxs_touch_device_write_4k_chunks(FuLxsTouchDevice *self,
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
				     fu_lxs_touch_device_write_4k_chunk_cb,
				     5,
				     chk,
				     error))
			return FALSE;
		fu_progress_step_done(progress);
	}

	/* success */
	return TRUE;
}

static gboolean
fu_lxs_touch_device_reset_wdt(FuLxsTouchDevice *self, GError **error)
{
	g_autoptr(GError) error_local = NULL;
	g_autoptr(FuStructLxsTouchSetter) st = fu_struct_lxs_touch_setter_new();

	fu_struct_lxs_touch_setter_set_mode(st, (FuLxsTouchMode)FU_LXS_TOUCH_CMD_WATCHDOG_RESET);
	if (!fu_lxs_touch_hid_device_write(FU_LXS_TOUCH_HID_DEVICE(self),
					   FU_LXS_TOUCH_REG_CTRL_SETTER,
					   st->buf->data,
					   st->buf->len,
					   &error_local)) {
		if (!g_error_matches(error_local, FWUPD_ERROR, FWUPD_ERROR_BUSY)) {
			g_propagate_prefixed_error(error,
						   g_steal_pointer(&error_local),
						   "failed to reset WDT: ");
			return FALSE;
		}
		g_debug("ignoring watchdog reset failure: %s", error_local->message);
	}

	/* success */
	return TRUE;
}

static gboolean
fu_lxs_touch_device_check_result_cb(FuDevice *device, gpointer user_data, GError **error)
{
	FuLxsTouchDevice *self = FU_LXS_TOUCH_DEVICE(device);
	guint8 *result = (guint8 *)user_data;

	if (!fu_lxs_touch_hid_device_read_data(FU_LXS_TOUCH_HID_DEVICE(self),
					       FU_LXS_TOUCH_REG_CTRL_RESULT,
					       result,
					       1,
					       error))
		return FALSE;
	if (*result == FU_LXS_TOUCH_UPDATE_RESULT_NONE || *result == G_MAXUINT8) {
		g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_INTERNAL, "result not ready");
		return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_lxs_touch_device_check_result(FuLxsTouchDevice *self, GError **error)
{
	guint8 result = 0;
	guint8 clear = 0;
	g_autoptr(GError) error_local = NULL;

	if (!fu_lxs_touch_hid_device_poll(FU_LXS_TOUCH_HID_DEVICE(self),
					  fu_lxs_touch_device_check_result_cb,
					  &result,
					  FU_LXS_TOUCH_RESULT_POLL_COUNT,
					  FU_LXS_TOUCH_RESULT_POLL_DELAY_MS,
					  &error_local)) {
		/* same as the vendor's tool: no result is not fatal */
		g_debug("no update result reported: %s", error_local->message);
		return TRUE;
	}

	/* acknowledge */
	if (!fu_lxs_touch_hid_device_write(FU_LXS_TOUCH_HID_DEVICE(self),
					   FU_LXS_TOUCH_REG_CTRL_RESULT,
					   &clear,
					   1,
					   error))
		return FALSE;
	if (result >= FU_LXS_TOUCH_UPDATE_RESULT_UNKNOWN_FAIL) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_WRITE,
			    "firmware update failed: %s (%u)",
			    fu_lxs_touch_update_result_to_string(result),
			    result);
		return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_lxs_touch_device_write_firmware(FuDevice *device,
				   FuFirmware *firmware,
				   FuProgress *progress,
				   FwupdInstallFlags flags,
				   GError **error)
{
	FuLxsTouchDevice *self = FU_LXS_TOUCH_DEVICE(device);
	guint32 fw_offset = fu_lxs_touch_firmware_get_offset(FU_LXS_TOUCH_FIRMWARE(firmware));
	g_autoptr(FuInputStream) stream = NULL;
	g_autofree gchar *protocol_name = NULL;

	/* verify in DFUP mode */
	protocol_name = fu_lxs_touch_device_get_protocol_name(self, error);
	if (protocol_name == NULL)
		return FALSE;
	if (!g_str_has_prefix(protocol_name, FU_LXS_TOUCH_PROTOCOL_NAME_DFUP)) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INTERNAL,
				    "device not in DFUP mode");
		return FALSE;
	}

	/* send chunks */
	stream = fu_firmware_get_stream(firmware, error);
	if (stream == NULL)
		return FALSE;
	if (fu_device_has_private_flag(device, FU_LXS_TOUCH_DEVICE_FLAG_USE_4K_MODE)) {
		g_autoptr(FuChunkArray) chunks = NULL;
		chunks = fu_chunk_array_new_from_stream(stream,
							fw_offset,
							0x0,
							FU_LXS_TOUCH_DOWNLOAD_CHUNK_SIZE_4K,
							error);
		if (chunks == NULL)
			return FALSE;
		if (!fu_lxs_touch_device_write_4k_chunks(self, chunks, progress, error))
			return FALSE;
	} else {
		g_autoptr(FuChunkArray) chunks = NULL;
		chunks = fu_chunk_array_new_from_stream(stream,
							fw_offset,
							0x0,
							FU_LXS_TOUCH_DOWNLOAD_CHUNK_SIZE_NORMAL,
							error);
		if (chunks == NULL)
			return FALSE;
		if (!fu_lxs_touch_device_write_normal_chunks(self, chunks, progress, error))
			return FALSE;
	}
	if (!fu_lxs_touch_device_reset_wdt(self, error))
		return FALSE;
	if (fu_device_has_private_flag(device, FU_LXS_TOUCH_DEVICE_FLAG_CHECK_RESULT)) {
		if (!fu_lxs_touch_device_check_result(self, error))
			return FALSE;
	}

	/* I2C HID devices do not disconnect/reconnect after watchdog reset;
	 * the same /dev/hidrawN node remains. Wait for the device to settle. */
	fu_device_sleep(device, FU_LXS_TOUCH_RESET_WAIT_MS);
	return TRUE;
}

static gboolean
fu_lxs_touch_device_attach(FuDevice *device, FuProgress *progress, GError **error)
{
	FuLxsTouchDevice *self = FU_LXS_TOUCH_DEVICE(device);
	g_autofree gchar *protocol_name = NULL;
	g_autoptr(GError) error_local = NULL;

	/* the engine attaches the device after a failed update too, which can leave it in the
	 * bootloader: there is nothing to leave when the application is running, and a device that
	 * cannot be read is reset as well */
	if (!fu_device_has_private_flag(device, FU_LXS_TOUCH_DEVICE_FLAG_ATTACH_RESET))
		return TRUE;
	protocol_name = fu_lxs_touch_device_get_protocol_name(self, &error_local);
	if (protocol_name != NULL &&
	    g_str_has_prefix(protocol_name, FU_LXS_TOUCH_PROTOCOL_NAME_SWIP)) {
		g_debug("already in application mode");
		return TRUE;
	}
	if (error_local != NULL)
		g_debug("cannot read the protocol name: %s", error_local->message);
	if (!fu_lxs_touch_device_reset_wdt(self, error))
		return FALSE;
	fu_device_sleep(device, FU_LXS_TOUCH_RESET_WAIT_MS);

	/* success */
	return TRUE;
}

static void
fu_lxs_touch_device_set_progress(FuDevice *device, FuProgress *progress)
{
	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_add_step(progress, FWUPD_STATUS_DECOMPRESSING, 0, "prepare-firmware");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 2, "detach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 94, "write");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 2, "attach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_BUSY, 2, "reload");
}

static void
fu_lxs_touch_device_init(FuLxsTouchDevice *self)
{
	fu_device_set_remove_delay(FU_DEVICE(self), FU_DEVICE_REMOVE_DELAY_RE_ENUMERATE);
	fu_device_add_protocol(FU_DEVICE(self), "com.lxsemicon.touch");
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_UPDATABLE);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_UNSIGNED_PAYLOAD);
	fu_device_add_icon(FU_DEVICE(self), FU_DEVICE_ICON_INPUT_TOUCHPAD);
	fu_device_set_version_format(FU_DEVICE(self), FWUPD_VERSION_FORMAT_PLAIN);
	fu_device_set_install_duration(FU_DEVICE(self), 60);
	fu_device_set_firmware_gtype(FU_DEVICE(self), FU_TYPE_LXS_TOUCH_FIRMWARE);
}

static void
fu_lxs_touch_device_class_init(FuLxsTouchDeviceClass *klass)
{
	FuDeviceClass *device_class = FU_DEVICE_CLASS(klass);
	device_class->setup = fu_lxs_touch_device_setup;
	device_class->reload = fu_lxs_touch_device_setup;
	device_class->detach = fu_lxs_touch_device_detach;
	device_class->attach = fu_lxs_touch_device_attach;
	device_class->write_firmware = fu_lxs_touch_device_write_firmware;
	device_class->to_string = fu_lxs_touch_device_to_string;
	device_class->set_progress = fu_lxs_touch_device_set_progress;
	fu_device_register_private_flag(device_class, FU_LXS_TOUCH_DEVICE_FLAG_ATTACH_RESET);
	fu_device_register_private_flag(device_class, FU_LXS_TOUCH_DEVICE_FLAG_USE_4K_MODE);
	fu_device_register_private_flag(device_class, FU_LXS_TOUCH_DEVICE_FLAG_CHECK_RESULT);
	fu_device_register_private_flag(device_class, FU_LXS_TOUCH_DEVICE_FLAG_CORE_VERSION_ONLY);
	fu_device_register_private_flag(device_class, FU_LXS_TOUCH_DEVICE_FLAG_DFUP_FLAG);
}
