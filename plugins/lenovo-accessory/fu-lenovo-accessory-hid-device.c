/*
 * Copyright 2026 Yuchao Li <liyc44@lenovo.com>
 * Copyright 2026 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-lenovo-accessory-hid-common.h"
#include "fu-lenovo-accessory-hid-device.h"

struct _FuLenovoAccessoryHidDevice {
	FuHidDevice parent_instance;
	FuDeviceLocker *hidraw_locker;
};

static void
fu_lenovo_accessory_hid_device_impl_iface_init(FuLenovoAccessoryImplInterface *iface);

G_DEFINE_TYPE_WITH_CODE(FuLenovoAccessoryHidDevice,
			fu_lenovo_accessory_hid_device,
			FU_TYPE_HID_DEVICE,
			G_IMPLEMENT_INTERFACE(FU_TYPE_LENOVO_ACCESSORY_IMPL,
					      fu_lenovo_accessory_hid_device_impl_iface_init))

/* interface 2 carries keyboard input + wireless device notifications (Report ID 0x04) */
#define FU_LENOVO_ACCESSORY_IFACE_NOTIFY 0x02

static FuHidrawDevice *
fu_lenovo_accessory_hid_device_find_notify_hidraw(FuLenovoAccessoryHidDevice *self, GError **error)
{
	g_autofree gchar *filter = NULL;
	g_autoptr(FuDevice) device_hid = NULL;
	g_autoptr(FuDevice) device_hidraw = NULL;
	g_autoptr(FuDevice) device_iface = NULL;

	filter = g_strdup_printf("USB\\NUMBER_%04x", (guint)FU_LENOVO_ACCESSORY_IFACE_NOTIFY);
	device_iface =
	    fu_device_get_backend_child(FU_DEVICE(self), "usb:usb_interface", filter, error);
	if (device_iface == NULL) {
		g_prefix_error(error, "failed to get USB interface for %s: ", filter);
		return NULL;
	}

	device_hid = fu_device_get_backend_child(device_iface, "hid", FU_DEVICE_FILTER_NONE, error);
	if (device_hid == NULL) {
		g_prefix_error(error,
			       "failed to get HID interface for %s: ",
			       fu_device_get_backend_id(device_iface));
		return NULL;
	}

	device_hidraw =
	    fu_device_get_backend_child(device_hid, "hidraw", FU_DEVICE_FILTER_NONE, error);
	if (device_hidraw == NULL) {
		g_prefix_error(error,
			       "failed to get hidraw interface for %s: ",
			       fu_device_get_backend_id(device_hid));
		return NULL;
	}

	/* success */
	return FU_HIDRAW_DEVICE(g_steal_pointer(&device_hidraw));
}

#define FU_LENOVO_ACCESSORY_NOTIFY_ADD_RETRY_COUNT 3
#define FU_LENOVO_ACCESSORY_NOTIFY_ADD_RETRY_DELAY 100 /* ms */

static void
fu_lenovo_accessory_hid_device_to_string(FuDevice *device, guint idt, GString *str)
{
	FuLenovoAccessoryHidDevice *self = FU_LENOVO_ACCESSORY_HID_DEVICE(device);
	fwupd_codec_string_append_bool(str, idt, "HidrawLocker", self->hidraw_locker != NULL);
}

static gboolean
fu_lenovo_accessory_hid_device_add_child_cb(FuDevice *device, gpointer user_data, GError **error)
{
	guint8 slot = *((guint8 *)user_data);
	g_autofree gchar *logical_id = g_strdup_printf("slot%u", slot);
	g_autoptr(FuDevice) child = NULL;

	/* a repeated connect notification must not create a duplicate child */
	child = fu_device_get_child_by_logical_id(device, logical_id, NULL);
	if (child != NULL)
		return TRUE;
	return fu_lenovo_accessory_hid_add_child(FU_LENOVO_ACCESSORY_IMPL(device), slot, error);
}

