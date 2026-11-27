/*
 * Copyright 2025 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#define FU_TYPE_UEFI_BOOT_KEK_DEVICE (fu_uefi_boot_kek_device_get_type())
G_DECLARE_FINAL_TYPE(FuUefiBootKekDevice,
		     fu_uefi_boot_kek_device,
		     FU,
		     UEFI_KEK_DEVICE,
		     FuUefiDevice)

FuUefiBootKekDevice *
fu_uefi_boot_kek_device_new(FuContext *ctx) G_GNUC_NON_NULL(1);
