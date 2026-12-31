/*
 * Copyright 2026 B.O.W
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#define FU_TYPE_BOW_HID_FIRMWARE (fu_bow_hid_firmware_get_type())
G_DECLARE_FINAL_TYPE(FuBowHidFirmware, fu_bow_hid_firmware, FU, BOW_HID_FIRMWARE, FuFirmware)

FuFirmware *
fu_bow_hid_firmware_new(void);
guint16
fu_bow_hid_firmware_get_kb_version(FuBowHidFirmware *self) G_GNUC_NON_NULL(1);
