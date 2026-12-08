/*
 * Copyright 2026 JS Park <mameforever2@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include "fu-lxs-touch-firmware.h"

#define FU_TYPE_LXS_TOUCH_LXSIP_FIRMWARE (fu_lxs_touch_lxsip_firmware_get_type())
G_DECLARE_FINAL_TYPE(FuLxsTouchLxsipFirmware,
		     fu_lxs_touch_lxsip_firmware,
		     FU,
		     LXS_TOUCH_LXSIP_FIRMWARE,
		     FuLxsTouchFirmware)
