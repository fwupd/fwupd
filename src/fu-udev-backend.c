/*
 * Copyright 2021 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define G_LOG_DOMAIN "FuBackend"

#include "config.h"

#include <fwupdplugin.h>

#include <glib-unix.h>
#include <glib/gstdio.h>
#include <linux/netlink.h>
#include <sys/socket.h>

#include "fu-context-private.h"
#include "fu-device-private.h"
#include "fu-engine-struct.h"
#include "fu-udev-backend.h"
#include "fu-udev-device-private.h"

struct _FuUdevBackend {
	FuBackend parent_instance;
	gint netlink_fd;
	GHashTable *map_paths;		/* of str:None */
	GHashTable *coldplug_cache;	/* of str:FuUdevBackendColdplugCacheItem */
	GHashTable *unauthorized_paths; /* of str:None */
	GPtrArray *dpaux_devices;	/* of FuDpauxDevice */
	GSource *dpaux_devices_rescan_source;
};

typedef struct {
	FuUdevDevice *udev_device;
	GError *error;
} FuUdevBackendColdplugCacheItem;

G_DEFINE_TYPE(FuUdevBackend, fu_udev_backend, FU_TYPE_BACKEND)

#define FU_UDEV_BACKEND_DPAUX_RESCAN_DELAY 5 /* s */

#define FU_UDEV_BACKEND_SOCKET_RCV_SIZE (8 * FU_MB)

static void
fu_udev_backend_coldplug_cache_item_free(FuUdevBackendColdplugCacheItem *item)
{
	if (item->udev_device != NULL)
		g_object_unref(item->udev_device);
	if (item->error)
		g_error_free(item->error);
	g_free(item);
}

static void
fu_udev_backend_coldplug_cache_add_device(FuUdevBackend *self,
					  const gchar *fn,
					  FuUdevDevice *udev_device)
{
	if (!fu_backend_has_flag(FU_BACKEND(self), FU_BACKEND_FLAG_DONE_COLDPLUG)) {
		FuUdevBackendColdplugCacheItem *item = g_new0(FuUdevBackendColdplugCacheItem, 1);
		item->udev_device = g_object_ref(udev_device);
		g_hash_table_insert(self->coldplug_cache, g_strdup(fn), item);
	}
}

static void
fu_udev_backend_coldplug_cache_add_error(FuUdevBackend *self, const gchar *fn, GError *error)
{
	if (!fu_backend_has_flag(FU_BACKEND(self), FU_BACKEND_FLAG_DONE_COLDPLUG)) {
		FuUdevBackendColdplugCacheItem *item = g_new0(FuUdevBackendColdplugCacheItem, 1);
		item->error = g_error_copy(error);
		g_hash_table_insert(self->coldplug_cache, g_strdup(fn), item);
	}
}

static void
fu_udev_backend_rescan_dpaux_device(FuUdevBackend *self, FuDevice *dpaux_device)
{
	FuDevice *device_tmp;
	g_autoptr(FuDeviceLocker) locker = NULL;
	g_autoptr(GError) error_local = NULL;

	/* find the device we enumerated */
	g_debug("looking for %s", fu_device_get_backend_id(dpaux_device));
	device_tmp =
	    fu_backend_lookup_by_id(FU_BACKEND(self), fu_device_get_backend_id(dpaux_device));

	/* open */
	fu_device_probe_invalidate(dpaux_device);
	locker = fu_device_locker_new(dpaux_device, &error_local);
	if (locker == NULL) {
		g_debug("failed to open device %s: %s",
			fu_device_get_backend_id(dpaux_device),
			error_local->message);
		if (device_tmp != NULL)
			fu_backend_device_removed(FU_BACKEND(self), FU_DEVICE(device_tmp));
		return;
	}
	if (device_tmp == NULL) {
		fu_backend_device_added(FU_BACKEND(self), FU_DEVICE(dpaux_device));
		return;
	}
}

static gboolean
fu_udev_backend_rescan_dpaux_devices_cb(gpointer user_data)
{
	FuUdevBackend *self = FU_UDEV_BACKEND(user_data);
	for (guint i = 0; i < self->dpaux_devices->len; i++) {
		FuDevice *dpaux_device = g_ptr_array_index(self->dpaux_devices, i);
		fu_udev_backend_rescan_dpaux_device(self, dpaux_device);
	}
	g_clear_pointer(&self->dpaux_devices_rescan_source, g_source_unref);
	return G_SOURCE_REMOVE;
}

static void
fu_udev_backend_rescan_dpaux_devices(FuUdevBackend *self)
{
	FuContext *ctx = fu_backend_get_context(FU_BACKEND(self));
	if (self->dpaux_devices_rescan_source != NULL) {
		g_source_destroy(self->dpaux_devices_rescan_source);
		g_source_unref(self->dpaux_devices_rescan_source);
	}
	self->dpaux_devices_rescan_source =
	    fu_context_add_timeout_seconds(ctx,
					   FU_UDEV_BACKEND_DPAUX_RESCAN_DELAY,
					   fu_udev_backend_rescan_dpaux_devices_cb,
					   self);
}

static FuUdevDevice *
fu_udev_backend_create_device(FuUdevBackend *self,
			      const gchar *fn,
			      FuDevice *device_target,
			      GError **error);

