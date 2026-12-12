/*
 * Copyright 2026 Realtek Corporation
 * Copyright 2026 Shadow Zhang <shadow_zhang@realsil.com.cn>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#pragma once

#include <fwupdplugin.h>

#define FU_TYPE_REALTEK_SCALER_HID_DEVICE (fu_realtek_scaler_hid_device_get_type())
G_DECLARE_FINAL_TYPE(FuRealtekScalerHidDevice,
		     fu_realtek_scaler_hid_device,
		     FU,
		     REALTEK_SCALER_HID_DEVICE,
		     FuHidDevice)
