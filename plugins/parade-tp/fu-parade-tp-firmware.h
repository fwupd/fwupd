/*
 * Copyright 2026 Ruvim Piholyuk <ruvim.piholyuk@paradetech.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#define FU_TYPE_PARADE_TP_FIRMWARE (fu_parade_tp_firmware_get_type())
G_DECLARE_FINAL_TYPE(FuParadeTpFirmware, fu_parade_tp_firmware, FU, PARADE_TP_FIRMWARE, FuFirmware)

FuFirmware *
fu_parade_tp_firmware_new(void);

guint16
fu_parade_tp_firmware_get_ttpid(FuParadeTpFirmware *self);

gboolean
fu_parade_tp_firmware_get_calibrate(FuParadeTpFirmware *self);
