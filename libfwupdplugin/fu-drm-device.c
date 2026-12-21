/*
 * Copyright 2023 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define G_LOG_DOMAIN "FuDrmDevice"

#include "config.h"

#ifdef HAVE_LIBDRM
#include <xf86drmMode.h>
#endif

#include "fu-bytes.h"
#include "fu-common-struct.h"
#include "fu-drm-device-private.h"

/**
 * FuDrmDevice
 *
 * A DRM device.
 *
 * See also: #FuUdevDevice
 */

/* timeout in ms for writing the connector status, as the kernel may reprobe the connector */
#define FU_DRM_DEVICE_CONNECTOR_STATUS_TIMEOUT 5000

/* the display server has to notice and turn off the output */
#define FU_DRM_DEVICE_DPMS_OFF_RETRY	100
#define FU_DRM_DEVICE_DPMS_OFF_INTERVAL 100 /* ms */

typedef struct {
	gchar *connector_id;
	gboolean enabled;
	FuDisplayState display_state;
	FuEdid *edid;
	guint32 crtc_x;
	guint32 crtc_y;
	guint32 crtc_width;
	guint32 crtc_height;
} FuDrmDevicePrivate;

G_DEFINE_TYPE_WITH_PRIVATE(FuDrmDevice, fu_drm_device, FU_TYPE_UDEV_DEVICE)

#define GET_PRIVATE(o) (fu_drm_device_get_instance_private(o))

#ifdef HAVE_LIBDRM
G_DEFINE_AUTOPTR_CLEANUP_FUNC(drmModeCrtc, drmModeFreeCrtc)
G_DEFINE_AUTOPTR_CLEANUP_FUNC(drmModeRes, drmModeFreeResources)
#endif

static void
fu_drm_device_to_string(FuDevice *device, guint idt, GString *str)
{
	FuDrmDevice *self = FU_DRM_DEVICE(device);
	FuDrmDevicePrivate *priv = GET_PRIVATE(self);
	fwupd_codec_string_append(str, idt, "ConnectorId", priv->connector_id);
	fwupd_codec_string_append_bool(str, idt, "Enabled", priv->enabled);
	fwupd_codec_string_append_int(str, idt, "CrctX", priv->crtc_x);
	fwupd_codec_string_append_int(str, idt, "CrctY", priv->crtc_y);
	fwupd_codec_string_append_int(str, idt, "CrctWidth", priv->crtc_width);
	fwupd_codec_string_append_int(str, idt, "CrctHeight", priv->crtc_height);
	fwupd_codec_string_append(str,
				  idt,
				  "State",
				  fu_display_state_to_string(priv->display_state));
	if (priv->edid != NULL) {
		g_autofree gchar *xml = fu_firmware_to_string(FU_FIRMWARE(priv->edid));
		fwupd_codec_string_append(str, idt, "Edid", xml);
	}
}

/**
 * fu_drm_device_get_state:
 * @self: a #FuDrmDevice
 *
 * Gets the current status of the DRM device.
 *
 * Returns: a #FuDisplayState, e.g. %FU_DISPLAY_STATE_CONNECTED
 **/
FuDisplayState
fu_drm_device_get_state(FuDrmDevice *self)
{
	FuDrmDevicePrivate *priv = GET_PRIVATE(self);
	g_return_val_if_fail(FU_IS_DRM_DEVICE(self), FU_DISPLAY_STATE_UNKNOWN);
	return priv->display_state;
}

/**
 * fu_drm_device_get_enabled:
 * @self: a #FuDrmDevice
 *
 * Gets if the DRM device is currently enabled.
 *
 * Returns: %TRUE if enabled, %FALSE otherwise
 **/
gboolean
fu_drm_device_get_enabled(FuDrmDevice *self)
{
	FuDrmDevicePrivate *priv = GET_PRIVATE(self);
	g_return_val_if_fail(FU_IS_DRM_DEVICE(self), FALSE);
	return priv->enabled;
}

/**
 * fu_drm_device_get_connector_id:
 * @self: a #FuDrmDevice
 *
 * Gets the DRM device connector ID.
 *
 * Returns: a string, or %NULL if not found
 **/
const gchar *
fu_drm_device_get_connector_id(FuDrmDevice *self)
{
	FuDrmDevicePrivate *priv = GET_PRIVATE(self);
	g_return_val_if_fail(FU_IS_DRM_DEVICE(self), NULL);
	return priv->connector_id;
}

/**
 * fu_drm_device_get_crtc_x:
 * @self: a #FuDrmDevice
 *
 * Gets the X position of the preferred CRTC of the DRM device.
 *
 * Returns: pixels
 **/
