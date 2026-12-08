/*
 * Copyright 2026 JS Park <mameforever2@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include "fu-lxs-touch-hid-device.h"

#define FU_TYPE_LXS_TOUCH_DEVICE (fu_lxs_touch_device_get_type())
G_DECLARE_DERIVABLE_TYPE(FuLxsTouchDevice,
			 fu_lxs_touch_device,
			 FU,
			 LXS_TOUCH_DEVICE,
			 FuLxsTouchHidDevice)

struct _FuLxsTouchDeviceClass {
	FuLxsTouchHidDeviceClass parent_class;
};

/* the device supports the 4KB update mode, which is found out when it is switched to DFUP */
#define FU_LXS_TOUCH_DEVICE_FLAG_USE_4K_MODE "use-4k-mode"
/* read the update result code after the reset */
#define FU_LXS_TOUCH_DEVICE_FLAG_CHECK_RESULT "check-result"
/* the version is the core version only, as MSB.LSB */
#define FU_LXS_TOUCH_DEVICE_FLAG_CORE_VERSION_ONLY "core-version-only"
/* the engine attaches the device after a failed update too: reset it if it is still in the
 * bootloader, as it would be without a touch screen */
#define FU_LXS_TOUCH_DEVICE_FLAG_ATTACH_RESET "attach-reset"
/* the device waits for a flag in the setter to switch to DFUP */
#define FU_LXS_TOUCH_DEVICE_FLAG_DFUP_FLAG "dfup-flag"
