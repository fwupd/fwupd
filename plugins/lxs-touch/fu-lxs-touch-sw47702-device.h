/*
 * Copyright 2026 JS Park <mameforever2@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include "fu-lxs-touch-device.h"

#define FU_TYPE_LXS_TOUCH_SW47702_DEVICE (fu_lxs_touch_sw47702_device_get_type())
G_DECLARE_FINAL_TYPE(FuLxsTouchSw47702Device,
		     fu_lxs_touch_sw47702_device,
		     FU,
		     LXS_TOUCH_SW47702_DEVICE,
		     FuLxsTouchDevice)
