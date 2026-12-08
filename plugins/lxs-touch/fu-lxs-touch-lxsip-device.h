/*
 * Copyright 2026 JS Park <mameforever2@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include "fu-lxs-touch-hid-device.h"

#define FU_TYPE_LXS_TOUCH_LXSIP_DEVICE (fu_lxs_touch_lxsip_device_get_type())
G_DECLARE_FINAL_TYPE(FuLxsTouchLxsipDevice,
		     fu_lxs_touch_lxsip_device,
		     FU,
		     LXS_TOUCH_LXSIP_DEVICE,
		     FuLxsTouchHidDevice)
