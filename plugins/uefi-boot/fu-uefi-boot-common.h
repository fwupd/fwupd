/*
 * Copyright 2020 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#define FU_UEFI_BOOT_DBX_DEFAULT_REQUIRED_FREE (30 * FU_KB) /* bytes */

const gchar *
fu_uefi_boot_get_efi_arch(void);
gboolean
fu_uefi_boot_x509_signature_matches_certificate(FuEfiX509Signature *sig, FuX509Certificate *crt)
    G_GNUC_NON_NULL(1, 2);
gboolean
fu_uefi_boot_signature_list_validate(FuContext *ctx,
				     FuEfiSignatureList *siglist,
				     FuFirmwareParseFlags flags,
				     GError **error) G_GNUC_NON_NULL(1, 2);
gboolean
fu_uefi_boot_signature_list_validate_filename(FuContext *ctx,
					      FuEfiSignatureList *siglist,
					      const gchar *fn,
					      FuFirmwareParseFlags flags,
					      GError **error) G_GNUC_NON_NULL(1, 2, 3);
