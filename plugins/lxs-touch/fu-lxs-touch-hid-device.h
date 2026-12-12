/*
 * Copyright 2026 JS Park <mameforever2@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#define FU_TYPE_LXS_TOUCH_HID_DEVICE (fu_lxs_touch_hid_device_get_type())
G_DECLARE_DERIVABLE_TYPE(FuLxsTouchHidDevice,
			 fu_lxs_touch_hid_device,
			 FU,
			 LXS_TOUCH_HID_DEVICE,
			 FuHidrawDevice)

struct _FuLxsTouchHidDeviceClass {
	FuHidrawDeviceClass parent_class;
};

/* register access, shared by the SWIP and LXSIP protocols */
gboolean
fu_lxs_touch_hid_device_write(FuLxsTouchHidDevice *self,
			      guint16 reg,
			      const guint8 *data,
			      guint16 datasz,
			      GError **error);
gboolean
fu_lxs_touch_hid_device_read_data(FuLxsTouchHidDevice *self,
				  guint16 reg,
				  guint8 *data,
				  gsize datasz,
				  GError **error);

/* polls the device until the function succeeds: there is a limit to the number of tries, and to
 * the time they take, as a try that is not answered takes as long as the HID timeout */
gboolean
fu_lxs_touch_hid_device_poll(FuLxsTouchHidDevice *self,
			     FuDeviceRetryFunc func,
			     gpointer user_data,
			     guint count,
			     guint delay_ms,
			     GError **error);
