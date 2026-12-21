/*
 * Copyright 2021 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include "fu-backend.h"

G_BEGIN_DECLS

#define FU_TYPE_UDEV_BACKEND (fu_udev_backend_get_type())
G_DECLARE_FINAL_TYPE(FuUdevBackend, fu_udev_backend, FU, UDEV_BACKEND, FuBackend)

typedef enum {
	FU_UDEV_BACKEND_EVENT_SOURCE_UDEV,
	FU_UDEV_BACKEND_EVENT_SOURCE_KERNEL,
} FuUdevBackendEventSource;

FuBackend *
fu_udev_backend_new(FuContext *ctx) G_GNUC_NON_NULL(1);
GPtrArray *
fu_udev_backend_strsplit_nul(GBytes *blob, GError **error) G_GNUC_NON_NULL(1);
gboolean
fu_udev_backend_parse_uevent(FuUdevBackend *self,
			     GBytes *blob,
			     FuUdevBackendEventSource source,
			     GError **error) G_GNUC_NON_NULL(1, 2);
gboolean
fu_udev_backend_is_device_unauthorized(FuUdevBackend *self, FuDevice *device) G_GNUC_NON_NULL(1, 2);

G_END_DECLS
