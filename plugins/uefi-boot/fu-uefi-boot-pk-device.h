/*
 * Copyright 2022 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#define FU_TYPE_UEFI_BOOT_PK_DEVICE (fu_uefi_boot_pk_device_get_type())
G_DECLARE_FINAL_TYPE(FuUefiBootPkDevice, fu_uefi_boot_pk_device, FU, UEFI_PK_DEVICE, FuUefiDevice)

const gchar *
fu_uefi_boot_pk_device_get_key_id(FuUefiBootPkDevice *self) G_GNUC_NON_NULL(1);

FuUefiBootPkDevice *
fu_uefi_boot_pk_device_new(FuContext *ctx) G_GNUC_NON_NULL(1);