guint32
fu_drm_device_get_crtc_x(FuDrmDevice *self)
{
	FuDrmDevicePrivate *priv = GET_PRIVATE(self);
	g_return_val_if_fail(FU_IS_DRM_DEVICE(self), 0);
	return priv->crtc_x;
}

/**
 * fu_drm_device_get_crtc_y:
 * @self: a #FuDrmDevice
 *
 * Gets the Y position of the preferred CRTC of the DRM device.
 *
 * Returns: pixels
 **/
guint32
fu_drm_device_get_crtc_y(FuDrmDevice *self)
{
	FuDrmDevicePrivate *priv = GET_PRIVATE(self);
	g_return_val_if_fail(FU_IS_DRM_DEVICE(self), 0);
	return priv->crtc_y;
}

/**
 * fu_drm_device_get_crtc_width:
 * @self: a #FuDrmDevice
 *
 * Gets the width of the preferred CRTC of the DRM device.
 *
 * Returns: pixels
 **/
guint32
fu_drm_device_get_crtc_width(FuDrmDevice *self)
{
	FuDrmDevicePrivate *priv = GET_PRIVATE(self);
	g_return_val_if_fail(FU_IS_DRM_DEVICE(self), 0);
	return priv->crtc_width;
}

/**
 * fu_drm_device_get_crtc_height:
 * @self: a #FuDrmDevice
 *
 * Gets the height of the preferred CRTC of the DRM device.
 *
 * Returns: pixels
 **/
guint32
fu_drm_device_get_crtc_height(FuDrmDevice *self)
{
	FuDrmDevicePrivate *priv = GET_PRIVATE(self);
	g_return_val_if_fail(FU_IS_DRM_DEVICE(self), 0);
	return priv->crtc_height;
}

/**
 * fu_drm_device_get_edid:
 * @self: a #FuDrmDevice
 *
 * Returns the cached EDID from the DRM device.
 *
 * Returns: (transfer none): a #FuEdid, or %NULL
 **/
FuEdid *
fu_drm_device_get_edid(FuDrmDevice *self)
{
	FuDrmDevicePrivate *priv = GET_PRIVATE(self);
	g_return_val_if_fail(FU_IS_DRM_DEVICE(self), NULL);
	return priv->edid;
}

/**
 * fu_drm_device_set_edid:
 * @self: a #FuDrmDevice
 * @edid: a #FuEdid, or %NULL
 *
 * Sets the cached EDID onto the DRM device.
 **/
void
fu_drm_device_set_edid(FuDrmDevice *self, FuEdid *edid)
{
	FuDrmDevicePrivate *priv = GET_PRIVATE(self);
	g_return_if_fail(FU_IS_DRM_DEVICE(self));
	g_set_object(&priv->edid, edid);
}

static gboolean
fu_drm_device_dpms_is_off_cb(FuDevice *device, gpointer user_data, GError **error)
{
	g_autofree gchar *dpms = NULL;

	dpms = fu_udev_device_read_sysfs(FU_UDEV_DEVICE(device),
					 "dpms",
					 FU_UDEV_DEVICE_ATTR_READ_TIMEOUT_DEFAULT,
					 error);
	if (dpms == NULL)
		return FALSE;
	if (g_strcmp0(dpms, "Off") != 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_BUSY,
			    "display output is still %s",
			    dpms);
		return FALSE;
	}
	return TRUE;
}

/**
 * fu_drm_device_set_connector_status:
 * @self: a #FuDrmDevice
 * @status: a #FuDrmConnectorStatus, e.g. %FU_DRM_CONNECTOR_STATUS_OFF
 * @error: (nullable): optional return location for an error
 *
 * Forces the DRM connector status, overriding what the hardware reports.
 *
 * Using %FU_DRM_CONNECTOR_STATUS_OFF pretends the panel has been unplugged so that whatever is
 * using the display stops the output, and this function then waits for the output to be off.
 * Use %FU_DRM_CONNECTOR_STATUS_DETECT to go back to using the real connector state, which also
 * turns the output back on.
 *
 * NOTE: the daemon has to be able to write to the connector in `/sys/devices`.
 *
 * Returns: %TRUE for success
 **/
