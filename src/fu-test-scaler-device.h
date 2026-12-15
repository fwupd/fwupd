/*
 * Copyright 2026 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#define FU_TYPE_TEST_SCALER_DEVICE (fu_test_scaler_device_get_type())
G_DECLARE_DERIVABLE_TYPE(FuTestScalerDevice,
			 fu_test_scaler_device,
			 FU,
			 TEST_SCALER_DEVICE,
			 FuDrmDevice)

struct _FuTestScalerDeviceClass {
	FuDrmDeviceClass parent_class;
};

gboolean
fu_test_scaler_device_transfer(FuTestScalerDevice *self, GError **error) G_GNUC_WARN_UNUSED_RESULT
    G_GNUC_NON_NULL(1);
