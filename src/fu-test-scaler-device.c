/*
 * Copyright 2026 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-device-private.h"
#include "fu-test-scaler-device.h"

G_DEFINE_TYPE(FuTestScalerDevice, fu_test_scaler_device, FU_TYPE_DRM_DEVICE)

/* talk to the DRM connector using sysfs, and to the panel using the DDC proxy */
gboolean
fu_test_scaler_device_transfer(FuTestScalerDevice *self, GError **error)
{
	FuDevice *proxy;
	guint8 buf[4] = {0xFF};

	proxy = fu_device_get_proxy(FU_DEVICE(self), error);
	if (proxy == NULL)
		return FALSE;
	if (!fu_udev_device_write_sysfs(FU_UDEV_DEVICE(self), "status", "off", 50, error))
		return FALSE;
	if (!fu_udev_device_pread(FU_UDEV_DEVICE(proxy), 0x0, buf, sizeof(buf), error))
		return FALSE;
	g_assert_cmpint(buf[0], ==, 0x0);
	return fu_udev_device_write_sysfs(FU_UDEV_DEVICE(self), "status", "detect", 50, error);
}

static gboolean
fu_test_scaler_device_setup(FuDevice *device, GError **error)
{
	return fu_test_scaler_device_transfer(FU_TEST_SCALER_DEVICE(device), error);
}

static void
fu_test_scaler_device_init(FuTestScalerDevice *self)
{
	fu_device_add_private_flag(FU_DEVICE(self), FU_DEVICE_PRIVATE_FLAG_USE_PROXY_FOR_OPEN);
	fu_device_add_private_flag(FU_DEVICE(self), FU_DEVICE_PRIVATE_FLAG_REFCOUNTED_PROXY);
	fu_device_set_proxy_gtype(FU_DEVICE(self), FU_TYPE_I2C_DEVICE);
}

static void
fu_test_scaler_device_class_init(FuTestScalerDeviceClass *klass)
{
	FuDeviceClass *device_class = FU_DEVICE_CLASS(klass);
	device_class->setup = fu_test_scaler_device_setup;
}
