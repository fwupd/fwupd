/*
 * Copyright 2026 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include <fwupdplugin.h>

#include "fu-context-private.h"
#include "fu-udev-backend.h"
#include "fu-udev-device-private.h"

static void
fu_udev_backend_strsplit_nul_func(void)
{
	const gchar buf[] = "ACTION=add\0DEVPATH=/devices/foo\0SUBSYSTEM=usb\0";
	g_autoptr(GBytes) blob = g_bytes_new_static(buf, sizeof(buf) - 1);
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) values = NULL;

	values = fu_udev_backend_strsplit_nul(blob, &error);
	g_assert_no_error(error);
	g_assert_nonnull(values);
	g_assert_cmpint(values->len, ==, 3);
	g_assert_cmpstr(g_ptr_array_index(values, 0), ==, "ACTION=add");
	g_assert_cmpstr(g_ptr_array_index(values, 1), ==, "DEVPATH=/devices/foo");
	g_assert_cmpstr(g_ptr_array_index(values, 2), ==, "SUBSYSTEM=usb");
}

static void
fu_udev_backend_strsplit_nul_empty_values_func(void)
{
	/* leading, consecutive and trailing NULs do not add empty strings */
	const gchar buf[] = "\0FOO=bar\0\0BAZ=qux\0\0";
	g_autoptr(GBytes) blob = g_bytes_new_static(buf, sizeof(buf) - 1);
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) values = NULL;

	values = fu_udev_backend_strsplit_nul(blob, &error);
	g_assert_no_error(error);
	g_assert_nonnull(values);
	g_assert_cmpint(values->len, ==, 2);
	g_assert_cmpstr(g_ptr_array_index(values, 0), ==, "FOO=bar");
	g_assert_cmpstr(g_ptr_array_index(values, 1), ==, "BAZ=qux");
}

static void
fu_udev_backend_strsplit_nul_unterminated_func(void)
{
	/* trailing data without a NUL terminator means the uevent was truncated */
	const gchar buf[] = "FOO=bar\0BAZ=qux";
	g_autoptr(GBytes) blob = g_bytes_new_static(buf, sizeof(buf) - 1);
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) values = NULL;

	values = fu_udev_backend_strsplit_nul(blob, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA);
	g_assert_null(values);
}

static void
fu_udev_backend_strsplit_nul_no_nul_func(void)
{
	const gchar buf[] = "FOO=bar";
	g_autoptr(GBytes) blob = g_bytes_new_static(buf, sizeof(buf) - 1);
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) values = NULL;

	values = fu_udev_backend_strsplit_nul(blob, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA);
	g_assert_null(values);
}

static void
fu_udev_backend_strsplit_nul_invalid_func(void)
{
	g_autoptr(GBytes) blob = g_bytes_new_static("", 0);
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) values = NULL;

	values = fu_udev_backend_strsplit_nul(blob, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA);
	g_assert_null(values);
}

static void
fu_udev_backend_devname_func(void)
{
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuUdevDevice) device1 = fu_udev_device_new(ctx, NULL);
	g_autoptr(FuUdevDevice) device2 = fu_udev_device_new(ctx, NULL);
	g_autoptr(FuUdevDevice) device3 = fu_udev_device_new(ctx, NULL);

	/* kernel netlink uses a name relative to devfs */
	fu_udev_device_add_property(device1, "DEVNAME", "hidraw1");
	g_assert_cmpstr(fu_udev_device_get_device_file(device1), ==, "/dev/hidraw1");

	/* ...which may include subdirectories */
	fu_udev_device_add_property(device2, "DEVNAME", "bus/usb/001/025");
	g_assert_cmpstr(fu_udev_device_get_device_file(device2), ==, "/dev/bus/usb/001/025");

	/* udev netlink uses an absolute path */
	fu_udev_device_add_property(device3, "DEVNAME", "/dev/hidraw1");
	g_assert_cmpstr(fu_udev_device_get_device_file(device3), ==, "/dev/hidraw1");
}

