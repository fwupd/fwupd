/*
 * Copyright 2021 Ricardo Cañuelo <ricardo.canuelo@collabora.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#include "fu-genesys-struct.h"
#include "fu-genesys-usbhub-struct.h"

#define FU_TYPE_GENESYS_USBHUB_DEVICE (fu_genesys_usbhub_device_get_type())

G_DECLARE_FINAL_TYPE(FuGenesysUsbhubDevice,
		     fu_genesys_usbhub_device,
		     FU,
		     GENESYS_USBHUB_DEVICE,
		     FuUsbDevice)

#define FU_GENESYS_USBHUB_FLAG_VERIFY_PROJECT "verify-project"

gboolean
fu_genesys_usbhub_device_check_dual_bank_version(FuGenesysIspModel model,
						 FuGenesysUsbhubBankState other_bank_state,
						 guint16 other_bank_version,
						 guint16 target_version,
						 GError **error);
