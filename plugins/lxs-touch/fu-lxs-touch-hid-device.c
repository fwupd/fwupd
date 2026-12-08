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

	/* select the register with an empty write, then ask for its data and fetch the answer */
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

typedef struct {
	FuDeviceRetryFunc func;
	gpointer user_data;
	gint64 deadline; /* monotonic, in us */
} FuLxsTouchHidPollHelper;

static gboolean
fu_lxs_touch_hid_device_poll_cb(FuDevice *device, gpointer user_data, GError **error)
{
	FuLxsTouchHidPollHelper *helper = (FuLxsTouchHidPollHelper *)user_data;
	g_autoptr(GError) error_local = NULL;

	if (helper->func(device, helper->user_data, &error_local))
		return TRUE;

	/* a read that is not answered takes the HID timeout, which is a failed try and not the end
	 * of the poll: only the time of the whole poll ends it */
	if (g_get_monotonic_time() >= helper->deadline) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_TIMED_OUT,
			    "timed out after %u ms: %s",
			    (guint)FU_LXS_TOUCH_POLL_TIMEOUT_MS,
			    error_local->message);
		return FALSE;
	}
	if (g_error_matches(error_local, FWUPD_ERROR, FWUPD_ERROR_TIMED_OUT)) {
		g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_READ, error_local->message);
		return FALSE;
	}
	g_propagate_error(error, g_steal_pointer(&error_local));
	return FALSE;
}

gboolean
fu_lxs_touch_hid_device_poll(FuLxsTouchHidDevice *self,
			     FuDeviceRetryFunc func,
			     gpointer user_data,
			     guint count,
			     guint delay_ms,
			     GError **error)
{
	FuLxsTouchHidPollHelper helper = {
	    .func = func,
	    .user_data = user_data,
	    .deadline = g_get_monotonic_time() + ((gint64)FU_LXS_TOUCH_POLL_TIMEOUT_MS * 1000),
	};

	g_return_val_if_fail(FU_IS_LXS_TOUCH_HID_DEVICE(self), FALSE);
	return fu_device_retry_full(FU_DEVICE(self),
				    fu_lxs_touch_hid_device_poll_cb,
				    count,
				    delay_ms,
				    &helper,
				    error);
}

static void
fu_lxs_touch_hid_device_init(FuLxsTouchHidDevice *self)
{
	/* only the time of a poll ends it early, see fu_lxs_touch_hid_device_poll() */
	fu_device_retry_add_recovery(FU_DEVICE(self), FWUPD_ERROR, FWUPD_ERROR_TIMED_OUT, NULL);
	fu_udev_device_add_open_flag(FU_UDEV_DEVICE(self), FU_IO_CHANNEL_OPEN_FLAG_READ);
	fu_udev_device_add_open_flag(FU_UDEV_DEVICE(self), FU_IO_CHANNEL_OPEN_FLAG_WRITE);
	fu_udev_device_add_open_flag(FU_UDEV_DEVICE(self), FU_IO_CHANNEL_OPEN_FLAG_NONBLOCK);
}

static void
fu_lxs_touch_hid_device_class_init(FuLxsTouchHidDeviceClass *klass)
{
}
