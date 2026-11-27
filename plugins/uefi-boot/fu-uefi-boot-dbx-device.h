/*
 * Copyright 2020 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#define FU_TYPE_UEFI_BOOT_DBX_DEVICE (fu_uefi_boot_dbx_device_get_type())
G_DECLARE_FINAL_TYPE(FuUefiBootDbxDevice,
		     fu_uefi_boot_dbx_device,
		     FU,
		     UEFI_DBX_DEVICE,
		     FuUefiDevice)

FuUefiBootDbxDevice *
fu_uefi_boot_dbx_device_new(FuContext *ctx) G_GNUC_NON_NULL(1);
