/*
 * Copyright 2026 Ruvim Piholyuk <ruvim.piholyuk@paradetech.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#define FU_TYPE_PARADE_TP_DEVICE (fu_parade_tp_device_get_type())
G_DECLARE_FINAL_TYPE(FuParadeTpDevice, fu_parade_tp_device, FU, PARADE_TP_DEVICE, FuHidrawDevice)
