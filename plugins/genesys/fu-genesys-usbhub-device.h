/*
 * Copyright 2021 Ricardo Cañuelo <ricardo.canuelo@collabora.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#include "fu-genesys-usbhub-struct.h"

#define FU_TYPE_GENESYS_USBHUB_DEVICE (fu_genesys_usbhub_device_get_type())

G_DECLARE_FINAL_TYPE(FuGenesysUsbhubDevice,
		     fu_genesys_usbhub_device,
		     FU,
		     GENESYS_USBHUB_DEVICE,
		     FuUsbDevice)

#define FU_GENESYS_USBHUB_FLAG_PROXY_REQUIRED  "proxy-required"
#define FU_GENESYS_USBHUB_FLAG_BUILD_PARENT_ID "build-parent-id"
#define FU_GENESYS_USBHUB_FLAG_VERIFY_PROJECT  "verify-project"

typedef struct {
	guint32 addr;
	guint32 code_size;
	guint16 version;
	FuGenesysUsbhubBankState state;
} FuGenesysBank;

FuGenesysUsbhubBankState
fu_genesys_usbhub_device_bank_state_from_error(const GError *error);
FuGenesysUsbhubBankState
fu_genesys_usbhub_device_bank_state_from_image(const guint8 *buf, gsize bufsz);
gboolean
fu_genesys_usbhub_device_select_update_bank2(gboolean is_gl3523,
					     const FuGenesysBank *bank1,
					     const FuGenesysBank *bank2,
					     gboolean *backup_bank1);
gboolean
fu_genesys_usbhub_device_validate_bank_code_size(guint32 code_size,
						 guint32 capacity,
						 GError **error) G_GNUC_WARN_UNUSED_RESULT;
gboolean
fu_genesys_usbhub_device_check_update_bank(gboolean banks_compared,
					   gboolean newest_bank_runs,
					   gboolean update_bank2,
					   FuGenesysUsbhubBankState bank1_state,
					   FuGenesysUsbhubBankState bank2_state,
					   guint16 bank1_version,
					   guint16 bank2_version,
					   gboolean other_bank_runs,
					   guint16 target_version,
					   GError **error);
