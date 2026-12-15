/*
 * Copyright 2026 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-test-other-device.h"

/* a scaler from a different vendor that does not recognize the panel */
struct _FuTestOtherDevice {
	FuTestScalerDevice parent_instance;
};

G_DEFINE_TYPE(FuTestOtherDevice, fu_test_other_device, FU_TYPE_TEST_SCALER_DEVICE)

static gboolean
fu_test_other_device_setup(FuDevice *device, GError **error)
{
	g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED, "not my scaler");
	return FALSE;
}

static void
fu_test_other_device_init(FuTestOtherDevice *self)
{
}

static void
fu_test_other_device_class_init(FuTestOtherDeviceClass *klass)
{
	FuDeviceClass *device_class = FU_DEVICE_CLASS(klass);
	device_class->setup = fu_test_other_device_setup;
}
