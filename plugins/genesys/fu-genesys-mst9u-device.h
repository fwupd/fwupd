/*
 * Copyright 2026 Michal Formanek <michformanek@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include "fu-genesys-scaler-device.h"

#define FU_TYPE_GENESYS_MST9U_DEVICE (fu_genesys_mst9u_device_get_type())
G_DECLARE_FINAL_TYPE(FuGenesysMst9uDevice,
		     fu_genesys_mst9u_device,
		     FU,
		     GENESYS_MST9U_DEVICE,
		     FuGenesysScalerDevice)

FuGenesysMst9uDevice *
fu_genesys_mst9u_device_new(FuDevice *proxy);
guint
fu_genesys_mst9u_device_write_bank(guint32 version_a, guint32 version_b);
gint
fu_genesys_mst9u_device_running_bank(guint32 version_a,
				     guint32 version_b,
				     guint32 running,
				     gboolean same_image);
