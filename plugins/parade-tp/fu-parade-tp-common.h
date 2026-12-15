/*
 * Copyright 2026 Ruvim Piholyuk <ruvim.piholyuk@paradetech.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <glib-object.h>

typedef guint8 FuParadeTpFileId;
typedef guint8 FuParadeTpFileHandle;

guint16
fu_parade_tp_pip_crc16(const guint8 *buf, gsize bufsz);
