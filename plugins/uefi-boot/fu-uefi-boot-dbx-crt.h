/*
 * Copyright 2026 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#define FU_TYPE_UEFI_BOOT_DBX_CRT (fu_uefi_boot_dbx_crt_get_type())
G_DECLARE_FINAL_TYPE(FuUefiBootDbxCrt, fu_uefi_boot_dbx_crt, FU, UEFI_BOOT_DBX_CRT, FuDevice)

/**
 * FU_UEFI_BOOT_DBX_CRT_FLAG_REVOCABLE:
 *
 * The db certificate can be revoked by adding it to the dbx.
 */
#define FU_UEFI_BOOT_DBX_CRT_FLAG_REVOCABLE "revocable"

FuDevice *
fu_uefi_boot_dbx_crt_new(FuContext *ctx, FuEfiX509Signature *sig) G_GNUC_NON_NULL(1, 2);
