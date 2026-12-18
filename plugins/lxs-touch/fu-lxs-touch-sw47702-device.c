/*
 * Copyright 2026 JS Park <mameforever2@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-lxs-touch-sw47702-device.h"
#include "fu-lxs-touch-sw47702-firmware.h"

struct _FuLxsTouchSw47702Device {
	FuLxsTouchDevice parent_instance;
};

G_DEFINE_TYPE(FuLxsTouchSw47702Device, fu_lxs_touch_sw47702_device, FU_TYPE_LXS_TOUCH_DEVICE)

static void
fu_lxs_touch_sw47702_device_init(FuLxsTouchSw47702Device *self)
{
	fu_device_add_private_flag(FU_DEVICE(self), FU_LXS_TOUCH_DEVICE_FLAG_ATTACH_RESET);
	fu_device_add_private_flag(FU_DEVICE(self), FU_LXS_TOUCH_DEVICE_FLAG_CHECK_RESULT);
	/* the version is the core version only, as MSB.LSB like the metainfo release version */
	fu_device_set_version_format(FU_DEVICE(self), FWUPD_VERSION_FORMAT_PAIR);
	fu_device_add_private_flag(FU_DEVICE(self), FU_LXS_TOUCH_DEVICE_FLAG_CORE_VER_ONLY);
	/* DFUP is the mode, and then the DFUP flag on its own, which the application waits for */
	fu_device_add_private_flag(FU_DEVICE(self), FU_LXS_TOUCH_DEVICE_FLAG_DFUP_FLAG);
	fu_device_set_firmware_gtype(FU_DEVICE(self), FU_TYPE_LXS_TOUCH_SW47702_FIRMWARE);
}

static void
fu_lxs_touch_sw47702_device_class_init(FuLxsTouchSw47702DeviceClass *klass)
{
}
