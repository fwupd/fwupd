/*
 * Copyright 2026 B.O.W
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#define FU_TYPE_BOW_HID_IMAGE (fu_bow_hid_image_get_type())
G_DECLARE_FINAL_TYPE(FuBowHidImage, fu_bow_hid_image, FU, BOW_HID_IMAGE, FuFirmware)

FuBowHidImage *
fu_bow_hid_image_new(void);
guint32
fu_bow_hid_image_get_offset(FuBowHidImage *self) G_GNUC_NON_NULL(1);
guint32
fu_bow_hid_image_get_plain_len(FuBowHidImage *self) G_GNUC_NON_NULL(1);
guint32
fu_bow_hid_image_get_stored_len(FuBowHidImage *self) G_GNUC_NON_NULL(1);
void
fu_bow_hid_image_set_offset(FuBowHidImage *self, guint32 offset) G_GNUC_NON_NULL(1);
void
fu_bow_hid_image_set_plain_len(FuBowHidImage *self, guint32 plain_len) G_GNUC_NON_NULL(1);
void
fu_bow_hid_image_set_stored_len(FuBowHidImage *self, guint32 stored_len) G_GNUC_NON_NULL(1);
