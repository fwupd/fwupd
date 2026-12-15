/*
 * Copyright 2026 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include <fwupdplugin.h>

#include "fu-context-private.h"
#include "fu-device-event-private.h"
#include "fu-device-private.h"
#include "fu-plugin-private.h"
#include "fu-test-other-device.h"
#include "fu-test-scaler-device.h"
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
fu_udev_backend_device_added_cb(FuPlugin *plugin, FuDevice *device, gpointer user_data)
{
	FuDevice **dev = (FuDevice **)user_data;
	g_set_object(dev, device);
}

static FuDevice *
fu_udev_backend_run_plugin(FuContext *ctx, FuDevice *device, GType gtype, GError **error)
{
	g_autoptr(FuDevice) device_new = NULL;
	g_autoptr(FuPlugin) plugin = fu_plugin_new(ctx);
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);

	fu_plugin_add_device_gtype(plugin, gtype);
	g_signal_connect(plugin,
			 "device-added",
			 G_CALLBACK(fu_udev_backend_device_added_cb),
			 &device_new);
	if (!fu_plugin_runner_backend_device_added(plugin, device, progress, error))
		return NULL;
	return g_steal_pointer(&device_new);
}

/* returns the index of the first matching event after @idx, or G_MAXUINT */
static guint
fu_udev_backend_find_event(GPtrArray *events, const gchar *id, guint idx)
{
	g_autoptr(FuDeviceEvent) event = fu_device_event_new(id);

	for (guint i = idx + 1; i < events->len; i++) {
		FuDeviceEvent *event_tmp = g_ptr_array_index(events, i);
		if (g_strcmp0(fu_device_event_get_id(event_tmp), fu_device_event_get_id(event)) ==
		    0)
			return i;
	}
	return G_MAXUINT;
}

