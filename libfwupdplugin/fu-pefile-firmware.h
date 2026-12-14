/*
 * Copyright 2023 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include "fu-firmware.h"
#include "fu-pefile-struct.h"
#include "fu-x509-certificate.h"

G_BEGIN_DECLS

#define FU_TYPE_PEFILE_FIRMWARE (fu_pefile_firmware_get_type())
G_DECLARE_DERIVABLE_TYPE(FuPefileFirmware, fu_pefile_firmware, FU, PEFILE_FIRMWARE, FuFirmware)

struct _FuPefileFirmwareClass {
	FuFirmwareClass parent_class;
};

FuFirmware *
fu_pefile_firmware_new(void);
GPtrArray *
fu_pefile_firmware_get_certificates(FuPefileFirmware *self) G_GNUC_NON_NULL(1);
gboolean
fu_pefile_firmware_get_certificates_complete(FuPefileFirmware *self) G_GNUC_NON_NULL(1);
void
fu_pefile_firmware_set_certificate_type(FuPefileFirmware *self,
					FuPeWinCertificateType certificate_type) G_GNUC_NON_NULL(1);
void
fu_pefile_firmware_add_certificate(FuPefileFirmware *self, FuX509Certificate *crt)
    G_GNUC_NON_NULL(1, 2);

G_END_DECLS
