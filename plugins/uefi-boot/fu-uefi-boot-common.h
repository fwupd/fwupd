/*
 * Copyright 2020 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

const gchar *
fu_uefi_boot_get_efi_arch(void);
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
gboolean
fu_uefi_boot_write_siglist(FuContext *ctx,
			   FuEfiSecureBootSiglistKind kind,
			   FuFirmware *firmware,
			   GError **error) G_GNUC_NON_NULL(1, 3);