static void
fu_udev_backend_create_ddc_proxy(FuUdevBackend *self, FuUdevDevice *drm_device)
{
	g_autofree gchar *proxy_sysfs_path = NULL;
	g_autofree gchar *symlink_target = NULL;
	g_autoptr(FuUdevDevice) ddc_proxy = NULL;
	g_autoptr(GError) error_local = NULL;

	symlink_target = fu_udev_device_get_symlink_target(drm_device, "ddc", &error_local);
	if (symlink_target == NULL) {
		g_autofree gchar *path =
		    g_build_filename(fu_udev_device_get_sysfs_path(drm_device), "ddc", NULL);
		g_debug("failed to get symlink target for %s: %s", path, error_local->message);
		return;
	}
	proxy_sysfs_path =
	    g_canonicalize_filename(symlink_target, fu_udev_device_get_sysfs_path(drm_device));

	/* collect the events from the ddc proxy creation on the DRM device */
	ddc_proxy = fu_udev_backend_create_device(self,
						  proxy_sysfs_path,
						  FU_DEVICE(drm_device),
						  &error_local);
	if (ddc_proxy == NULL) {
		g_warning("failed to create DRM DDC device: %s", error_local->message);
		return;
	}
	fu_device_add_private_flag(FU_DEVICE(ddc_proxy), FU_I2C_DEVICE_PRIVATE_FLAG_NO_HWID_GUIDS);
	if (!fu_device_probe(FU_DEVICE(ddc_proxy), &error_local)) {
		if (g_error_matches(error_local, FWUPD_ERROR, FWUPD_ERROR_TIMED_OUT))
			return;
		g_warning("failed to probe DRM DDC device: %s", error_local->message);
		return;
	}
	fu_device_add_private_flag(FU_DEVICE(drm_device), FU_DEVICE_PRIVATE_FLAG_REFCOUNTED_PROXY);
	fu_device_set_proxy_gtype(FU_DEVICE(drm_device), FU_TYPE_I2C_DEVICE);

	/* anything written to the proxy is also stored to the DRM device */
	fu_device_set_proxy(FU_DEVICE(drm_device), FU_DEVICE(ddc_proxy));
}

static GType
fu_udev_backend_get_gtype_for_subsystem_devtype(const gchar *subsystem, const gchar *devtype)
{
	struct {
		const gchar *subsystem;
		const gchar *devtype;
		GType gtype;
	} map[] = {
	    {"mei", NULL, FU_TYPE_MEI_DEVICE},
	    {"drm", NULL, FU_TYPE_DRM_DEVICE},
	    {"usb", "usb_device", FU_TYPE_USB_DEVICE},
	    {"i2c", NULL, FU_TYPE_I2C_DEVICE},
	    {"i2c-dev", NULL, FU_TYPE_I2C_DEVICE},
	    {"drm_dp_aux_dev", NULL, FU_TYPE_DPAUX_DEVICE},
	    {"hidraw", NULL, FU_TYPE_HIDRAW_DEVICE},
	    {"firmware", NULL, FU_TYPE_LINUX_FW_UPLOAD_DEVICE},
	    {"block", "disk", FU_TYPE_BLOCK_DEVICE},
	    {"block", "partition", FU_TYPE_BLOCK_PARTITION},
	    {"serio", NULL, FU_TYPE_SERIO_DEVICE},
	    {"pci", NULL, FU_TYPE_PCI_DEVICE},
	    {"video4linux", NULL, FU_TYPE_V4L_DEVICE},
	};
	for (guint i = 0; i < G_N_ELEMENTS(map); i++) {
		if (g_strcmp0(subsystem, map[i].subsystem) == 0 &&
		    (map[i].devtype == NULL || g_strcmp0(devtype, map[i].devtype) == 0)) {
			return map[i].gtype;
		}
	}
	return FU_TYPE_UDEV_DEVICE;
}

static gboolean
fu_udev_backend_usb_device_is_authorized(const gchar *sysfs_path)
{
	g_autofree gchar *fn = NULL;
	g_autofree gchar *buf = NULL;

	if (sysfs_path == NULL)
		return TRUE;

	fn = g_build_filename(sysfs_path, "authorized", NULL);
	if (!g_file_get_contents(fn, &buf, NULL, NULL))
		return TRUE;
	return g_strcmp0(g_strstrip(buf), "0") != 0;
}

static gboolean
fu_udev_backend_match_unauthorized_path(FuUdevBackend *self, FuDevice *device)
{
	const gchar *backend_id;
	GHashTableIter iter;
	gpointer key;

	if (device == NULL)
		return FALSE;
	backend_id = fu_device_get_backend_id(device);
	if (backend_id == NULL)
		return FALSE;
	if (g_hash_table_contains(self->unauthorized_paths, backend_id))
		return TRUE;
	g_hash_table_iter_init(&iter, self->unauthorized_paths);
	while (g_hash_table_iter_next(&iter, &key, NULL)) {
		const gchar *unauth_path = (const gchar *)key;
		if (g_str_has_prefix(backend_id, unauth_path) &&
		    backend_id[strlen(unauth_path)] == '/')
			return TRUE;
	}
	return FALSE;
}

gboolean
fu_udev_backend_is_device_unauthorized(FuUdevBackend *self, FuDevice *device)
{
	g_return_val_if_fail(FU_IS_UDEV_BACKEND(self), FALSE);
	g_return_val_if_fail(FU_IS_DEVICE(device), FALSE);

	if (g_hash_table_size(self->unauthorized_paths) == 0)
		return FALSE;

	for (FuDevice *cur = device; cur != NULL; cur = fu_device_get_parent_internal(cur)) {
		if (fu_udev_backend_match_unauthorized_path(self, cur))
			return TRUE;
		if (fu_udev_backend_match_unauthorized_path(self,
							    fu_device_get_proxy_internal(cur)))
			return TRUE;
	}
	return FALSE;
}

