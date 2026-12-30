/*
 * Copyright 2026 B.O.W
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include "fu-hid-device.h"

#define FU_TYPE_BOW_HID_DEVICE (fu_bow_hid_device_get_type())
G_DECLARE_FINAL_TYPE(FuBowHidDevice, fu_bow_hid_device, FU, BOW_HID_DEVICE, FuHidDevice)
