/*
 * Copyright 2017 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include <fwupdplugin.h>

#include "fu-context-private.h"
#include "fu-udev-device-private.h"

static void
fu_udev_device_func(void)
{
	g_autofree gchar *prop = NULL;
	g_autofree gchar *sysfs_path = g_test_build_filename(G_TEST_DIST, "tests", NULL);
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuUdevDevice) udev_device = fu_udev_device_new(ctx, sysfs_path);
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) attrs = NULL;

	prop = fu_udev_device_read_property(udev_device, "MODALIAS", &error);
	g_assert_no_error(error);
	g_assert_cmpstr(prop, ==, "hdaudio:v10EC0298r00100103a01");

	/* list all the files in the directory */
	attrs = fu_udev_device_list_sysfs(udev_device, &error);
	g_assert_no_error(error);
	g_assert_nonnull(attrs);
	g_assert_cmpint(attrs->len, >, 10);
}

static void
fu_udev_device_usb_interface_func(void)
{
	gboolean ret;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuUdevDevice) udev_device =
	    g_object_new(FU_TYPE_UDEV_DEVICE, "context", ctx, NULL);
	g_autoptr(FuUdevDevice) udev_device2 =
	    g_object_new(FU_TYPE_UDEV_DEVICE, "context", ctx, NULL);
	g_autoptr(GError) error = NULL;

	/* USB interface number is added as a non-visible instance ID */
	fu_udev_device_set_subsystem(udev_device, "usb");
	fu_udev_device_set_devtype(udev_device, "usb_interface");
	fu_udev_device_set_number(udev_device, 2);
	ret = fu_device_probe(FU_DEVICE(udev_device), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_true(fu_device_has_instance_id(FU_DEVICE(udev_device),
						"USB\\NUMBER_0002",
						FU_DEVICE_INSTANCE_FLAG_NONE));
	g_assert_false(fu_device_has_instance_id(FU_DEVICE(udev_device),
						 "USB\\NUMBER_0002",
						 FU_DEVICE_INSTANCE_FLAG_VISIBLE));

	/* not added for the USB device itself */
	fu_udev_device_set_subsystem(udev_device2, "usb");
	fu_udev_device_set_devtype(udev_device2, "usb_device");
	fu_udev_device_set_number(udev_device2, 2);
	ret = fu_device_probe(FU_DEVICE(udev_device2), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_false(fu_device_has_instance_id(FU_DEVICE(udev_device2),
						 "USB\\NUMBER_0002",
						 FU_DEVICE_INSTANCE_FLAG_NONE));
}

int
main(int argc, char **argv)
{
	(void)g_setenv("G_TEST_SRCDIR", SRCDIR, FALSE);
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/fwupd/udev-device", fu_udev_device_func);
	g_test_add_func("/fwupd/udev-device/usb-interface", fu_udev_device_usb_interface_func);
	return g_test_run();
}