static FuDevice *
fu_udev_backend_create_device_for_donor(FuBackend *backend, FuDevice *donor, GError **error)
{
	FuUdevBackend *self = FU_UDEV_BACKEND(backend);
	FuContext *ctx = fu_backend_get_context(FU_BACKEND(self));
	g_autoptr(FuDevice) device = NULL;
	GType gtype;

	/* ignore zram and loop block devices -- of which there are dozens on systems with snap */
	if (g_strcmp0(fu_udev_device_get_subsystem(FU_UDEV_DEVICE(donor)), "block") == 0) {
		g_autofree gchar *basename =
		    g_path_get_basename(fu_udev_device_get_sysfs_path(FU_UDEV_DEVICE(donor)));
		if (g_str_has_prefix(basename, "zram") || g_str_has_prefix(basename, "loop")) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "ignoring uninteresting %s block device",
				    basename);
			return NULL;
		}
	}

	/* create actual device with correct GType */
	gtype = fu_udev_backend_get_gtype_for_subsystem_devtype(
	    fu_udev_device_get_subsystem(FU_UDEV_DEVICE(donor)),
	    fu_udev_device_get_devtype(FU_UDEV_DEVICE(donor)));
	if (gtype == FU_TYPE_USB_DEVICE && !fu_device_has_flag(donor, FWUPD_DEVICE_FLAG_EMULATED)) {
		const gchar *sysfs_path = fu_udev_device_get_sysfs_path(FU_UDEV_DEVICE(donor));
		if (sysfs_path != NULL && !fu_udev_backend_usb_device_is_authorized(sysfs_path)) {
			g_info("deferring unauthorized USB device %s", sysfs_path);
			g_hash_table_add(self->unauthorized_paths, g_strdup(sysfs_path));
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "USB device %s is not authorized",
				    sysfs_path);
			return NULL;
		}
	}
	if (gtype == FU_TYPE_UDEV_DEVICE) {
		device = g_object_ref(donor);
	} else {
		device = fu_device_incorporate_from_donor(gtype, donor, error);
		if (device == NULL)
			return NULL;
		fu_device_set_backend(device, backend);
		if (!fu_device_probe(device, error)) {
			g_prefix_error_literal(error, "failed to probe: ");
			return NULL;
		}
	}

	/* these are used without a subclass */
	if (g_strcmp0(fu_udev_device_get_subsystem(FU_UDEV_DEVICE(device)), "msr") == 0)
		fu_udev_device_add_open_flag(FU_UDEV_DEVICE(device), FU_IO_CHANNEL_OPEN_FLAG_READ);

	/* the DRM device has a i2c device that is used for communicating with the scaler */
	if (gtype == FU_TYPE_DRM_DEVICE)
		fu_udev_backend_create_ddc_proxy(self, FU_UDEV_DEVICE(device));

	/* notify plugins using fu_plugin_add_udev_subsystem() */
	if (fu_udev_device_get_subsystem(FU_UDEV_DEVICE(device)) != NULL) {
		g_autoptr(GPtrArray) possible_plugins = NULL;
		g_autofree gchar *subsystem =
		    fu_udev_device_get_subsystem_devtype(FU_UDEV_DEVICE(device));

		possible_plugins =
		    fu_context_get_plugin_names_for_udev_subsystem(ctx, subsystem, NULL);
		if (possible_plugins != NULL) {
			for (guint i = 0; i < possible_plugins->len; i++) {
				const gchar *plugin_name = g_ptr_array_index(possible_plugins, i);
				fu_device_add_possible_plugin(device, plugin_name);
			}
		}
	}

	/* set in fu-self-test */
	if (g_getenv("FWUPD_SELF_TEST") != NULL)
		fu_device_add_private_flag(device, FU_DEVICE_PRIVATE_FLAG_IS_FAKE);
	return g_steal_pointer(&device);
}

static FuUdevDevice *
fu_udev_backend_create_device(FuUdevBackend *self,
			      const gchar *fn,
			      FuDevice *device_target,
			      GError **error)
{
	FuContext *ctx = fu_backend_get_context(FU_BACKEND(self));
	g_autoptr(FuDevice) device = NULL;
	g_autoptr(FuUdevDevice) device_donor = NULL;
	g_autoptr(GError) error_local = NULL;

	/* query the cache to avoid scanning parent devices multiple times */
	if (!fu_backend_has_flag(FU_BACKEND(self), FU_BACKEND_FLAG_DONE_COLDPLUG)) {
		FuUdevBackendColdplugCacheItem *item =
		    g_hash_table_lookup(self->coldplug_cache, fn);
		if (item != NULL) {
			if (item->udev_device == NULL) {
				if (error != NULL)
					*error = g_error_copy(item->error);
				return NULL;
			}
			if (device_target != NULL)
				fu_device_set_target(FU_DEVICE(item->udev_device), device_target);
			return g_object_ref(item->udev_device);
		}
	}

	/* use a donor device to probe for the subsystem and devtype */
	device_donor = fu_udev_device_new(ctx, fn);
	if (device_target != NULL) {
		fu_device_incorporate_flag(FU_DEVICE(device_donor),
					   device_target,
					   FWUPD_DEVICE_FLAG_EMULATED);
		fu_device_incorporate_flag(FU_DEVICE(device_donor),
					   device_target,
					   FWUPD_DEVICE_FLAG_EMULATION_TAG);
		fu_device_set_target(FU_DEVICE(device_donor), device_target);
	}
	if (!fu_device_probe(FU_DEVICE(device_donor), &error_local)) {
		fu_udev_backend_coldplug_cache_add_error(self, fn, error_local);
		g_propagate_prefixed_error(error,
					   g_steal_pointer(&error_local),
					   "failed to probe donor: ");
		return NULL;
	}
	device = fu_udev_backend_create_device_for_donor(FU_BACKEND(self),
							 FU_DEVICE(device_donor),
							 &error_local);
	if (device == NULL) {
		fu_udev_backend_coldplug_cache_add_error(self, fn, error_local);
		g_propagate_error(error, g_steal_pointer(&error_local));
		return NULL;
	}
	fu_udev_backend_coldplug_cache_add_device(self, fn, FU_UDEV_DEVICE(device));
	return FU_UDEV_DEVICE(g_steal_pointer(&device));
}

static void
fu_udev_backend_device_add_from_device(FuUdevBackend *self, FuUdevDevice *device)
{
	/* DP AUX devices are *weird* and can only read the DPCD when a DRM device is attached */
	if (g_strcmp0(fu_udev_device_get_subsystem(device), "drm_dp_aux_dev") == 0) {
		/* add and rescan, regardless of if we can open it */
		g_ptr_array_add(self->dpaux_devices, g_object_ref(device));
		fu_udev_backend_rescan_dpaux_devices(self);

		/* open -- this might seem redundant, but it means the device is added at daemon
		 * coldplug rather than a few seconds later */
		if (!fu_backend_has_flag(FU_BACKEND(self), FU_BACKEND_FLAG_DONE_COLDPLUG)) {
			g_autoptr(FuDeviceLocker) locker = NULL;
			g_autoptr(GError) error_local = NULL;

			locker = fu_device_locker_new(FU_DEVICE(device), &error_local);
			if (locker == NULL) {
				g_debug("failed to open device %s: %s",
					fu_device_get_backend_id(FU_DEVICE(device)),
					error_local->message);
				return;
			}
			fu_backend_device_added(FU_BACKEND(self), FU_DEVICE(device));
		}
		return;
	}

	/* success */
	fu_backend_device_added(FU_BACKEND(self), FU_DEVICE(device));
}

