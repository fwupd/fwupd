/*
 * Copyright 2026 Harsha Muttavarapu <harshams@google.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include "fu-backend.h"

G_BEGIN_DECLS

#define FU_TYPE_ANDROID_BLUETOOTH_BACKEND (fu_android_bluetooth_backend_get_type())
G_DECLARE_FINAL_TYPE(FuAndroidBluetoothBackend,
		     fu_android_bluetooth_backend,
		     FU,
		     ANDROID_BLUETOOTH_BACKEND,
		     FuBackend)

FuBackend *
fu_android_bluetooth_backend_new(FuContext *ctx) G_GNUC_NON_NULL(1);

G_END_DECLS
