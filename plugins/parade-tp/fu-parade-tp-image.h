/*
 * Copyright 2026 Ruvim Piholyuk <ruvim.piholyuk@paradetech.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#include "fu-parade-tp-struct.h"

#define FU_PARADE_TP_IMAGE_OPTION_CALIBRATE 0x01

#define FU_TYPE_PARADE_TP_IMAGE (fu_parade_tp_image_get_type())
G_DECLARE_FINAL_TYPE(FuParadeTpImage, fu_parade_tp_image, FU, PARADE_TP_IMAGE, FuFirmware)

FuFirmware *
fu_parade_tp_image_new(void);

guint16
fu_parade_tp_image_get_ttpid(FuParadeTpImage *self);

void
fu_parade_tp_image_set_ttpid(FuParadeTpImage *self, guint16 ttpid);

FuParadeTpImageType
fu_parade_tp_image_get_image_type(FuParadeTpImage *self);

void
fu_parade_tp_image_set_image_type(FuParadeTpImage *self, FuParadeTpImageType image_type);

guint8
fu_parade_tp_image_get_image_options(FuParadeTpImage *self);

void
fu_parade_tp_image_set_image_options(FuParadeTpImage *self, guint8 image_options);