gboolean
fu_drm_device_set_connector_status(FuDrmDevice *self, FuDrmConnectorStatus status, GError **error)
{
	const gchar *status_str = fu_drm_connector_status_to_string(status);

	g_return_val_if_fail(FU_IS_DRM_DEVICE(self), FALSE);
	g_return_val_if_fail(error == NULL || *error == NULL, FALSE);

	if (status_str == NULL) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "invalid connector status 0x%x",
			    (guint)status);
		return FALSE;
	}
	if (!fu_udev_device_write_sysfs(FU_UDEV_DEVICE(self),
					"status",
					status_str,
					FU_DRM_DEVICE_CONNECTOR_STATUS_TIMEOUT,
					error)) {
		g_prefix_error(error, "failed to set connector status to %s: ", status_str);
		return FALSE;
	}
	if (status == FU_DRM_CONNECTOR_STATUS_OFF) {
		return fu_device_retry_full(FU_DEVICE(self),
					    fu_drm_device_dpms_is_off_cb,
					    FU_DRM_DEVICE_DPMS_OFF_RETRY,
					    FU_DRM_DEVICE_DPMS_OFF_INTERVAL,
					    NULL,
					    error);
	}
	return TRUE;
}

static gboolean
fu_drm_device_probe(FuDevice *device, GError **error)
{
	g_autoptr(FuDevice) parent = NULL;
	FuDrmDevice *self = FU_DRM_DEVICE(device);
	FuDrmDevicePrivate *priv = GET_PRIVATE(self);
	const gchar *sysfs_path = fu_udev_device_get_sysfs_path(FU_UDEV_DEVICE(device));
	g_autofree gchar *attr_enabled = NULL;
	g_autofree gchar *attr_status = NULL;
	g_autofree gchar *attr_connector_id = NULL;
	g_autofree gchar *physical_id = g_path_get_basename(sysfs_path);

	/* check if "card" is in the sysfs_path string */
	if (g_strstr_len(sysfs_path, -1, "card") == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "not a DRM card device");
		return FALSE;
	}

	/* basic properties */
	attr_enabled = fu_udev_device_read_sysfs(FU_UDEV_DEVICE(self),
						 "enabled",
						 FU_UDEV_DEVICE_ATTR_READ_TIMEOUT_DEFAULT,
						 NULL);
	priv->enabled = g_strcmp0(attr_enabled, "enabled") == 0;
	attr_status = fu_udev_device_read_sysfs(FU_UDEV_DEVICE(self),
						"status",
						FU_UDEV_DEVICE_ATTR_READ_TIMEOUT_DEFAULT,
						NULL);
	if (attr_status != NULL)
		priv->display_state = fu_display_state_from_string(attr_status);
	attr_connector_id = fu_udev_device_read_sysfs(FU_UDEV_DEVICE(self),
						      "connector_id",
						      FU_UDEV_DEVICE_ATTR_READ_TIMEOUT_DEFAULT,
						      NULL);
	if (attr_connector_id != NULL && attr_connector_id[0] != '\0')
		g_set_str(&priv->connector_id, attr_connector_id);

	/* this is a heuristic */
	if (physical_id != NULL) {
		g_auto(GStrv) parts = g_strsplit(physical_id, "-", -1);
		for (guint i = 0; parts[i] != NULL; i++) {
			if (g_strcmp0(parts[i], "eDP") == 0)
				fu_device_add_flag(device, FWUPD_DEVICE_FLAG_INTERNAL);
		}
		fu_device_set_physical_id(device, physical_id);
	}

	/* set the parent */
	parent = fu_device_get_backend_parent_with_subsystem(FU_DEVICE(self), "pci", NULL);
	if (parent != NULL) {
		fu_device_add_parent_backend_id(
		    device,
		    fu_udev_device_get_sysfs_path(FU_UDEV_DEVICE(parent)));
	}

	/* read EDID and parse it */
	if (priv->display_state == FU_DISPLAY_STATE_CONNECTED) {
		g_autoptr(FuEdid) edid = fu_edid_new();
		g_autoptr(GBytes) blob = NULL;

		blob = fu_udev_device_read_sysfs_bytes(FU_UDEV_DEVICE(self),
						       "edid",
						       -1,
						       FU_UDEV_DEVICE_ATTR_READ_TIMEOUT_DEFAULT,
						       error);
		if (blob == NULL)
			return FALSE;
		if (!fu_firmware_parse_bytes(FU_FIRMWARE(edid),
					     blob,
					     0x0,
					     FU_FIRMWARE_PARSE_FLAG_NONE,
					     error))
			return FALSE;
		fu_drm_device_set_edid(self, edid);

		/* add instance ID */
		fu_device_add_instance_str(device, "VEN", fu_edid_get_pnp_id(edid));
		fu_device_add_instance_u16(device, "DEV", fu_edid_get_product_code(edid));
		if (!fu_device_build_instance_id_full(device,
						      FU_DEVICE_INSTANCE_FLAG_GENERIC |
							  FU_DEVICE_INSTANCE_FLAG_VISIBLE |
							  FU_DEVICE_INSTANCE_FLAG_QUIRKS,
						      error,
						      "DRM",
						      "VEN",
						      "DEV",
						      NULL))
			return FALSE;
		if (fu_edid_get_eisa_id(edid) != NULL)
			fu_device_set_name(device, fu_edid_get_eisa_id(edid));
		if (fu_edid_get_serial_number(edid) != NULL)
			fu_device_set_serial(device, fu_edid_get_serial_number(edid));
		fu_device_build_vendor_id(device, "PNP", fu_edid_get_pnp_id(edid));
	}

	/* success */
	return TRUE;
}

