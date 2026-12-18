/*
 * Copyright 2026 Ruvim Piholyuk <ruvim.piholyuk@paradetech.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-parade-tp-common.h"

#define FU_PARADE_TP_CRC16_POLY 0x1021
#define FU_PARADE_TP_CRC16_SEED 0xFFFF

guint16
fu_parade_tp_pip_crc16(const guint8 *buf, gsize bufsz)
{
	guint16 crc = FU_PARADE_TP_CRC16_SEED;

	for (gsize i = 0; i < bufsz; i++) {
		crc ^= (guint16)buf[i] << 8;
		for (guint j = 0; j < 8; j++) {
			if (crc & 0x8000)
				crc = (guint16)((crc << 1) ^ FU_PARADE_TP_CRC16_POLY);
			else
				crc = (guint16)(crc << 1);
		}
	}
	return crc;
}