static void
fu_udev_backend_ddc_proxy_func(void)
{
	gboolean ret;
	guint idx = 0;
	FuDevice *device_emulated;
	const gchar *event_ids[] = {
	    "GetSymlinkTarget:Attr=ddc",
	    "WriteAttr:Attr=status,Data=off",
	    "Pread:Port=0x0,Length=0x4",
	    "WriteAttr:Attr=status,Data=detect",
	};
	const gchar *path_drm = "sys/card9999/card9999-DP-1";
	const gchar *path_i2c = "sys/card9999/card9999-DP-1/i2c-9999";
	const gchar *path_dev = "sys/card9999/card9999-DP-1/i2c-9999/i2c-dev/i2c-9999";
	g_autofree gchar *sysfs_dev = NULL;
	g_autofree gchar *sysfs_drm = NULL;
	g_autoptr(FuBackend) backend = NULL;
	g_autoptr(FuBackend) backend_emulated = NULL;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuContext) ctx_emulated = fu_context_new();
	g_autoptr(FuDevice) connector = NULL;
	g_autoptr(FuDevice) i2c_dev = NULL;
	g_autoptr(FuDevice) other = NULL;
	g_autoptr(FuDevice) scaler = NULL;
	g_autoptr(FuDevice) scaler_emulated = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(FwupdJsonArray) json_devices = fwupd_json_array_new();
	g_autoptr(FwupdJsonArray) json_devices_phase = fwupd_json_array_new();
	g_autoptr(FwupdJsonArray) json_events_phase = NULL;
	g_autoptr(FwupdJsonArray) json_events_setup = NULL;
	g_autoptr(FwupdJsonObject) json_device = fwupd_json_object_new();
	g_autoptr(FwupdJsonObject) json_phase = fwupd_json_object_new();
	g_autoptr(FwupdJsonObject) json_setup = fwupd_json_object_new();
	g_autoptr(FwupdJsonObject) json_update = fwupd_json_object_new();
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) devices_emulated = NULL;
	struct {
		const gchar *path;
		const gchar *subsystem;
		const gchar *uevent;
	} nodes[] = {
	    {path_drm, "../../class/drm", "DEVTYPE=drm_connector\n"},
	    {path_i2c, "../../../bus/i2c", "DEVNAME=zero\n"}, /* reads as zeros */
	    {path_dev, "../../../../../class/i2c-dev", "DEVNAME=zero\n"},
	};

	if (!g_file_test("/dev/zero", G_FILE_TEST_EXISTS)) {
		g_test_skip("no /dev/zero");
		return;
	}

	fu_context_add_flag(ctx, FU_CONTEXT_FLAG_NO_CACHE);
	fu_context_add_flag(ctx, FU_CONTEXT_FLAG_SAVE_EVENTS);
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* DRM connector, with the I2C bus and the I2C device node as children */
	tmpdir = fu_temporary_directory_new("udev-backend-ddc", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);
	for (guint i = 0; i < G_N_ELEMENTS(nodes); i++) {
		g_autofree gchar *fn_name = g_build_filename(nodes[i].path, "name", NULL);
		g_autofree gchar *fn_subsystem = g_build_filename(nodes[i].path, "subsystem", NULL);
		g_autofree gchar *fn_uevent = g_build_filename(nodes[i].path, "uevent", NULL);
		fu_udev_backend_sysfs_mkdir(tmpdir, nodes[i].path);
		fu_udev_backend_sysfs_symlink(tmpdir, fn_subsystem, nodes[i].subsystem);
		fu_udev_backend_sysfs_write(tmpdir, fn_uevent, nodes[i].uevent);
		fu_udev_backend_sysfs_write(tmpdir, fn_name, "AUX USBC3\n");
	}
	fu_udev_backend_sysfs_write(tmpdir, "sys/card9999/card9999-DP-1/status", "disconnected\n");
	fu_udev_backend_sysfs_symlink(tmpdir, "sys/card9999/card9999-DP-1/ddc", "i2c-9999");

	/* enumerate the connector */
	sysfs_drm = fu_temporary_directory_build(tmpdir, path_drm, NULL);
	sysfs_dev = fu_temporary_directory_build(tmpdir, path_dev, NULL);
	backend = fu_udev_backend_new(ctx);
	connector = fu_backend_create_device(backend, sysfs_drm, &error);
	g_assert_no_error(error);
	g_assert_nonnull(connector);
	g_assert_true(FU_IS_DRM_DEVICE(connector));

	/* several plugins can look at the connector, but only one matches */
	other = fu_udev_backend_run_plugin(ctx, connector, FU_TYPE_TEST_OTHER_DEVICE, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
	g_assert_null(other);
	g_clear_error(&error);
	scaler = fu_udev_backend_run_plugin(ctx, connector, FU_TYPE_TEST_SCALER_DEVICE, &error);
	g_assert_no_error(error);
	g_assert_nonnull(scaler);
	other = fu_udev_backend_run_plugin(ctx, connector, FU_TYPE_TEST_OTHER_DEVICE, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
	g_assert_null(other);
	g_clear_error(&error);

	/* the I2C device node has the same bus as a parent, but must not affect the proxy */
	i2c_dev = fu_backend_create_device(backend, sysfs_dev, &error);
	g_assert_no_error(error);
	g_assert_nonnull(i2c_dev);
	g_assert_true(FU_IS_I2C_DEVICE(i2c_dev));

	/* events from the connector and the proxy are both recorded, in order */
	for (guint i = 0; i < G_N_ELEMENTS(event_ids); i++) {
		g_debug("looking for %s", event_ids[i]);
		idx = fu_udev_backend_find_event(fu_device_get_events(scaler), event_ids[i], idx);
		g_assert_cmpint(idx, !=, G_MAXUINT);
	}

	/* save the setup phase */
	fu_device_export(scaler, json_device, FWUPD_CODEC_FLAG_NONE);
	json_events_setup = fwupd_json_object_get_array(json_device, "Events", &error);
	g_assert_no_error(error);
	g_assert_nonnull(json_events_setup);
	g_assert_cmpint(fwupd_json_array_get_size(json_events_setup),
			==,
			fu_device_get_events(scaler)->len);
	fwupd_json_array_add_object(json_devices, json_device);
	fwupd_json_object_add_array(json_setup, "UsbDevices", json_devices);

	/* the next phase only contains the new events */
	{
		g_autoptr(FuDeviceLocker) locker = fu_device_locker_new(scaler, &error);
		g_assert_no_error(error);
		g_assert_nonnull(locker);
		fu_device_clear_events(scaler);
		ret = fu_test_scaler_device_transfer(FU_TEST_SCALER_DEVICE(scaler), &error);
		g_assert_no_error(error);
		g_assert_true(ret);
	}
	fu_device_export(scaler, json_phase, FWUPD_CODEC_FLAG_NONE);
	json_events_phase = fwupd_json_object_get_array(json_phase, "Events", &error);
	g_assert_no_error(error);
	g_assert_nonnull(json_events_phase);
	g_assert_cmpint(fwupd_json_array_get_size(json_events_phase), ==, 3);

	/* replay the setup phase */
	fu_context_add_flag(ctx_emulated, FU_CONTEXT_FLAG_NO_CACHE);
	fu_progress_reset(progress);
	ret = fu_context_load(ctx_emulated, progress, FU_CONTEXT_LOAD_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	backend_emulated = fu_udev_backend_new(ctx_emulated);
	ret = fwupd_codec_from_json(FWUPD_CODEC(backend_emulated), json_setup, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	devices_emulated = fu_backend_get_devices(backend_emulated);
	g_assert_cmpint(devices_emulated->len, ==, 1);
	device_emulated = g_ptr_array_index(devices_emulated, 0);
	g_assert_true(FU_IS_DRM_DEVICE(device_emulated));
	scaler_emulated = fu_udev_backend_run_plugin(ctx_emulated,
						     device_emulated,
						     FU_TYPE_TEST_SCALER_DEVICE,
						     &error);
	g_assert_no_error(error);
	g_assert_nonnull(scaler_emulated);
	g_assert_true(fu_device_has_flag(scaler_emulated, FWUPD_DEVICE_FLAG_EMULATED));

	/* replay the next phase, incorporating the changed device like the engine does */
	fwupd_json_array_add_object(json_devices_phase, json_phase);
	fwupd_json_object_add_array(json_update, "UsbDevices", json_devices_phase);
	ret = fwupd_codec_from_json(FWUPD_CODEC(backend_emulated), json_update, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	fu_device_incorporate(scaler_emulated, device_emulated, FU_DEVICE_INCORPORATE_FLAG_ALL);
	g_assert_cmpint(fu_device_get_events(scaler_emulated)->len, ==, 3);
	ret = fu_test_scaler_device_transfer(FU_TEST_SCALER_DEVICE(scaler_emulated), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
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
	g_test_add_func("/fwupd/udev-backend/ddc-proxy", fu_udev_backend_ddc_proxy_func);
	return g_test_run();
}