static gboolean
fu_lenovo_accessory_hid_device_hidraw_cb(FuHidrawDevice *device,
					 GBytes *blob,
					 gpointer user_data,
					 GError **error)
{
	FuLenovoAccessoryHidDevice *self = FU_LENOVO_ACCESSORY_HID_DEVICE(user_data);
	gsize bufsz = 0;
	const guint8 *buf = g_bytes_get_data(blob, &bufsz);
	guint8 slot;
	FuLenovoAccessoryNotifyConnectStatus connect_status;
	g_autoptr(FuDeviceLocker) locker = NULL;
	g_autoptr(FuStructLenovoAccessoryNotify) st = NULL;

	/* interface 2 also carries keyboard input, so ignore non-notification reports */
	if (bufsz == 0 || buf[FU_STRUCT_LENOVO_ACCESSORY_NOTIFY_OFFSET_REPORT_ID] !=
			      FU_STRUCT_LENOVO_ACCESSORY_NOTIFY_DEFAULT_REPORT_ID)
		return TRUE;
	st = fu_struct_lenovo_accessory_notify_parse(buf, bufsz, 0x0, error);
	if (st == NULL)
		return FALSE;
	if (fu_struct_lenovo_accessory_notify_get_event(st) !=
	    FU_LENOVO_ACCESSORY_NOTIFY_EVENT_WIRELESS_CONNECT_STATUS_CHANGE)
		return TRUE;

	slot = fu_struct_lenovo_accessory_notify_get_slot(st);
	connect_status = fu_struct_lenovo_accessory_notify_get_connect_status(st);
	g_debug("wireless slot %u status change: %s",
		slot,
		fu_lenovo_accessory_notify_connect_status_to_string(connect_status));

	/* handle disconnection without querying device: the notification already
	 * tells us which slot disconnected, so we can remove the child directly */
	if (connect_status == FU_LENOVO_ACCESSORY_NOTIFY_CONNECT_STATUS_DISCONNECTED) {
		g_autofree gchar *logical_id = g_strdup_printf("slot%u", slot);
		g_autoptr(FuDevice) child =
		    fu_device_get_child_by_logical_id(FU_DEVICE(self), logical_id, NULL);
		if (child != NULL) {
			g_debug("removing disconnected child at slot %u", slot);
			fu_device_remove_child(FU_DEVICE(self), child);
		}
		return TRUE;
	}

	/* the USB device is closed after setup, so reopen it to query PID and name */
	locker = fu_device_locker_new(FU_DEVICE(self), error);
	if (locker == NULL) {
		g_prefix_error_literal(error, "failed to open device after notify: ");
		return FALSE;
	}

	/* the peripheral may not answer the slot query straight after connecting */
	if (!fu_device_retry_full(FU_DEVICE(self),
				  fu_lenovo_accessory_hid_device_add_child_cb,
				  FU_LENOVO_ACCESSORY_NOTIFY_ADD_RETRY_COUNT,
				  FU_LENOVO_ACCESSORY_NOTIFY_ADD_RETRY_DELAY,
				  &slot,
				  error)) {
		g_prefix_error(error, "failed to add child for slot %u: ", slot);
		return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_lenovo_accessory_hid_device_enable_notifications(FuLenovoAccessoryHidDevice *self,
						    GError **error)
{
	g_autoptr(FuHidrawDevice) hidraw = NULL;

	/* any previous hidraw node is stale */
	g_clear_object(&self->hidraw_locker);

	hidraw = fu_lenovo_accessory_hid_device_find_notify_hidraw(self, error);
	if (hidraw == NULL)
		return FALSE;
	fu_udev_device_add_open_flag(FU_UDEV_DEVICE(hidraw), FU_IO_CHANNEL_OPEN_FLAG_NONBLOCK);
	self->hidraw_locker = fu_device_locker_new(FU_DEVICE(hidraw), error);
	if (self->hidraw_locker == NULL)
		return FALSE;
	return fu_hidraw_device_watch(hidraw,
				      64, /* bytes */
				      fu_lenovo_accessory_hid_device_hidraw_cb,
				      self,
				      error);
}

static gboolean
fu_lenovo_accessory_hid_device_setup(FuDevice *device, GError **error)
{
	FuLenovoAccessoryHidDevice *self = FU_LENOVO_ACCESSORY_HID_DEVICE(device);
	guint8 major = 0;
	guint8 minor = 0;
	guint8 micro = 0;
	g_autofree gchar *version = NULL;
	g_autoptr(GPtrArray) descriptors = NULL;
	gboolean found_report = FALSE;
	g_autoptr(GError) error_notify = NULL;

	/* the command interface is a vendor HID collection (UsagePage 0xFF00,
	 * Usage 0x02) carrying a 64-byte report; confirm it is present so we
	 * fail early on a device that does not speak this protocol */
	descriptors = fu_hid_device_parse_descriptors(FU_HID_DEVICE(self), error);
	if (descriptors == NULL)
		return FALSE;
	for (guint i = 0; i < descriptors->len; i++) {
		FuHidDescriptor *desc = g_ptr_array_index(descriptors, i);
		g_autoptr(FuHidReport) report = NULL;
		report = fu_hid_descriptor_find_report(desc,
						       NULL,
						       "usage-page",
						       0xFF00,
						       "usage",
						       0x02,
						       "report-size",
						       8,
						       "report-count",
						       0x40,
						       NULL);
		if (report != NULL) {
			found_report = TRUE;
			break;
		}
	}
	if (!found_report) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "no vendor command report (0xFF00/0x02) found");
		return FALSE;
	}
	if (!fu_lenovo_accessory_impl_get_fwversion(FU_LENOVO_ACCESSORY_IMPL(device),
						    &major,
						    &minor,
						    &micro,
						    error))
		return FALSE;
	version = g_strdup_printf("%u.%u.%u", major, minor, micro);
	fu_device_set_version(device, version);
	if (!fu_lenovo_accessory_hid_add_children(FU_LENOVO_ACCESSORY_IMPL(device), error))
		return FALSE;

	/* try to open Interface 2 hidraw for wireless notifications (best-effort) */
	if (!fu_lenovo_accessory_hid_device_enable_notifications(self, &error_notify))
		g_debug("hotplug detection disabled: %s", error_notify->message);

	/* success */
	return TRUE;
}

