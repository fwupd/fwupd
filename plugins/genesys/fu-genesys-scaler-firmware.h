/*
 * Copyright 2021 Gaël PORTAY <gael.portay@collabora.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

/* the MTK_RSA_HEADER trailer of an HP MST9U image */
#define FU_GENESYS_SCALER_FIRMWARE_ID_MTK "mtk"

#define FU_TYPE_GENESYS_SCALER_FIRMWARE (fu_genesys_scaler_firmware_get_type())
G_DECLARE_FINAL_TYPE(FuGenesysScalerFirmware,
		     fu_genesys_scaler_firmware,
		     FU,
		     GENESYS_SCALER_FIRMWARE,
		     FuFirmware)

void
fu_genesys_scaler_firmware_xor_mstar(guint8 *buf, gsize bufsz);