static gboolean
fu_drm_device_setup(FuDevice *device, GError **error)
{
#ifdef HAVE_LIBDRM
	FuDrmDevice *self = FU_DRM_DEVICE(device);
	FuDrmDevicePrivate *priv = GET_PRIVATE(self);
	FuIOChannel *io_channel = fu_udev_device_get_io_channel(FU_UDEV_DEVICE(device));

	/* get crtcs */
	if (io_channel != NULL) {
		gint fd = fu_io_channel_unix_get_fd(io_channel);
		g_autoptr(drmModeRes) res = drmModeGetResources(fd);
		if (res == NULL) {
			g_set_error_literal(error,
					    FWUPD_ERROR,
					    FWUPD_ERROR_NOT_SUPPORTED,
					    "failed to get DRM resources");
			return FALSE;
		}
		for (gint i = 0; i < res->count_crtcs; i++) {
			g_autoptr(drmModeCrtc) crtc = drmModeGetCrtc(fd, res->crtcs[i]);
			if (crtc == NULL)
				continue;
			if (crtc->mode_valid && (crtc->mode.type & DRM_MODE_TYPE_PREFERRED) > 0) {
				priv->crtc_x = crtc->x;
				priv->crtc_y = crtc->y;
				priv->crtc_width = crtc->width;
				priv->crtc_height = crtc->height;
				break;
			}
		}
	}
#endif
	/* success */
	return TRUE;
}

static void
fu_drm_device_incorporate(FuDevice *device, FuDevice *donor)
{
	FuDrmDevice *self = FU_DRM_DEVICE(device);
	FuDrmDevice *self_donor = FU_DRM_DEVICE(donor);
	FuDrmDevicePrivate *priv = GET_PRIVATE(self);
	FuDrmDevicePrivate *priv_donor = GET_PRIVATE(self_donor);

	if (priv->display_state == FU_DISPLAY_STATE_UNKNOWN &&
	    priv_donor->display_state != FU_DISPLAY_STATE_UNKNOWN)
		priv->display_state = priv_donor->display_state;
	if (!priv->enabled && priv_donor->enabled)
		priv->enabled = priv_donor->enabled;
	if (priv->connector_id == NULL && priv_donor->connector_id != NULL)
		g_set_str(&priv->connector_id, priv_donor->connector_id);
	if (priv->edid == NULL && priv_donor->edid != NULL)
		priv->edid = g_object_ref(priv_donor->edid);
	if (priv->crtc_x == 0 && priv_donor->crtc_x > 0)
		priv->crtc_x = priv_donor->crtc_x;
	if (priv->crtc_y == 0 && priv_donor->crtc_y > 0)
		priv->crtc_y = priv_donor->crtc_y;
	if (priv->crtc_width == 0 && priv_donor->crtc_width > 0)
		priv->crtc_width = priv_donor->crtc_width;
	if (priv->crtc_height == 0 && priv_donor->crtc_height > 0)
		priv->crtc_height = priv_donor->crtc_height;
}

static void
fu_drm_device_init(FuDrmDevice *self)
{
	fu_udev_device_add_open_flag(FU_UDEV_DEVICE(self), FU_IO_CHANNEL_OPEN_FLAG_READ);
}

static void
fu_drm_device_finalize(GObject *object)
{
	FuDrmDevice *self = FU_DRM_DEVICE(object);
	FuDrmDevicePrivate *priv = GET_PRIVATE(self);

	g_free(priv->connector_id);
	if (priv->edid != NULL)
		g_object_unref(priv->edid);

	G_OBJECT_CLASS(fu_drm_device_parent_class)->finalize(object);
}

static void
fu_drm_device_class_init(FuDrmDeviceClass *klass)
{
	FuDeviceClass *device_class = FU_DEVICE_CLASS(klass);
	GObjectClass *object_class = G_OBJECT_CLASS(klass);
	object_class->finalize = fu_drm_device_finalize;
	device_class->probe = fu_drm_device_probe;
	device_class->incorporate = fu_drm_device_incorporate;
	device_class->setup = fu_drm_device_setup;
	device_class->to_string = fu_drm_device_to_string;
}
