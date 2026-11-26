/*
 * Copyright 2026 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#define FU_TYPE_UEFI_BOOT_DBX_SVN (fu_uefi_boot_dbx_svn_get_type())
G_DECLARE_FINAL_TYPE(FuUefiBootDbxSvn, fu_uefi_boot_dbx_svn, FU, UEFI_BOOT_DBX_SVN, FuDevice)

FuDevice *
fu_uefi_boot_dbx_svn_new(FuContext *ctx);