static void
fu_udev_backend_remove_device(FuUdevBackend *self, const gchar *sysfs_path)
{
	FuDevice *device_tmp;

	/* find the device we enumerated */
	device_tmp = fu_backend_lookup_by_id(FU_BACKEND(self), sysfs_path);
	if (device_tmp != NULL) {
		g_debug("UDEV %s removed", sysfs_path);

		/* rescan all the DP AUX devices if it or any DRM device disappears */
		if (g_ptr_array_remove(self->dpaux_devices, device_tmp) ||
		    g_strcmp0(fu_udev_device_get_subsystem(FU_UDEV_DEVICE(device_tmp)), "drm") ==
			0) {
			fu_udev_backend_rescan_dpaux_devices(self);
		}
		fu_backend_device_removed(FU_BACKEND(self), device_tmp);
	}
}

static gint
fu_udev_backend_device_number_sort_cb(gconstpointer a, gconstpointer b)
{
	FuUdevDevice *device1 = *((FuUdevDevice **)a);
	FuUdevDevice *device2 = *((FuUdevDevice **)b);
	if (fu_udev_device_get_number(device1) < fu_udev_device_get_number(device2))
		return -1;
	if (fu_udev_device_get_number(device1) > fu_udev_device_get_number(device2))
		return 1;
	return 0;
}

static void
fu_udev_backend_coldplug_subsystem(FuUdevBackend *self, const gchar *fn)
{
	const gchar *basename;
	g_autoptr(GDir) dir = NULL;
	g_autoptr(GError) error_dir = NULL;
	g_autoptr(GPtrArray) devices =
	    g_ptr_array_new_with_free_func((GDestroyNotify)g_object_unref);

	dir = g_dir_open(fn, 0, &error_dir);
	if (dir == NULL) {
		if (!g_error_matches(error_dir, G_FILE_ERROR, G_FILE_ERROR_NOENT))
			g_debug("ignoring: %s", error_dir->message);
		return;
	}
	while ((basename = g_dir_read_name(dir)) != NULL) {
		g_autofree gchar *fn_full = g_build_filename(fn, basename, NULL);
		g_autofree gchar *fn_real = NULL;
		g_autoptr(GError) error_local = NULL;
		g_autoptr(FuUdevDevice) device = NULL;

		if (!g_file_test(fn_full, G_FILE_TEST_IS_DIR))
			continue;
		fn_real = fu_path_make_absolute(fn_full, &error_local);
		if (fn_real == NULL) {
			g_warning("failed to get symlink target for %s: %s",
				  fn_full,
				  error_local->message);
			continue;
		}
		if (g_hash_table_contains(self->map_paths, fn_real)) {
			g_debug("skipping duplicate %s", fn_real);
			continue;
		}
		device = fu_udev_backend_create_device(self, fn_real, NULL, &error_local);
		if (device == NULL) {
			if (g_error_matches(error_local, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED))
				continue;
			g_warning("failed to create device from %s: %s",
				  fn_real,
				  error_local->message);
			continue;
		}
		g_hash_table_add(self->map_paths, g_steal_pointer(&fn_real));
		g_ptr_array_add(devices, g_steal_pointer(&device));
	}

	/* sort by device order (so video0 comes before video9) and add as a device */
	g_ptr_array_sort(devices, fu_udev_backend_device_number_sort_cb);
	for (guint i = 0; i < devices->len; i++) {
		FuUdevDevice *device = g_ptr_array_index(devices, i);
		fu_udev_backend_device_add_from_device(self, device);
	}
}

static gboolean
fu_udev_backend_devnode_wait_cb(FuDevice *device, gpointer user_data, GError **error)
{
	const gchar *dev_file = fu_udev_device_get_device_file(FU_UDEV_DEVICE(device));

	/* if the device has no associated /dev/ node (e.g. pure sysfs), we skip it */
	if (dev_file != NULL && !g_file_test(dev_file, G_FILE_TEST_EXISTS)) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_FOUND,
			    "device node %s does not exist",
			    dev_file);
		return FALSE;
	}

	/* success */
	return TRUE;
}

GPtrArray *
fu_udev_backend_strsplit_nul(GBytes *blob, GError **error)
{
	gsize bufsz = 0;
	gsize offset_last = 0;
	const gchar *buf = g_bytes_get_data(blob, &bufsz);
	g_autoptr(GPtrArray) values = g_ptr_array_new_with_free_func(g_free);

	if (bufsz == 0) {
		g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA, "empty uevent");
		return NULL;
	}
	if (buf[bufsz - 1] != '\0') {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "uevent not NUL terminated");
		return NULL;
	}
	for (gsize i = 0; i < bufsz; i++) {
		if (buf[i] == '\0') {
			if (i > offset_last) {
				g_ptr_array_add(values,
						g_strndup(buf + offset_last, i - offset_last));
			}
			offset_last = i + 1;
		}
	}
	return g_steal_pointer(&values);
}

static gboolean
fu_udev_backend_promote_usb_device(FuUdevBackend *self,
				   const gchar *sysfs_path,
				   FuUdevBackendEventSource source,
				   GError **error)
{
	g_autoptr(FuUdevDevice) device_actual = NULL;

	/* already added */
	if (fu_backend_lookup_by_id(FU_BACKEND(self), sysfs_path) != NULL) {
		g_hash_table_remove(self->unauthorized_paths, sysfs_path);
		return TRUE;
	}

	/* still unauthorized */
	if (!fu_udev_backend_usb_device_is_authorized(sysfs_path))
		return TRUE;

	g_hash_table_remove(self->unauthorized_paths, sysfs_path);
	g_hash_table_remove(self->coldplug_cache, sysfs_path);

	device_actual = fu_udev_backend_create_device(self, sysfs_path, NULL, error);
	if (device_actual == NULL)
		return FALSE;
	if (!FU_IS_USB_DEVICE(device_actual))
		return TRUE;
	if (source == FU_UDEV_BACKEND_EVENT_SOURCE_KERNEL) {
		if (!fu_device_retry_full(FU_DEVICE(device_actual),
					  fu_udev_backend_devnode_wait_cb,
					  200, /* retries */
					  10,  /* ms */
					  NULL,
					  error))
			return FALSE;
	}
	g_info("adding newly authorized USB device %s", sysfs_path);
	fu_udev_backend_device_add_from_device(self, device_actual);
	return TRUE;
}

