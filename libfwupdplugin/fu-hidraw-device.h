/*
 * Copyright 2024 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include "fu-hid-descriptor.h"
#include "fu-hid-struct.h"
#include "fu-udev-device.h"

G_BEGIN_DECLS

#define FU_TYPE_HIDRAW_DEVICE (fu_hidraw_device_get_type())
G_DECLARE_DERIVABLE_TYPE(FuHidrawDevice, fu_hidraw_device, FU, HIDRAW_DEVICE, FuUdevDevice)

struct _FuHidrawDeviceClass {
	FuUdevDeviceClass parent_class;
};

/**
 * FuHidrawDeviceWatchFunc:
 * @self: a #FuHidrawDevice
 * @blob: the data read from the device
 * @user_data: user data
 * @error: (nullable): optional return location for an error
 *
 * Callback for when data is available on the hidraw device.
 *
 * Returns: %TRUE for success
 **/
typedef gboolean (*FuHidrawDeviceWatchFunc)(FuHidrawDevice *self,
					    GBytes *blob,
					    gpointer user_data,
					    GError **error);

FuHidBusType
fu_hidraw_device_get_bus_type(FuHidrawDevice *self) G_GNUC_NON_NULL(1) G_GNUC_PURE;

gboolean
fu_hidraw_device_set_feature(FuHidrawDevice *self,
			     const guint8 *buf,
			     gsize bufsz,
			     FuIoctlFlags flags,
			     GError **error) G_GNUC_WARN_UNUSED_RESULT G_GNUC_NON_NULL(1, 2);
gboolean
fu_hidraw_device_get_feature(FuHidrawDevice *self,
			     guint8 *buf,
			     gsize bufsz,
			     FuIoctlFlags flags,
			     GError **error) G_GNUC_WARN_UNUSED_RESULT G_GNUC_NON_NULL(1, 2);
gboolean
fu_hidraw_device_get_input(FuHidrawDevice *self,
			   guint8 *buf,
			   gsize bufsz,
			   FuIoctlFlags flags,
			   GError **error) G_GNUC_WARN_UNUSED_RESULT G_GNUC_NON_NULL(1, 2);
gboolean
fu_hidraw_device_set_report(FuHidrawDevice *self,
			    const guint8 *buf,
			    gsize bufsz,
			    FuIoChannelFlags flags,
			    GError **error);
gboolean
fu_hidraw_device_get_report(FuHidrawDevice *self,
			    guint8 *buf,
			    gsize bufsz,
			    FuIoChannelFlags flags,
			    GError **error);
FuHidDescriptor *
fu_hidraw_device_parse_descriptor(FuHidrawDevice *self, GError **error) G_GNUC_WARN_UNUSED_RESULT
    G_GNUC_NON_NULL(1);

gboolean
fu_hidraw_device_watch(FuHidrawDevice *self,
		       gsize bufsz,
		       FuHidrawDeviceWatchFunc func,
		       gpointer user_data,
		       GError **error) G_GNUC_WARN_UNUSED_RESULT G_GNUC_NON_NULL(1, 3);

G_END_DECLS
