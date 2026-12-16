/*
 * Copyright 2026 Advanced Micro Devices Inc.
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later OR MIT
 */

#pragma once

#include "fu-firmware.h"

G_BEGIN_DECLS

#define FU_TYPE_PLDM_FIRMWARE (fu_pldm_firmware_get_type())
G_DECLARE_DERIVABLE_TYPE(FuPldmFirmware, fu_pldm_firmware, FU, PLDM_FIRMWARE, FuFirmware)

struct _FuPldmFirmwareClass {
	FuFirmwareClass parent_class;
};

FuFirmware *
fu_pldm_firmware_new(void) G_GNUC_WARN_UNUSED_RESULT;

guint8
fu_pldm_firmware_get_format_revision(FuPldmFirmware *self) G_GNUC_NON_NULL(1);
void
fu_pldm_firmware_set_format_revision(FuPldmFirmware *self, guint8 format_revision)
    G_GNUC_NON_NULL(1);

G_END_DECLS