gboolean
fu_udev_backend_parse_uevent(FuUdevBackend *self,
			     GBytes *blob,
			     FuUdevBackendEventSource source,
			     GError **error)
{
	FuContext *ctx;
	FuUdevAction action = FU_UDEV_ACTION_UNKNOWN;
	const gchar *sysfsdir;
	g_autoptr(GPtrArray) kvstrs = NULL;
	g_autoptr(FuUdevDevice) device_donor = NULL;

	g_return_val_if_fail(FU_IS_UDEV_BACKEND(self), FALSE);
	g_return_val_if_fail(blob != NULL, FALSE);
	g_return_val_if_fail(error == NULL || *error == NULL, FALSE);

	ctx = fu_backend_get_context(FU_BACKEND(self));
	device_donor = fu_udev_device_new(ctx, NULL);

	/* find sysfs */
	sysfsdir = fu_context_get_path(ctx, FU_PATH_KIND_SYSFSDIR, error);
	if (sysfsdir == NULL)
		return FALSE;

	/* split into lines */
	kvstrs = fu_udev_backend_strsplit_nul(blob, error);
	if (kvstrs == NULL)
		return FALSE;
	for (guint i = 0; i < kvstrs->len; i++) {
		const gchar *kvstr = g_ptr_array_index(kvstrs, i);
		g_auto(GStrv) kv = NULL;

		/* when parsing the kernel blob we get a first line of action@devpath */
		if (source == FU_UDEV_BACKEND_EVENT_SOURCE_KERNEL && i == 0) {
			g_auto(GStrv) split = g_strsplit(kvstr, "@", 2);
			if (g_strv_length(split) != 2) {
				g_set_error_literal(error,
						    FWUPD_ERROR,
						    FWUPD_ERROR_INVALID_DATA,
						    "invalid uevent format");
				return FALSE;
			}
			kv = g_new0(gchar *, 3);
			kv[0] = g_strdup("DEVPATH");
			kv[1] = g_strdup(split[1]);
		} else {
			kv = g_strsplit(kvstr, "=", 2);
			if (g_strv_length(kv) != 2)
				continue;
		}
		if (g_strcmp0(kv[0], "ACTION") == 0) {
			action = fu_udev_action_from_string(kv[1]);
			if (action == FU_UDEV_ACTION_UNKNOWN) {
				g_set_error(error,
					    FWUPD_ERROR,
					    FWUPD_ERROR_INVALID_DATA,
					    "unknown action %s",
					    kv[1]);
				return FALSE;
			}
		} else if (g_strcmp0(kv[0], "DEVPATH") == 0) {
			g_autofree gchar *sysfspath = g_build_filename(sysfsdir, kv[1], NULL);
			fu_device_set_backend_id(FU_DEVICE(device_donor), sysfspath);
		} else if (g_strcmp0(kv[0], "SUBSYSTEM") == 0 && device_donor != NULL) {
			fu_udev_device_set_subsystem(device_donor, kv[1]);
		} else if (g_strcmp0(kv[0], "DEVTYPE") == 0 && device_donor != NULL) {
			fu_udev_device_set_devtype(device_donor, kv[1]);
		} else {
			fu_udev_device_add_property(device_donor, kv[0], kv[1]);
		}
	}

	/* we do not care about these */
	if (action == FU_UDEV_ACTION_UNKNOWN || action == FU_UDEV_ACTION_BIND ||
	    action == FU_UDEV_ACTION_UNBIND)
		return TRUE;

	/* sanity check */
	if (fu_device_get_backend_id(FU_DEVICE(device_donor)) == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_FOUND,
				    "no backend device to change");
		return FALSE;
	}

	/* ignore unwatched subsystem */
	if (fu_udev_device_get_subsystem(device_donor) != NULL) {
		const gchar *subsystem = fu_udev_device_get_subsystem(device_donor);
		if (!fu_context_has_udev_subsystem(ctx, subsystem)) {
			g_autofree gchar *str = fu_device_get_id_display(FU_DEVICE(device_donor));
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_FOUND,
				    "unwatched subsystem %s",
				    subsystem);
			return FALSE;
		}
	}

	/* something changed */
	if (action == FU_UDEV_ACTION_CHANGE) {
		const gchar *backend_id = fu_device_get_backend_id(FU_DEVICE(device_donor));
		const gchar *subsystem = fu_udev_device_get_subsystem(device_donor);
		FuDevice *device_tmp = fu_backend_lookup_by_id(FU_BACKEND(self), backend_id);
		if (device_tmp == NULL)
			return TRUE;
		if (g_strcmp0(subsystem, "drm") == 0)
			fu_udev_backend_rescan_dpaux_devices(self);
		fu_backend_device_changed(FU_BACKEND(self), FU_DEVICE(device_tmp));
		return TRUE;
	}

	/* something got removed */
	if (action == FU_UDEV_ACTION_REMOVE) {
		const gchar *backend_id = fu_device_get_backend_id(FU_DEVICE(device_donor));
		g_hash_table_remove(self->unauthorized_paths, backend_id);
		fu_udev_backend_remove_device(self, backend_id);
		return TRUE;
	}

	/* now create the actual device from the donor */
	if (action == FU_UDEV_ACTION_ADD) {
		const gchar *backend_id = fu_device_get_backend_id(FU_DEVICE(device_donor));
		const gchar *subsystem = fu_udev_device_get_subsystem(device_donor);
		const gchar *devtype = fu_udev_device_get_devtype(device_donor);
		g_autoptr(FuUdevDevice) device_actual = NULL;

		if (g_strcmp0(subsystem, "usb") == 0 && g_strcmp0(devtype, "usb_device") == 0) {
			if (!fu_udev_backend_usb_device_is_authorized(backend_id)) {
				g_info("deferring unauthorized USB device %s", backend_id);
				g_hash_table_add(self->unauthorized_paths, g_strdup(backend_id));
				return TRUE;
			}
			g_hash_table_remove(self->unauthorized_paths, backend_id);
		} else if (g_strcmp0(subsystem, "usb") == 0 &&
			   g_strcmp0(devtype, "usb_interface") == 0) {
			/* usb_authorize_device() configures interfaces without a usb_device add */
			g_autofree gchar *parent_sysfs = g_path_get_dirname(backend_id);
			if (g_hash_table_contains(self->unauthorized_paths, parent_sysfs)) {
				g_autoptr(GError) error_parent = NULL;
				if (!fu_udev_backend_promote_usb_device(self,
									parent_sysfs,
									source,
									&error_parent)) {
					g_debug("failed to promote authorized USB device %s: %s",
						parent_sysfs,
						error_parent->message);
				}
			}
		}

		device_actual =
		    FU_UDEV_DEVICE(fu_udev_backend_create_device_for_donor(FU_BACKEND(self),
									   FU_DEVICE(device_donor),
									   error));
		if (device_actual == NULL)
			return FALSE;
		if (source == FU_UDEV_BACKEND_EVENT_SOURCE_KERNEL) {
			if (!fu_device_retry_full(FU_DEVICE(device_actual),
						  fu_udev_backend_devnode_wait_cb,
						  200, /* retries */
						  10,  /* ms */
						  NULL,
						  error))
				return FALSE;
		}
		fu_udev_backend_device_add_from_device(self, device_actual);
		return TRUE;
	}

	/* success */
	return TRUE;
}

