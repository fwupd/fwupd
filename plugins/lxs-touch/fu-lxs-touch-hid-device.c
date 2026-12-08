/*
 * Copyright 2026 JS Park <mameforever2@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-lxs-touch-hid-device.h"
#include "fu-lxs-touch-struct.h"

G_DEFINE_TYPE(FuLxsTouchHidDevice, fu_lxs_touch_hid_device, FU_TYPE_HIDRAW_DEVICE)

#define FU_LXS_TOUCH_BUFFER_SIZE     64
#define FU_LXS_TOUCH_POLL_TIMEOUT_MS 30000

static gboolean
fu_lxs_touch_hid_device_read(FuLxsTouchHidDevice *self, guint16 reg, guint16 datasz, GError **error)
{
	g_autoptr(FuStructLxsTouchPacket) st = fu_struct_lxs_touch_packet_new();

	fu_struct_lxs_touch_packet_set_flag(st, FU_LXS_TOUCH_FLAG_READ);
	fu_struct_lxs_touch_packet_set_length(st, datasz);
	fu_struct_lxs_touch_packet_set_command(st, reg);
	fu_byte_array_set_size(st->buf, FU_LXS_TOUCH_BUFFER_SIZE, 0x0);
	return fu_hidraw_device_set_report(FU_HIDRAW_DEVICE(self),
					   st->buf->data,
					   st->buf->len,
					   FU_IO_CHANNEL_FLAG_SINGLE_SHOT,
					   error);
}

gboolean
fu_lxs_touch_hid_device_write(FuLxsTouchHidDevice *self,
			      guint16 reg,
			      const guint8 *data,
			      guint16 datasz,
			      GError **error)
{
	g_autoptr(FuStructLxsTouchPacket) st = fu_struct_lxs_touch_packet_new();

	/* add data */
	fu_struct_lxs_touch_packet_set_flag(st, FU_LXS_TOUCH_FLAG_WRITE);
	fu_struct_lxs_touch_packet_set_length(st, datasz + 2);
	fu_struct_lxs_touch_packet_set_command(st, reg);
	if (data != NULL)
		g_byte_array_append(st->buf, data, datasz);
	fu_byte_array_set_size(st->buf, FU_LXS_TOUCH_BUFFER_SIZE, 0x0);
	return fu_hidraw_device_set_report(FU_HIDRAW_DEVICE(self),
					   st->buf->data,
					   st->buf->len,
					   FU_IO_CHANNEL_FLAG_SINGLE_SHOT,
					   error);
}

gboolean
fu_lxs_touch_hid_device_read_data(FuLxsTouchHidDevice *self,
				  guint16 reg,
				  guint8 *data,
				  gsize datasz,
				  GError **error)
{
	guint8 buf[FU_LXS_TOUCH_BUFFER_SIZE] = {0};

	/* 0x68 then 0x69 */
	if (!fu_lxs_touch_hid_device_write(self, reg, NULL, 0, error))
		return FALSE;
	if (!fu_lxs_touch_hid_device_read(self, reg, datasz, error))
		return FALSE;
	if (!fu_hidraw_device_get_report(FU_HIDRAW_DEVICE(self),
					 buf,
					 FU_LXS_TOUCH_BUFFER_SIZE,
					 FU_IO_CHANNEL_FLAG_SINGLE_SHOT,
					 error))
		return FALSE;
	if (data != NULL) {
		if (!fu_memcpy_safe(data, datasz, 0x0, buf, sizeof(buf), 0x04, datasz, error))
			return FALSE;
	}

	/* success */
	return TRUE;
}

gboolean
fu_lxs_touch_hid_device_poll(FuLxsTouchHidDevice *self,
			     FuDeviceRetryFunc func,
			     gpointer user_data,
			     guint count,
			     guint delay_ms,
			     GError **error)
{
	gint64 deadline = g_get_monotonic_time() + ((gint64)FU_LXS_TOUCH_POLL_TIMEOUT_MS * 1000);

	g_return_val_if_fail(FU_IS_LXS_TOUCH_HID_DEVICE(self), FALSE);
	g_return_val_if_fail(func != NULL, FALSE);
	g_return_val_if_fail(count >= 1, FALSE);
	g_return_val_if_fail(error == NULL || *error == NULL, FALSE);

	for (guint i = 0;; i++) {
		g_autoptr(GError) error_local = NULL;

		if (i > 0)
			fu_device_sleep(FU_DEVICE(self), delay_ms);
		if (func(FU_DEVICE(self), user_data, &error_local))
			return TRUE;

		/* the reads of a device that does not answer take the HID timeout each, so the
		 * number of tries does not bound the time */
		if (g_get_monotonic_time() >= deadline) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_TIMED_OUT,
				    "timed out after %u ms: %s",
				    (guint)FU_LXS_TOUCH_POLL_TIMEOUT_MS,
				    error_local->message);
			return FALSE;
		}
		if (i >= count - 1) {
			g_propagate_prefixed_error(error,
						   g_steal_pointer(&error_local),
						   "failed after %u retries: ",
						   count);
			return FALSE;
		}
		g_debug("failed on try %u of %u: %s", i + 1, count, error_local->message);
	}
}

static void
fu_lxs_touch_hid_device_init(FuLxsTouchHidDevice *self)
{
	fu_udev_device_add_open_flag(FU_UDEV_DEVICE(self), FU_IO_CHANNEL_OPEN_FLAG_READ);
	fu_udev_device_add_open_flag(FU_UDEV_DEVICE(self), FU_IO_CHANNEL_OPEN_FLAG_WRITE);
	fu_udev_device_add_open_flag(FU_UDEV_DEVICE(self), FU_IO_CHANNEL_OPEN_FLAG_NONBLOCK);
}

static void
fu_lxs_touch_hid_device_class_init(FuLxsTouchHidDeviceClass *klass)
{
}
