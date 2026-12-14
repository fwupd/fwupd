/*
 * Copyright 2026 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#include "fu-dediprog-struct.h"

#define FU_TYPE_DEDIPROG_DEVICE			(fu_dediprog_device_get_type())
#define FU_DEDIPROG_DEVICE_INHIBIT_FIRMWARE_OLD "firmware-old"

#define FU_DEDIPROG_DEVICE_PAGE_SZ    0x100
#define FU_DEDIPROG_DEVICE_SEGMENT_SZ 0x1000000

G_DECLARE_FINAL_TYPE(FuDediprogDevice, fu_dediprog_device, FU, DEDIPROG_DEVICE, FuUsbDevice)

gboolean
fu_dediprog_device_transceive(FuDediprogDevice *self,
			      const guint8 *outbuf,
			      gsize outbufsz,
			      guint8 *inbuf,
			      gsize inbufsz,
			      GError **error);
gboolean
fu_dediprog_device_set_vcc(FuDediprogDevice *self, FuDediprogVcc vcc, GError **error);
GBytes *
fu_dediprog_device_bulk_read(FuDediprogDevice *self,
			     gsize sz,
			     gboolean addr_4byte,
			     FuProgress *progress,
			     GError **error);
gboolean
fu_dediprog_device_bulk_write(FuDediprogDevice *self,
			      GBytes *blob,
			      gboolean addr_4byte,
			      guint32 page_size,
			      FuProgress *progress,
			      GError **error);