/* if enabled, systemd takes the kernel event, runs the udev rules (which might
 * rename devices) and then re-broadcasts on the udev netlink socket */
static gboolean
fu_udev_backend_netlink_parse_blob(FuUdevBackend *self, GBytes *blob, GError **error)
{
#ifdef HAVE_UDEV_HOTPLUG
	g_autoptr(FuStructUdevMonitorNetlinkHeader) st_hdr = NULL;
	g_autoptr(GBytes) blob_payload = NULL;

	/* parse the buffer */
	st_hdr = fu_struct_udev_monitor_netlink_header_parse_bytes(blob, 0x0, error);
	if (st_hdr == NULL)
		return FALSE;
	blob_payload =
	    fu_bytes_new_offset(blob,
				fu_struct_udev_monitor_netlink_header_get_properties_off(st_hdr),
				fu_struct_udev_monitor_netlink_header_get_properties_len(st_hdr),
				error);
	if (blob_payload == NULL)
		return FALSE;
	return fu_udev_backend_parse_uevent(self,
					    blob_payload,
					    FU_UDEV_BACKEND_EVENT_SOURCE_UDEV,
					    error);
#else
	return fu_udev_backend_parse_uevent(self, blob, FU_UDEV_BACKEND_EVENT_SOURCE_KERNEL, error);
#endif
}

static gboolean
fu_udev_backend_netlink_cb(gint fd, GIOCondition condition, gpointer user_data)
{
	FuUdevBackend *self = FU_UDEV_BACKEND(user_data);
	gssize len;
	guint8 buf[10240] = {0x0};
	struct sockaddr_nl sender_addr = {0};
	socklen_t sender_len = sizeof(sender_addr);
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GError) error_local = NULL;

	/* receive message with sender information */
	len = recvfrom(fd,
		       buf,
		       sizeof(buf),
		       MSG_DONTWAIT,
		       (struct sockaddr *)&sender_addr,
		       &sender_len);
	if (len < 0) {
		if (errno != EAGAIN)
			g_warning("netlink recvfrom failed: %s", fwupd_strerror(errno));
		return TRUE;
	}

	/* only accept messages from kernel (pid 0) to prevent spoofing attacks */
	if (sender_addr.nl_groups == FU_UDEV_MONITOR_NETLINK_GROUP_KERNEL &&
	    sender_addr.nl_pid != 0) {
		g_warning("rejecting netlink message from non-kernel sender (pid %u)",
			  sender_addr.nl_pid);
		return TRUE;
	}

	/* verify address family is correct */
	if (sender_addr.nl_family != AF_NETLINK) {
		g_warning("rejecting non-netlink message");
		return TRUE;
	}

	blob = g_bytes_new(buf, len);
	if (!fu_udev_backend_netlink_parse_blob(self, blob, &error_local)) {
		if (g_error_matches(error_local, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED) ||
		    g_error_matches(error_local, FWUPD_ERROR, FWUPD_ERROR_NOT_FOUND)) {
			g_debug("ignoring netlink message: %s", error_local->message);
			return TRUE;
		}
		g_warning("ignoring netlink message: %s", error_local->message);
		return TRUE;
	}
	return TRUE;
}

static gboolean
fu_udev_backend_netlink_setup(FuUdevBackend *self, GError **error)
{
	FuContext *ctx = fu_backend_get_context(FU_BACKEND(self));
	int rcvbuf = FU_UDEV_BACKEND_SOCKET_RCV_SIZE;
	struct sockaddr_nl nls = {
	    .nl_family = AF_NETLINK,
	    .nl_pid = getpid(),
#ifdef HAVE_UDEV_HOTPLUG
	    .nl_groups = FU_UDEV_MONITOR_NETLINK_GROUP_UDEV,
#else
	    .nl_groups = FU_UDEV_MONITOR_NETLINK_GROUP_KERNEL,
#endif
	};
	g_autoptr(GSource) source = NULL;

	/* minijail -p prevents access */
	if (nls.nl_pid <= 2) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INTERNAL,
				    "failed to get PID, perhaps sandboxed?");
		return FALSE;
	}

	self->netlink_fd = socket(AF_NETLINK, SOCK_RAW, NETLINK_KOBJECT_UEVENT);
	if (self->netlink_fd < 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "failed to connect to netlink: %s",
			    fwupd_strerror(errno));
		return FALSE;
	}
	if (setsockopt(self->netlink_fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf)) < 0)
		g_warning("failed to set SO_RCVBUF: %s", fwupd_strerror(errno));
	if (bind(self->netlink_fd, (void *)&nls, sizeof(nls))) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "bind to udev socket failed: %s",
			    fwupd_strerror(errno));
		return FALSE;
	}
	source = g_unix_fd_source_new(self->netlink_fd, G_IO_IN);
	g_source_set_static_name(source, "netlink");
	g_source_set_callback(source, (GSourceFunc)fu_udev_backend_netlink_cb, self, NULL);
	g_source_set_can_recurse(source, TRUE);
	g_source_attach(source, fu_context_get_main_context(ctx));

	/* success */
	return TRUE;
}

