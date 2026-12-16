/*
 * Copyright 2026 Advanced Micro Devices Inc.
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later OR MIT
 */

#pragma once

#include "fu-firmware.h"
#include "fu-pldm-struct.h"

G_BEGIN_DECLS

#define FU_TYPE_PLDM_IMAGE (fu_pldm_image_get_type())
G_DECLARE_DERIVABLE_TYPE(FuPldmImage, fu_pldm_image, FU, PLDM_IMAGE, FuFirmware)

struct _FuPldmImageClass {
	FuFirmwareClass parent_class;
};

FuFirmware *
fu_pldm_image_new(void) G_GNUC_WARN_UNUSED_RESULT;

FuPldmComponentClassification
fu_pldm_image_get_classification(FuPldmImage *self) G_GNUC_NON_NULL(1);
void
fu_pldm_image_set_classification(FuPldmImage *self, FuPldmComponentClassification classification)
    G_GNUC_NON_NULL(1);

guint32
fu_pldm_image_get_comparison_stamp(FuPldmImage *self) G_GNUC_NON_NULL(1);
void
fu_pldm_image_set_comparison_stamp(FuPldmImage *self, guint32 comparison_stamp) G_GNUC_NON_NULL(1);

FuPldmComponentOptions
fu_pldm_image_get_options(FuPldmImage *self) G_GNUC_NON_NULL(1);
void
fu_pldm_image_set_options(FuPldmImage *self, FuPldmComponentOptions options) G_GNUC_NON_NULL(1);

FuPldmComponentActivationMethod
fu_pldm_image_get_requested_activation_method(FuPldmImage *self) G_GNUC_NON_NULL(1);
void
fu_pldm_image_set_requested_activation_method(
    FuPldmImage *self,
    FuPldmComponentActivationMethod requested_activation_method) G_GNUC_NON_NULL(1);

G_END_DECLS
