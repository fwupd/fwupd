/*
 * Copyright 2026 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#define FU_TYPE_DEDIPROG_CFI_DEVICE (fu_dediprog_cfi_device_get_type())
G_DECLARE_FINAL_TYPE(FuDediprogCfiDevice,
		     fu_dediprog_cfi_device,
		     FU,
		     DEDIPROG_CFI_DEVICE,
		     FuCfiDevice)