static gboolean
fu_udev_backend_coldplug(FuBackend *backend, FuProgress *progress, GError **error)
{
	FuContext *ctx = fu_backend_get_context(backend);
	FuUdevBackend *self = FU_UDEV_BACKEND(backend);
	const gchar *sysfsdir;
	g_autoptr(GPtrArray) udev_subsystems = fu_context_get_udev_subsystems(ctx);

	sysfsdir = fu_context_get_path(ctx, FU_PATH_KIND_SYSFSDIR, error);
	if (sysfsdir == NULL)
		return FALSE;

	/* get all devices of class */
	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_set_steps(progress, udev_subsystems->len);
	for (guint i = 0; i < udev_subsystems->len; i++) {
		const gchar *subsystem = g_ptr_array_index(udev_subsystems, i);
		g_autofree gchar *class_fn = NULL;
		g_autofree gchar *bus_fn = NULL;

		/* we only care about subsystems, not subsystem:devtype matches */
		if (g_strstr_len(subsystem, -1, ":") != NULL) {
			fu_progress_step_done(progress);
			continue;
		}

		class_fn = g_build_filename(sysfsdir, "class", subsystem, NULL);
		if (g_file_test(class_fn, G_FILE_TEST_EXISTS)) {
			fu_udev_backend_coldplug_subsystem(self, class_fn);
			fu_progress_step_done(progress);
			continue;
		}
		bus_fn = g_build_filename(sysfsdir, "bus", subsystem, "devices", NULL);
		if (g_file_test(bus_fn, G_FILE_TEST_EXISTS)) {
			fu_udev_backend_coldplug_subsystem(self, bus_fn);
			fu_progress_step_done(progress);
			continue;
		}
		fu_progress_step_done(progress);
	}

	/* success */
	return TRUE;
}

static gboolean
fu_udev_backend_setup(FuBackend *backend,
		      FuBackendSetupFlags flags,
		      FuProgress *progress,
		      GError **error)
{
	FuUdevBackend *self = FU_UDEV_BACKEND(backend);

	/* set up hotplug events */
	if (flags & FU_BACKEND_SETUP_FLAG_USE_HOTPLUG) {
		if (!fu_udev_backend_netlink_setup(self, error)) {
			g_prefix_error_literal(error, "failed to set up netlink: ");
			return FALSE;
		}
	}

	/* success */
	return TRUE;
}

static FuDevice *
fu_udev_backend_get_device_parent(FuBackend *backend,
				  FuDevice *device,
				  const gchar *subsystem,
				  GError **error)
{
	FuUdevBackend *self = FU_UDEV_BACKEND(backend);
	g_autofree gchar *sysfs_path = NULL;
	g_autoptr(FuUdevDevice) device_new = NULL;

	/* emulated */
	if (fu_device_has_flag(device, FWUPD_DEVICE_FLAG_EMULATED)) {
		GType gtype = FU_TYPE_UDEV_DEVICE;
		g_autofree gchar *physical_id = NULL;
		if (subsystem != NULL) {
			g_auto(GStrv) split = g_strsplit(subsystem, ":", 2);
			gtype = fu_udev_backend_get_gtype_for_subsystem_devtype(split[0], split[1]);
			physical_id =
			    g_strconcat(fu_udev_device_get_sysfs_path(FU_UDEV_DEVICE(device)),
					"-parent:",
					subsystem,
					NULL);
		} else {
			physical_id =
			    g_strconcat(fu_udev_device_get_sysfs_path(FU_UDEV_DEVICE(device)),
					"-parent",
					NULL);
		}
		device_new = g_object_new(gtype,
					  "context",
					  fu_backend_get_context(backend),
					  "physical-id",
					  physical_id,
					  NULL);
		fu_device_add_flag(FU_DEVICE(device_new), FWUPD_DEVICE_FLAG_EMULATED);
		return FU_DEVICE(g_steal_pointer(&device_new));
	}

	sysfs_path = g_strdup(fu_udev_device_get_sysfs_path(FU_UDEV_DEVICE(device)));
	if (sysfs_path == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INTERNAL,
				    "sysfs path undefined");
		return NULL;
	}

	if (!g_file_test(sysfs_path, G_FILE_TEST_EXISTS)) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "sysfs path '%s' doesn't exist, perhaps a transient device.",
			    sysfs_path);
		return NULL;
	}

	/* lets just walk up the directories */
	while (1) {
		g_autofree gchar *dirname = NULL;
		g_autoptr(GError) error_local = NULL;

		/* done? */
		dirname = g_path_get_dirname(sysfs_path);
		if (g_strcmp0(dirname, ".") == 0 || g_strcmp0(dirname, "/") == 0)
			break;

		/* check has matching subsystem and devtype */
		device_new = fu_udev_backend_create_device(self, dirname, NULL, &error_local);
		if (device_new != NULL) {
			if (fu_udev_device_match_subsystem(device_new, subsystem)) {
				if (subsystem != NULL) {
					g_auto(GStrv) split = g_strsplit(subsystem, ":", 2);
					fu_udev_device_set_subsystem(device_new, split[0]);
				}
				return FU_DEVICE(g_steal_pointer(&device_new));
			}
		} else {
			if (!g_error_matches(error_local, FWUPD_ERROR, FWUPD_ERROR_NOT_FOUND) &&
			    !g_error_matches(error_local, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED))
				g_warning("failed to create device: %s", error_local->message);
		}

		/* just swap, and go deeper */
		g_free(sysfs_path);
		sysfs_path = g_steal_pointer(&dirname);
	}

	/* failed */
	g_set_error(error,
		    FWUPD_ERROR,
		    FWUPD_ERROR_NOT_FOUND,
		    "no parent with subsystem %s",
		    subsystem);
	return NULL;
}

static gboolean
fu_udev_backend_device_match_filter(FuUdevDevice *self, const gchar *filter)
{
	if (filter == FU_DEVICE_FILTER_NONE)
		return TRUE;
	return fu_device_has_instance_id(FU_DEVICE(self), filter, FU_DEVICE_INSTANCE_FLAG_NONE);
}

static gchar *
fu_udev_backend_descend_single_path(const gchar *path)
{
	const gchar *fn1;
	g_autoptr(GDir) dir = NULL;

	dir = g_dir_open(path, 0, NULL);
	if (dir == NULL)
		return NULL;
	fn1 = g_dir_read_name(dir);
	if (fn1 == NULL)
		return NULL;
	if (g_dir_read_name(dir) != NULL)
		return NULL;
	return g_build_filename(path, fn1, NULL);
}

