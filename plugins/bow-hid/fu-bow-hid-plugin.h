/*
 * Copyright 2026 B.O.W
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#define FU_TYPE_BOW_HID_PLUGIN (fu_bow_hid_plugin_get_type())
G_DECLARE_FINAL_TYPE(FuBowHidPlugin, fu_bow_hid_plugin, FU, BOW_HID_PLUGIN, FuPlugin)