static void
fu_udev_backend_sysfs_mkdir(FuTemporaryDirectory *tmpdir, const gchar *path)
{
	g_autofree gchar *fn = fu_temporary_directory_build(tmpdir, path, NULL);
	g_assert_cmpint(g_mkdir_with_parents(fn, 0700), ==, 0);
}

static void
fu_udev_backend_sysfs_write(FuTemporaryDirectory *tmpdir, const gchar *path, const gchar *data)
{
	gboolean ret;
	g_autofree gchar *fn = fu_temporary_directory_build(tmpdir, path, NULL);
	g_autoptr(GError) error = NULL;

	ret = g_file_set_contents(fn, data, -1, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
}

static void
fu_udev_backend_sysfs_symlink(FuTemporaryDirectory *tmpdir, const gchar *path, const gchar *target)
{
	gboolean ret;
	g_autofree gchar *fn = fu_temporary_directory_build(tmpdir, path, NULL);
	g_autoptr(GFile) file = g_file_new_for_path(fn);
	g_autoptr(GError) error = NULL;

	ret = g_file_make_symbolic_link(file, target, NULL, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
}

static void
fu_udev_backend_device_child_func(void)
{
	gboolean ret;
	g_autofree gchar *sysfs_hid = NULL;
	g_autofree gchar *sysfs_hidraw = NULL;
	g_autoptr(FuBackend) backend = NULL;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuDevice) child = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(FuUdevDevice) device = NULL;
	g_autoptr(GError) error = NULL;

	/* the hidraw probe looks up quirks */
	fu_context_add_flag(ctx, FU_CONTEXT_FLAG_NO_CACHE);
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	tmpdir = fu_temporary_directory_new("udev-backend-child", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);

	/* HID device with the hidraw node hidden inside a single-directory class path */
	fu_udev_backend_sysfs_mkdir(tmpdir, "0003:17EF:629D.0001");
	fu_udev_backend_sysfs_symlink(tmpdir, "0003:17EF:629D.0001/subsystem", "../class/hid");
	fu_udev_backend_sysfs_write(tmpdir,
				    "0003:17EF:629D.0001/uevent",
				    "DRIVER=hid-generic\n"
				    "HID_ID=0003:000017EF:0000629D\n"
				    "HID_NAME=Lenovo Mouse\n");

	/* attribute group with more than one entry, and no uevent */
	fu_udev_backend_sysfs_mkdir(tmpdir, "0003:17EF:629D.0001/power");
	fu_udev_backend_sysfs_write(tmpdir, "0003:17EF:629D.0001/power/control", "auto\n");
	fu_udev_backend_sysfs_write(tmpdir, "0003:17EF:629D.0001/power/runtime_status", "active\n");

	/* class directory with exactly one device */
	fu_udev_backend_sysfs_mkdir(tmpdir, "0003:17EF:629D.0001/hidraw/hidraw0");
	fu_udev_backend_sysfs_symlink(tmpdir,
				      "0003:17EF:629D.0001/hidraw/hidraw0/subsystem",
				      "../../../class/hidraw");
	fu_udev_backend_sysfs_write(tmpdir,
				    "0003:17EF:629D.0001/hidraw/hidraw0/uevent",
				    "MAJOR=241\n"
				    "MINOR=0\n"
				    "DEVNAME=hidraw0\n");

	/* find the hidraw child of the HID device */
	sysfs_hid = fu_temporary_directory_build(tmpdir, "0003:17EF:629D.0001", NULL);
	sysfs_hidraw =
	    fu_temporary_directory_build(tmpdir, "0003:17EF:629D.0001/hidraw/hidraw0", NULL);
	backend = fu_udev_backend_new(ctx);
	device = fu_udev_device_new(ctx, sysfs_hid);
	child = fu_backend_get_device_child(backend, FU_DEVICE(device), "hidraw", NULL, &error);
	g_assert_no_error(error);
	g_assert_nonnull(child);
	g_assert_true(FU_IS_HIDRAW_DEVICE(child));
	g_assert_cmpstr(fu_udev_device_get_sysfs_path(FU_UDEV_DEVICE(child)), ==, sysfs_hidraw);
	g_assert_cmpstr(fu_udev_device_get_device_file(FU_UDEV_DEVICE(child)), ==, "/dev/hidraw0");
	g_assert_cmpint(fu_device_get_vid(child), ==, 0x17EF);
	g_assert_cmpint(fu_device_get_pid(child), ==, 0x629D);
	g_clear_object(&child);

	/* no child with this subsystem */
	child = fu_backend_get_device_child(backend, FU_DEVICE(device), "usb", NULL, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_FOUND);
	g_assert_null(child);
}

static void
fu_udev_backend_sysfs_write_bytes(FuTemporaryDirectory *tmpdir,
				  const gchar *path,
				  const guint8 *data,
				  gsize datasz)
{
	gboolean ret;
	g_autofree gchar *fn = fu_temporary_directory_build(tmpdir, path, NULL);
	g_autoptr(GError) error = NULL;

	ret = g_file_set_contents(fn, (const gchar *)data, (gssize)datasz, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
}

static void
fu_udev_backend_usb_auth_added_cb(FuBackend *backend, FuDevice *device, gpointer user_data)
{
	guint *usb_added = (guint *)user_data;
	if (FU_IS_USB_DEVICE(device))
		(*usb_added)++;
}

static void
fu_udev_backend_usb_authorized_func(void)
{
	gboolean ret;
	guint usb_added = 0;
	FuDevice *usb_dev;
	/* clang-format off */
	const guint8 descriptors[] = {
	    0x12, 0x01, 0x00, 0x02, 0x00, 0x00, 0x00, 0x40, 0x38, 0x10, 0x38, 0x18,
	    0xb4, 0x01, 0x00, 0x00, 0x00, 0x01,
	    0x09, 0x02, 0x12, 0x00, 0x01, 0x01, 0x00, 0x80, 0x32,
	    0x09, 0x04, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00,
	};
	/* clang-format on */
	const gchar uevent_usb_add[] =
	    "ACTION=add\0DEVPATH=/devices/usb1/1-1\0SUBSYSTEM=usb\0DEVTYPE=usb_device\0"
	    "BUSNUM=001\0DEVNUM=016\0";
	const gchar uevent_intf0_add[] =
	    "ACTION=add\0DEVPATH=/devices/usb1/1-1/1-1:1.0\0SUBSYSTEM=usb\0DEVTYPE=usb_interface\0";
	const gchar uevent_intf1_add[] =
	    "ACTION=add\0DEVPATH=/devices/usb1/1-1/1-1:1.1\0SUBSYSTEM=usb\0DEVTYPE=usb_interface\0";
	const gchar uevent_usb_remove[] =
	    "ACTION=remove\0DEVPATH=/devices/usb1/1-1\0SUBSYSTEM=usb\0DEVTYPE=usb_device\0";
	g_autofree gchar *sysfs_usb = NULL;
	g_autofree gchar *sysfs_hidraw = NULL;
	g_autoptr(FuBackend) backend = NULL;
	g_autoptr(FuContext) ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_QUIRKS);
	g_autoptr(FuDevice) dev_usb = fu_device_new(ctx);
	g_autoptr(FuDevice) dev_hidraw = fu_device_new(ctx);
	g_autoptr(FuDevice) dev_emulated = NULL;
	g_autoptr(FuUdevDevice) donor_emulated = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GBytes) blob_usb_add =
	    g_bytes_new_static(uevent_usb_add, sizeof(uevent_usb_add) - 1);
	g_autoptr(GBytes) blob_intf0_add =
	    g_bytes_new_static(uevent_intf0_add, sizeof(uevent_intf0_add) - 1);
	g_autoptr(GBytes) blob_intf1_add =
	    g_bytes_new_static(uevent_intf1_add, sizeof(uevent_intf1_add) - 1);
	g_autoptr(GBytes) blob_usb_remove =
	    g_bytes_new_static(uevent_usb_remove, sizeof(uevent_usb_remove) - 1);
	g_autoptr(GError) error = NULL;

	tmpdir = fu_temporary_directory_new("udev-backend-usb-auth", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);

	fu_context_set_path(ctx, FU_PATH_KIND_SYSFSDIR, fu_temporary_directory_get_path(tmpdir));
	fu_context_add_udev_subsystem(ctx, "usb", NULL);

	/* build fake sysfs USB device initially unauthorized */
	fu_udev_backend_sysfs_mkdir(tmpdir, "bus/usb/devices");
	fu_udev_backend_sysfs_mkdir(tmpdir, "devices/usb1/1-1/1-1:1.0");
	fu_udev_backend_sysfs_mkdir(tmpdir, "devices/usb1/1-1/1-1:1.1");
	fu_udev_backend_sysfs_symlink(tmpdir, "bus/usb/devices/1-1", "../../../devices/usb1/1-1");
	fu_udev_backend_sysfs_symlink(tmpdir, "devices/usb1/1-1/subsystem", "../../bus/usb");
	fu_udev_backend_sysfs_write(tmpdir,
				    "devices/usb1/1-1/uevent",
				    "DEVTYPE=usb_device\nBUSNUM=001\nDEVNUM=016\n");
	fu_udev_backend_sysfs_write_bytes(tmpdir,
					  "devices/usb1/1-1/descriptors",
					  descriptors,
					  sizeof(descriptors));
	fu_udev_backend_sysfs_write(tmpdir, "devices/usb1/1-1/authorized", "0\n");
	fu_udev_backend_sysfs_symlink(tmpdir,
				      "devices/usb1/1-1/1-1:1.0/subsystem",
				      "../../../bus/usb");
	fu_udev_backend_sysfs_write(tmpdir,
				    "devices/usb1/1-1/1-1:1.0/uevent",
				    "DEVTYPE=usb_interface\n");
	fu_udev_backend_sysfs_symlink(tmpdir,
				      "devices/usb1/1-1/1-1:1.1/subsystem",
				      "../../../bus/usb");
	fu_udev_backend_sysfs_write(tmpdir,
				    "devices/usb1/1-1/1-1:1.1/uevent",
				    "DEVTYPE=usb_interface\n");

	sysfs_usb = fu_temporary_directory_build(tmpdir, "devices/usb1/1-1", NULL);
	sysfs_hidraw =
	    fu_temporary_directory_build(tmpdir, "devices/usb1/1-1/1-1:1.0/hidraw/hidraw0", NULL);
	fu_device_set_backend_id(dev_usb, sysfs_usb);
	fu_device_set_backend_id(dev_hidraw, sysfs_hidraw);

	backend = fu_udev_backend_new(ctx);
	g_signal_connect(backend,
			 "device-added",
			 G_CALLBACK(fu_udev_backend_usb_auth_added_cb),
			 &usb_added);

	/* coldplug defers unauthorized usb_device and caches error while !DONE_COLDPLUG */
	ret = fu_backend_coldplug(backend, progress, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpuint(usb_added, ==, 0);
	g_assert_null(fu_backend_lookup_by_id(backend, sysfs_usb));
	g_assert_true(fu_udev_backend_is_device_unauthorized(FU_UDEV_BACKEND(backend), dev_usb));
	g_assert_true(fu_udev_backend_is_device_unauthorized(FU_UDEV_BACKEND(backend), dev_hidraw));

	/* authorization before DONE_COLDPLUG evicts coldplug_cache and promotes parent once */
	fu_udev_backend_sysfs_write(tmpdir, "devices/usb1/1-1/authorized", "1\n");
	ret = fu_udev_backend_parse_uevent(FU_UDEV_BACKEND(backend),
					   blob_intf0_add,
					   FU_UDEV_BACKEND_EVENT_SOURCE_UDEV,
					   &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpuint(usb_added, ==, 1);
	usb_dev = fu_backend_lookup_by_id(backend, sysfs_usb);
	g_assert_nonnull(usb_dev);
	g_assert_true(FU_IS_USB_DEVICE(usb_dev));
	g_assert_cmpuint(fu_device_get_vid(usb_dev), ==, 0x1038);
	g_assert_cmpuint(fu_device_get_pid(usb_dev), ==, 0x1838);
	g_assert_false(fu_udev_backend_is_device_unauthorized(FU_UDEV_BACKEND(backend), dev_usb));

	/* second usb_interface add does not duplicate the usb_device */
	fu_backend_add_flag(backend, FU_BACKEND_FLAG_DONE_COLDPLUG);
	ret = fu_udev_backend_parse_uevent(FU_UDEV_BACKEND(backend),
					   blob_intf1_add,
					   FU_UDEV_BACKEND_EVENT_SOURCE_UDEV,
					   &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpuint(usb_added, ==, 1);

	/* hotplug add while unauthorized is deferred and unplug clears tracking */
	fu_udev_backend_sysfs_write(tmpdir, "devices/usb1/1-1/authorized", "0\n");
	ret = fu_udev_backend_parse_uevent(FU_UDEV_BACKEND(backend),
					   blob_usb_remove,
					   FU_UDEV_BACKEND_EVENT_SOURCE_UDEV,
					   &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_udev_backend_parse_uevent(FU_UDEV_BACKEND(backend),
					   blob_usb_add,
					   FU_UDEV_BACKEND_EVENT_SOURCE_UDEV,
					   &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpuint(usb_added, ==, 1);
	g_assert_true(fu_udev_backend_is_device_unauthorized(FU_UDEV_BACKEND(backend), dev_usb));
	ret = fu_udev_backend_parse_uevent(FU_UDEV_BACKEND(backend),
					   blob_usb_remove,
					   FU_UDEV_BACKEND_EVENT_SOURCE_UDEV,
					   &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_false(fu_udev_backend_is_device_unauthorized(FU_UDEV_BACKEND(backend), dev_usb));

	/* emulated USB device ignores host sysfs authorized=0 */
	donor_emulated = fu_udev_device_new(ctx, sysfs_usb);
	fu_device_add_flag(FU_DEVICE(donor_emulated), FWUPD_DEVICE_FLAG_EMULATED);
	fu_udev_device_set_subsystem(donor_emulated, "usb");
	fu_udev_device_set_devtype(donor_emulated, "usb_device");
	dev_emulated =
	    fu_backend_create_device_for_donor(backend, FU_DEVICE(donor_emulated), &error);
	g_assert_no_error(error);
	g_assert_nonnull(dev_emulated);
	g_assert_true(FU_IS_USB_DEVICE(dev_emulated));
	g_assert_false(fu_udev_backend_is_device_unauthorized(FU_UDEV_BACKEND(backend), dev_usb));
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/fwupd/udev-backend/strsplit-nul", fu_udev_backend_strsplit_nul_func);
	g_test_add_func("/fwupd/udev-backend/strsplit-nul/empty-values",
			fu_udev_backend_strsplit_nul_empty_values_func);
	g_test_add_func("/fwupd/udev-backend/strsplit-nul/unterminated",
			fu_udev_backend_strsplit_nul_unterminated_func);
	g_test_add_func("/fwupd/udev-backend/strsplit-nul/no-nul",
			fu_udev_backend_strsplit_nul_no_nul_func);
	g_test_add_func("/fwupd/udev-backend/strsplit-nul/invalid",
			fu_udev_backend_strsplit_nul_invalid_func);
	g_test_add_func("/fwupd/udev-backend/devname", fu_udev_backend_devname_func);
	g_test_add_func("/fwupd/udev-backend/device-child", fu_udev_backend_device_child_func);
	g_test_add_func("/fwupd/udev-backend/usb-authorized", fu_udev_backend_usb_authorized_func);
	return g_test_run();
}