static FuDevice *
fu_udev_backend_get_device_child(FuBackend *backend,
				 FuDevice *device,
				 const gchar *subsystem,
				 const gchar *filter,
				 GError **error)
{
	FuUdevBackend *self = FU_UDEV_BACKEND(backend);
	const gchar *basename;
	const gchar *sysfs_path;
	g_autoptr(GDir) dir = NULL;

	sysfs_path = fu_udev_device_get_sysfs_path(FU_UDEV_DEVICE(device));
	if (sysfs_path == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INTERNAL,
				    "sysfs path undefined");
		return NULL;
	}
	if (!g_file_test(sysfs_path, G_FILE_TEST_EXISTS)) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "sysfs path '%s' doesn't exist, perhaps a transient device.",
			    sysfs_path);
		return NULL;
	}
	dir = g_dir_open(sysfs_path, 0, error);
	if (dir == NULL) {
		fwupd_error_convert(error);
		return NULL;
	}
	while ((basename = g_dir_read_name(dir)) != NULL) {
		g_autofree gchar *sysfs_child = NULL;
		g_autofree gchar *sysfs_single = NULL;
		g_autofree gchar *sysfs_uevent = NULL;
		g_autoptr(FuUdevDevice) device_new = NULL;
		g_autoptr(GError) error_local = NULL;

		/* children are not always prefixed by the parent, e.g. 0003:093A:2862.0001 */
		sysfs_child = g_build_filename(sysfs_path, basename, NULL);
		if (g_file_test(sysfs_child, G_FILE_TEST_IS_SYMLINK))
			continue;
		if (!g_file_test(sysfs_child, G_FILE_TEST_IS_DIR))
			continue;

		/* descend single-directory paths such as power and hidraw */
		sysfs_single = fu_udev_backend_descend_single_path(sysfs_child);
		if (sysfs_single != NULL && !g_file_test(sysfs_single, G_FILE_TEST_IS_SYMLINK))
			g_set_str(&sysfs_child, sysfs_single);

		/* ignore anything that isn't a sysfs device*/
		sysfs_uevent = g_build_filename(sysfs_child, "uevent", NULL);
		if (!g_file_test(sysfs_uevent, G_FILE_TEST_EXISTS))
			continue;

		/* check has matching subsystem and devtype */
		g_debug("potential child: %s", sysfs_child);
		device_new = fu_udev_backend_create_device(self, sysfs_child, NULL, &error_local);
		if (device_new != NULL) {
			if (fu_udev_backend_device_match_filter(device_new, filter) &&
			    fu_udev_device_match_subsystem(device_new, subsystem)) {
				if (subsystem != NULL) {
					g_auto(GStrv) split = g_strsplit(subsystem, ":", 2);
					fu_udev_device_set_subsystem(device_new, split[0]);
				}
				return FU_DEVICE(g_steal_pointer(&device_new));
			}
		} else {
			if (!g_error_matches(error_local, FWUPD_ERROR, FWUPD_ERROR_NOT_FOUND) &&
			    !g_error_matches(error_local, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED))
				g_warning("failed to create device: %s", error_local->message);
		}
	}

	/* failed */
	g_set_error(error,
		    FWUPD_ERROR,
		    FWUPD_ERROR_NOT_FOUND,
		    "no child with subsystem %s",
		    subsystem);
	return NULL;
}

static FuDevice *
fu_udev_backend_create_device_impl(FuBackend *backend, const gchar *backend_id, GError **error)
{
	FuUdevBackend *self = FU_UDEV_BACKEND(backend);
	return FU_DEVICE(fu_udev_backend_create_device(self, backend_id, NULL, error));
}

static void
fu_udev_backend_finalize(GObject *object)
{
	FuUdevBackend *self = FU_UDEV_BACKEND(object);
	if (self->dpaux_devices_rescan_source != NULL) {
		g_source_destroy(self->dpaux_devices_rescan_source);
		g_source_unref(self->dpaux_devices_rescan_source);
	}
	if (self->netlink_fd > 0)
		g_close(self->netlink_fd, NULL);
	g_hash_table_unref(self->map_paths);
	g_hash_table_unref(self->coldplug_cache);
	g_hash_table_unref(self->unauthorized_paths);
	g_ptr_array_unref(self->dpaux_devices);
	G_OBJECT_CLASS(fu_udev_backend_parent_class)->finalize(object);
}

static void
fu_udev_backend_notify_flags_cb(FuBackend *backend, GParamSpec *pspec, FuUdevBackend *self)
{
	if (fu_backend_has_flag(backend, FU_BACKEND_FLAG_DONE_COLDPLUG))
		g_hash_table_remove_all(self->coldplug_cache);
}

static void
fu_udev_backend_init(FuUdevBackend *self)
{
	g_signal_connect(FU_BACKEND(self),
			 "notify::flags",
			 G_CALLBACK(fu_udev_backend_notify_flags_cb),
			 self);
	self->map_paths = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	self->unauthorized_paths = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	self->coldplug_cache =
	    g_hash_table_new_full(g_str_hash,
				  g_str_equal,
				  g_free,
				  (GDestroyNotify)fu_udev_backend_coldplug_cache_item_free);
	self->dpaux_devices = g_ptr_array_new_with_free_func((GDestroyNotify)g_object_unref);
}

static void
fu_udev_backend_class_init(FuUdevBackendClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS(klass);
	FuBackendClass *backend_class = FU_BACKEND_CLASS(klass);
	object_class->finalize = fu_udev_backend_finalize;
	backend_class->coldplug = fu_udev_backend_coldplug;
	backend_class->setup = fu_udev_backend_setup;
	backend_class->get_device_parent = fu_udev_backend_get_device_parent;
	backend_class->get_device_child = fu_udev_backend_get_device_child;
	backend_class->create_device = fu_udev_backend_create_device_impl;
	backend_class->create_device_for_donor = fu_udev_backend_create_device_for_donor;
}

FuBackend *
fu_udev_backend_new(FuContext *ctx)
{
	return FU_BACKEND(g_object_new(FU_TYPE_UDEV_BACKEND,
				       "name",
				       "udev",
				       "context",
				       ctx,
				       "device-gtype",
				       FU_TYPE_UDEV_DEVICE,
				       NULL));
}
