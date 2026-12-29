/*
 * Copyright 2026 Aaron Ye <aaron_ye@ilitek.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#define FU_TYPE_ILITEK_TDDI_DEVICE (fu_ilitek_tddi_device_get_type())
G_DECLARE_FINAL_TYPE(FuIlitekTddiDevice,
		     fu_ilitek_tddi_device,
		     FU,
		     ILITEK_TDDI_DEVICE,
		     FuHidrawDevice)