static gboolean
fu_lenovo_accessory_hid_device_detach(FuDevice *device, FuProgress *progress, GError **error)
{
	FuLenovoAccessoryHidDevice *self = FU_LENOVO_ACCESSORY_HID_DEVICE(device);
	fu_progress_set_status(progress, FWUPD_STATUS_DEVICE_RESTART);
	if (!fu_lenovo_accessory_impl_set_mode(FU_LENOVO_ACCESSORY_IMPL(self),
					       FU_LENOVO_ACCESSORY_DEVICE_MODE_DFU_MODE,
					       error))
		return FALSE;
	fu_device_add_flag(device, FWUPD_DEVICE_FLAG_WAIT_FOR_REPLUG);
	return TRUE;
}

static void
fu_lenovo_accessory_hid_device_set_progress(FuDevice *device, FuProgress *progress)
{
	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_add_step(progress, FWUPD_STATUS_DECOMPRESSING, 0, "prepare-fw");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 4, "detach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 70, "write");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 0, "attach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_BUSY, 26, "reload");
}

static void
fu_lenovo_accessory_hid_device_impl_iface_init(FuLenovoAccessoryImplInterface *iface)
{
	iface->read = fu_lenovo_accessory_hid_read;
	iface->write = fu_lenovo_accessory_hid_write;
	iface->process = fu_lenovo_accessory_hid_process;
}

static void
fu_lenovo_accessory_hid_device_finalize(GObject *object)
{
	FuLenovoAccessoryHidDevice *self = FU_LENOVO_ACCESSORY_HID_DEVICE(object);
	g_clear_object(&self->hidraw_locker);
	G_OBJECT_CLASS(fu_lenovo_accessory_hid_device_parent_class)->finalize(object);
}

static void
fu_lenovo_accessory_hid_device_class_init(FuLenovoAccessoryHidDeviceClass *klass)
{
	FuDeviceClass *device_class = FU_DEVICE_CLASS(klass);
	GObjectClass *object_class = G_OBJECT_CLASS(klass);
	object_class->finalize = fu_lenovo_accessory_hid_device_finalize;
	device_class->to_string = fu_lenovo_accessory_hid_device_to_string;
	device_class->setup = fu_lenovo_accessory_hid_device_setup;
	device_class->set_progress = fu_lenovo_accessory_hid_device_set_progress;
	device_class->detach = fu_lenovo_accessory_hid_device_detach;
}

static void
fu_lenovo_accessory_hid_device_init(FuLenovoAccessoryHidDevice *self)
{
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_UPDATABLE);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_CAN_EMULATION_TAG);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_UNSIGNED_PAYLOAD);
	fu_device_add_private_flag(FU_DEVICE(self), FU_DEVICE_PRIVATE_FLAG_REPLUG_MATCH_GUID);
	fu_device_add_protocol(FU_DEVICE(self), "com.lenovo.accessory");
	fu_device_set_version_format(FU_DEVICE(self), FWUPD_VERSION_FORMAT_TRIPLET);
	fu_device_set_install_duration(FU_DEVICE(self), 30);
	fu_device_add_icon(FU_DEVICE(self), FU_DEVICE_ICON_USB_RECEIVER);
	fu_device_set_remove_delay(FU_DEVICE(self), FU_DEVICE_REMOVE_DELAY_RE_ENUMERATE);
	fu_hid_device_set_interface(FU_HID_DEVICE(self), FU_LENOVO_ACCESSORY_IFACE_CMD);
}
