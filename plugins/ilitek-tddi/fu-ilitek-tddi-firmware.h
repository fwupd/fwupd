/*
 * Copyright 2026 Aaron Ye <aaron_ye@ilitek.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#define FU_TYPE_ILITEK_TDDI_FIRMWARE (fu_ilitek_tddi_firmware_get_type())
G_DECLARE_FINAL_TYPE(FuIlitekTddiFirmware,
		     fu_ilitek_tddi_firmware,
		     FU,
		     ILITEK_TDDI_FIRMWARE,
		     FuIhexFirmware)

FuFirmware *
fu_ilitek_tddi_firmware_new(void);
