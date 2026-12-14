/*
 * Copyright 2026 Harsha Muttavarapu <harshams@google.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include "fu-bluetooth-proxy.h"
#include "fu-device.h"
#include "fu-io-channel.h"

G_BEGIN_DECLS

#define FU_TYPE_ANDROID_BLUETOOTH_DEVICE (fu_android_bluetooth_device_get_type())
G_DECLARE_FINAL_TYPE(FuAndroidBluetoothDevice,
		     fu_android_bluetooth_device,
		     FU,
		     ANDROID_BLUETOOTH_DEVICE,
		     FuBluetoothProxy)

void
fu_android_bluetooth_device_add_uuid_handle(FuAndroidBluetoothDevice *self,
					    const gchar *uuid,
					    gint32 handle,
					    gint32 cccd_handle,
					    gint32 properties,
					    gint32 write_type) G_GNUC_NON_NULL(1, 2);
gboolean
fu_android_bluetooth_device_has_probe_failed(FuAndroidBluetoothDevice *self) G_GNUC_NON_NULL(1);

G_END_DECLS
