/*
 * Copyright 2023 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include "fu-drm-device-struct.h"
#include "fu-edid.h"
#include "fu-udev-device.h"

G_BEGIN_DECLS

#define FU_TYPE_DRM_DEVICE (fu_drm_device_get_type())
G_DECLARE_DERIVABLE_TYPE(FuDrmDevice, fu_drm_device, FU, DRM_DEVICE, FuUdevDevice)

struct _FuDrmDeviceClass {
	FuUdevDeviceClass parent_class;
};

gboolean
fu_drm_device_get_enabled(FuDrmDevice *self) G_GNUC_NON_NULL(1) G_GNUC_PURE;
FuDisplayState
fu_drm_device_get_state(FuDrmDevice *self) G_GNUC_NON_NULL(1) G_GNUC_PURE;
const gchar *
fu_drm_device_get_connector_id(FuDrmDevice *self) G_GNUC_NON_NULL(1) G_GNUC_PURE;
guint32
fu_drm_device_get_crtc_x(FuDrmDevice *self) G_GNUC_NON_NULL(1) G_GNUC_PURE;
guint32
fu_drm_device_get_crtc_y(FuDrmDevice *self) G_GNUC_NON_NULL(1) G_GNUC_PURE;
guint32
fu_drm_device_get_crtc_width(FuDrmDevice *self) G_GNUC_NON_NULL(1) G_GNUC_PURE;
guint32
fu_drm_device_get_crtc_height(FuDrmDevice *self) G_GNUC_NON_NULL(1) G_GNUC_PURE;
FuEdid *
fu_drm_device_get_edid(FuDrmDevice *self) G_GNUC_NON_NULL(1) G_GNUC_PURE;
gboolean
fu_drm_device_set_connector_status(FuDrmDevice *self,
				   FuDrmConnectorStatus status,
				   GError **error) G_GNUC_WARN_UNUSED_RESULT G_GNUC_NON_NULL(1);

G_END_DECLS
