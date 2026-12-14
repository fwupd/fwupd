/*
 * Copyright 2026 Harsha Muttavarapu <harshams@google.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define G_LOG_DOMAIN "FuAndroidBluetoothDevice"

#include "config.h"

#include "fu-android-bluetooth-common.h"
#include "fu-android-bluetooth-device.h"

#include <errno.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "fu-bluetooth-device.h"
#include "fu-dump.h"
#include "fu-firmware-common.h"

typedef struct {
	gchar *uuid;
	gint32 handle;
	gint32 cccd_handle;
	gint32 properties;
	gint32 write_type;
	gboolean notify_enabled;
	gint notify_fd;
	GSource *notify_source;
} FuAndroidBluetoothDeviceUuidItem;

typedef struct {
	GSource *source;
	gint fd;
} FuAndroidBluetoothNotifyChannel;

typedef struct {
	GSource source;
	gpointer fd_tag;
	FuAndroidBluetoothDevice *device;
	gchar *uuid;
} FuAndroidBluetoothNotifyWatchSource;

typedef struct {
	gatomicrefcount refcnt;
	GMutex lock;
	FuAndroidBluetoothDevice *device;
	GMainContext *main_ctx;
} FuAndroidBluetoothDeviceCbCtx;

typedef struct {
	FuAndroidBluetoothDeviceCbCtx *cb_ctx;
	gchar *uuid;
} FuAndroidBluetoothNotifyEmit;

struct _FuAndroidBluetoothDevice {
	FuBluetoothProxy parent_instance;
	gchar *address;
	gint32 address_type;
	AIBinder *adapter_binder;
	AIBinder *gatt_binder;
	AIBinder *gatt_callback;
	FuAndroidBluetoothDeviceCbCtx *gatt_cb_ctx;
	gboolean gatt_needs_reconnect;
	gboolean probe_failed;

	/* protects GATT session state, op wait state, and uuids across Binder callbacks */
	GMutex op_lock;
	GCond op_cond;
	gboolean registered;
	gboolean connected;
	gint32 mtu;
	GPtrArray *uuids; /* element-type FuAndroidBluetoothDeviceUuidItem */

	/* synchronous GATT operation wait state */
	FuAndroidBluetoothOpKind pending_op;
	gint32 pending_handle;
	gboolean op_done;
	gint32 op_status;
	GByteArray *op_data;
	GPtrArray *discovered_services; /* element-type FuAndroidBluetoothGattService */
};

enum { PROP_0, PROP_ADDRESS, PROP_ADDRESS_TYPE, PROP_ADAPTER_BINDER, PROP_GATT_BINDER, PROP_LAST };

G_DEFINE_TYPE(FuAndroidBluetoothDevice, fu_android_bluetooth_device, FU_TYPE_BLUETOOTH_PROXY)

static void
fu_android_bluetooth_device_gatt_disconnect(FuAndroidBluetoothDevice *self);
static gboolean
fu_android_bluetooth_device_ensure_gatt_interfaces(FuAndroidBluetoothDevice *self,
						   gboolean replace_uuids,
						   GError **error);
static gboolean
fu_android_bluetooth_device_notify_stop(FuBluetoothProxy *device_proxy,
					const gchar *uuid,
					GError **error);
static FuAndroidBluetoothDeviceUuidItem *
fu_android_bluetooth_device_get_uuid_item_locked(FuAndroidBluetoothDevice *self,
						 const gchar *uuid,
						 GError **error);

static GMainContext *
fu_android_bluetooth_device_get_main_context(FuAndroidBluetoothDevice *self)
{
	FuContext *ctx = fu_device_get_context(FU_DEVICE(self));
	GMainContext *main_ctx = (ctx != NULL) ? fu_context_get_main_context(ctx) : NULL;
	return (main_ctx != NULL) ? main_ctx : g_main_context_default();
}

static FuAndroidBluetoothDeviceCbCtx *
fu_android_bluetooth_device_cb_ctx_new(FuAndroidBluetoothDevice *self)
{
	FuAndroidBluetoothDeviceCbCtx *cb_ctx = g_new0(FuAndroidBluetoothDeviceCbCtx, 1);

	g_atomic_ref_count_init(&cb_ctx->refcnt);
	g_mutex_init(&cb_ctx->lock);
	cb_ctx->device = self;
	cb_ctx->main_ctx = g_main_context_ref(fu_android_bluetooth_device_get_main_context(self));
	return cb_ctx;
}

static FuAndroidBluetoothDeviceCbCtx *
fu_android_bluetooth_device_cb_ctx_ref(FuAndroidBluetoothDeviceCbCtx *cb_ctx)
{
	g_atomic_ref_count_inc(&cb_ctx->refcnt);
	return cb_ctx;
}

static void
fu_android_bluetooth_device_cb_ctx_unref(FuAndroidBluetoothDeviceCbCtx *cb_ctx)
{
	if (cb_ctx == NULL)
		return;
	if (g_atomic_ref_count_dec(&cb_ctx->refcnt)) {
		g_clear_pointer(&cb_ctx->main_ctx, g_main_context_unref);
		g_mutex_clear(&cb_ctx->lock);
		g_free(cb_ctx);
	}
}

static void
fu_android_bluetooth_device_cb_ctx_detach(FuAndroidBluetoothDeviceCbCtx **cb_ctx_ptr)
{
	FuAndroidBluetoothDeviceCbCtx *cb_ctx = g_steal_pointer(cb_ctx_ptr);
	if (cb_ctx == NULL)
		return;
	g_mutex_lock(&cb_ctx->lock);
	cb_ctx->device = NULL;
	g_mutex_unlock(&cb_ctx->lock);
	fu_android_bluetooth_device_cb_ctx_unref(cb_ctx);
}

static void
fu_android_bluetooth_device_notify_channel_close(FuAndroidBluetoothNotifyChannel *chan)
{
	if (chan->source != NULL) {
		g_source_destroy(chan->source);
		g_source_unref(chan->source);
		chan->source = NULL;
	}
	if (chan->fd >= 0) {
		close(chan->fd);
		chan->fd = -1;
	}
}

static void
fu_android_bluetooth_device_take_notify_channel_locked(FuAndroidBluetoothDeviceUuidItem *item,
						       FuAndroidBluetoothNotifyChannel *chan)
{
	chan->source = g_steal_pointer(&item->notify_source);
	chan->fd = item->notify_fd;
	item->notify_fd = -1;
}

static GArray *
fu_android_bluetooth_device_take_all_notify_channels_locked(FuAndroidBluetoothDevice *self)
{
	g_autoptr(GArray) channels =
	    g_array_new(FALSE, FALSE, sizeof(FuAndroidBluetoothNotifyChannel));

	for (guint i = 0; i < self->uuids->len; i++) {
		FuAndroidBluetoothDeviceUuidItem *item = g_ptr_array_index(self->uuids, i);
		FuAndroidBluetoothNotifyChannel chan = {.source = NULL, .fd = -1};

		fu_android_bluetooth_device_take_notify_channel_locked(item, &chan);
		item->notify_enabled = FALSE;
		if (chan.source != NULL || chan.fd >= 0)
			g_array_append_val(channels, chan);
	}
	return g_steal_pointer(&channels);
}

static void
fu_android_bluetooth_device_close_notify_channels(GArray *channels)
{
	if (channels == NULL)
		return;
	for (guint i = 0; i < channels->len; i++) {
		FuAndroidBluetoothNotifyChannel *chan =
		    &g_array_index(channels, FuAndroidBluetoothNotifyChannel, i);
		fu_android_bluetooth_device_notify_channel_close(chan);
	}
}

static void
fu_android_bluetooth_device_uuid_item_free(FuAndroidBluetoothDeviceUuidItem *item)
{
	FuAndroidBluetoothNotifyChannel chan = {.source = NULL, .fd = -1};

	fu_android_bluetooth_device_take_notify_channel_locked(item, &chan);
	fu_android_bluetooth_device_notify_channel_close(&chan);
	g_free(item->uuid);
	g_free(item);
}

static gboolean
fu_android_bluetooth_device_is_connected(FuAndroidBluetoothDevice *self)
{
	gboolean connected;

	g_mutex_lock(&self->op_lock);
	connected = self->connected;
	g_mutex_unlock(&self->op_lock);
	return connected;
}

static gboolean
fu_android_bluetooth_device_has_uuid(FuAndroidBluetoothDevice *self, const gchar *uuid)
{
	gboolean found;

	g_mutex_lock(&self->op_lock);
	found = fu_android_bluetooth_device_get_uuid_item_locked(self, uuid, NULL) != NULL;
	g_mutex_unlock(&self->op_lock);
	return found;
}

static gboolean
fu_android_bluetooth_device_notify_watch_check(GSource *source)
{
	FuAndroidBluetoothNotifyWatchSource *wsrc = (FuAndroidBluetoothNotifyWatchSource *)source;
	GIOCondition condition = g_source_query_unix_fd(source, wsrc->fd_tag);
	return (condition & (G_IO_HUP | G_IO_ERR)) != 0;
}

static gboolean
fu_android_bluetooth_device_notify_watch_dispatch(GSource *source,
						  GSourceFunc callback,
						  gpointer user_data)
{
	FuAndroidBluetoothNotifyWatchSource *wsrc = (FuAndroidBluetoothNotifyWatchSource *)source;
	FuAndroidBluetoothDeviceUuidItem *item;
	FuAndroidBluetoothNotifyChannel chan = {.source = NULL, .fd = -1};
	gboolean op_active = FALSE;
	g_autoptr(GError) error_local = NULL;

	if (wsrc->device == NULL || wsrc->uuid == NULL)
		return G_SOURCE_REMOVE;

	g_mutex_lock(&wsrc->device->op_lock);
	item = fu_android_bluetooth_device_get_uuid_item_locked(wsrc->device, wsrc->uuid, NULL);
	if (item == NULL || item->notify_source != source) {
		g_mutex_unlock(&wsrc->device->op_lock);
		return G_SOURCE_REMOVE;
	}
	if (wsrc->device->pending_op != FU_ANDROID_BLUETOOTH_OP_KIND_NONE) {
		op_active = TRUE;
		fu_android_bluetooth_device_take_notify_channel_locked(item, &chan);
	}
	g_mutex_unlock(&wsrc->device->op_lock);

	/* avoid clobbering an active synchronous GATT op if dispatched re-entrantly */
	if (op_active) {
		g_debug("closing notify channel for %s while GATT op is active", wsrc->uuid);
		fu_android_bluetooth_device_notify_channel_close(&chan);
		return G_SOURCE_REMOVE;
	}

	g_debug("acquired notify channel closed for %s, releasing subscription", wsrc->uuid);
	if (!fu_android_bluetooth_device_notify_stop(FU_BLUETOOTH_PROXY(wsrc->device),
						     wsrc->uuid,
						     &error_local)) {
		g_debug("failed to stop notify on channel close for %s: %s",
			wsrc->uuid,
			error_local->message);
	}
	return G_SOURCE_REMOVE;
}

static void
fu_android_bluetooth_device_notify_watch_finalize(GSource *source)
{
	FuAndroidBluetoothNotifyWatchSource *wsrc = (FuAndroidBluetoothNotifyWatchSource *)source;
	g_free(wsrc->uuid);
}

static GSource *
fu_android_bluetooth_device_notify_watch_new(FuAndroidBluetoothDevice *self,
					     const gchar *uuid,
					     gint fd)
{
	static GSourceFuncs funcs = {
	    NULL,
	    fu_android_bluetooth_device_notify_watch_check,
	    fu_android_bluetooth_device_notify_watch_dispatch,
	    fu_android_bluetooth_device_notify_watch_finalize,
	};
	GSource *source = g_source_new(&funcs, sizeof(FuAndroidBluetoothNotifyWatchSource));
	FuAndroidBluetoothNotifyWatchSource *wsrc = (FuAndroidBluetoothNotifyWatchSource *)source;

	wsrc->device = self;
	wsrc->uuid = g_strdup(uuid);
	wsrc->fd_tag = g_source_add_unix_fd(source, fd, G_IO_HUP | G_IO_ERR);
	return source;
}

static FuAndroidBluetoothDeviceUuidItem *
fu_android_bluetooth_device_get_uuid_item_locked(FuAndroidBluetoothDevice *self,
						 const gchar *uuid,
						 GError **error)
{
	for (guint i = 0; i < self->uuids->len; i++) {
		FuAndroidBluetoothDeviceUuidItem *item = g_ptr_array_index(self->uuids, i);
		if (g_ascii_strcasecmp(item->uuid, uuid) == 0)
			return item;
	}
	g_set_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED, "UUID %s not supported", uuid);
	return NULL;
}

static FuAndroidBluetoothDeviceUuidItem *
fu_android_bluetooth_device_get_handle_item_locked(FuAndroidBluetoothDevice *self, gint32 handle)
{
	for (guint i = 0; i < self->uuids->len; i++) {
		FuAndroidBluetoothDeviceUuidItem *item = g_ptr_array_index(self->uuids, i);
		if (item->handle == handle)
			return item;
	}
	return NULL;
}

static void
fu_android_bluetooth_device_uuid_array_add(GPtrArray *uuids,
					   const gchar *uuid,
					   gint32 handle,
					   gint32 cccd_handle,
					   gint32 properties,
					   gint32 write_type)
{
	FuAndroidBluetoothDeviceUuidItem *item;

	for (guint i = 0; i < uuids->len; i++) {
		item = g_ptr_array_index(uuids, i);
		if (g_ascii_strcasecmp(item->uuid, uuid) == 0) {
			item->handle = handle;
			item->cccd_handle = cccd_handle;
			item->properties = properties;
			item->write_type = write_type;
			return;
		}
	}

	item = g_new0(FuAndroidBluetoothDeviceUuidItem, 1);
	item->uuid = g_ascii_strdown(uuid, -1);
	item->handle = handle;
	item->cccd_handle = cccd_handle;
	item->properties = properties;
	item->write_type = write_type;
	item->notify_fd = -1;
	g_ptr_array_add(uuids, item);
}

void
fu_android_bluetooth_device_add_uuid_handle(FuAndroidBluetoothDevice *self,
					    const gchar *uuid,
					    gint32 handle,
					    gint32 cccd_handle,
					    gint32 properties,
					    gint32 write_type)
{
	g_return_if_fail(FU_IS_ANDROID_BLUETOOTH_DEVICE(self));
	g_return_if_fail(uuid != NULL);

	g_mutex_lock(&self->op_lock);
	fu_android_bluetooth_device_uuid_array_add(self->uuids,
						   uuid,
						   handle,
						   cccd_handle,
						   properties,
						   write_type);
	g_mutex_unlock(&self->op_lock);
}

gboolean
fu_android_bluetooth_device_has_probe_failed(FuAndroidBluetoothDevice *self)
{
	g_return_val_if_fail(FU_IS_ANDROID_BLUETOOTH_DEVICE(self), FALSE);
	return self->probe_failed;
}

static void *
fu_android_bluetooth_device_cb_on_create(void *args)
{
	return args;
}

static void
fu_android_bluetooth_device_cb_on_destroy(void *user_data)
{
	fu_android_bluetooth_device_cb_ctx_unref(user_data);
}

static void
fu_android_bluetooth_device_notify_emit_free(FuAndroidBluetoothNotifyEmit *emit)
{
	if (emit == NULL)
		return;
	fu_android_bluetooth_device_cb_ctx_unref(emit->cb_ctx);
	g_free(emit->uuid);
	g_free(emit);
}

static gboolean
fu_android_bluetooth_device_emit_changed_cb(gpointer user_data)
{
	FuAndroidBluetoothNotifyEmit *emit = (FuAndroidBluetoothNotifyEmit *)user_data;
	FuDevice *parent;
	g_autoptr(FuAndroidBluetoothDevice) self = NULL;

	if (emit == NULL || emit->cb_ctx == NULL || emit->uuid == NULL)
		return G_SOURCE_REMOVE;

	g_mutex_lock(&emit->cb_ctx->lock);
	if (emit->cb_ctx->device != NULL)
		self = g_object_ref(emit->cb_ctx->device);
	g_mutex_unlock(&emit->cb_ctx->lock);
	if (self == NULL)
		return G_SOURCE_REMOVE;

	parent = fu_device_get_parent(FU_DEVICE(self), NULL);
	if (parent != NULL)
		fu_bluetooth_device_emit_changed(FU_BLUETOOTH_DEVICE(parent), emit->uuid);
	return G_SOURCE_REMOVE;
}

static gchar *
fu_android_bluetooth_device_handle_notify_locked(FuAndroidBluetoothDevice *self,
						 gint32 handle,
						 GByteArray *value)
{
	FuAndroidBluetoothDeviceUuidItem *item;

	item = fu_android_bluetooth_device_get_handle_item_locked(self, handle);
	if (item == NULL) {
		g_debug("ignoring GATT notification for unknown handle 0x%x", (guint)handle);
		return NULL;
	}

	/* forward discrete packet to acquired notify channel if open */
	if (item->notify_fd >= 0 && value->len > 0) {
		ssize_t written =
		    send(item->notify_fd, value->data, value->len, MSG_DONTWAIT | MSG_NOSIGNAL);
		if (written < 0) {
			if (errno == EPIPE || errno == ECONNRESET) {
				/*
				 * Do not call notify_stop() inside the oneway onNotify
				 * callback: waiting on onDescriptorWrite from a Binder
				 * worker thread would block callback delivery. The
				 * G_IO_HUP watch on GMainContext releases the subscription
				 * asynchronously on the main thread.
				 */
				g_debug("acquired notify channel closed for %s; deferring cleanup",
					item->uuid);
			} else {
				g_debug("failed to forward notify packet for %s: %s",
					item->uuid,
					fwupd_strerror(errno));
			}
		}
	}

	return g_strdup(item->uuid);
}

static GArray *
fu_android_bluetooth_device_handle_connection_state_locked(FuAndroidBluetoothDevice *self,
							   gint32 status,
							   gboolean connected)
{
	GArray *channels = NULL;

	self->connected = (status == FU_ANDROID_BLUETOOTH_GATT_STATUS_SUCCESS) && connected;
	if (!self->connected)
		channels = fu_android_bluetooth_device_take_all_notify_channels_locked(self);
	if (self->pending_op == FU_ANDROID_BLUETOOTH_OP_KIND_CONNECT) {
		self->op_status = (status == FU_ANDROID_BLUETOOTH_GATT_STATUS_SUCCESS && !connected)
				      ? -1
				      : status;
		self->op_done = TRUE;
		g_cond_broadcast(&self->op_cond);
	} else if (!self->connected && self->pending_op != FU_ANDROID_BLUETOOTH_OP_KIND_NONE) {
		/* abort in-flight GATT request cleanly if peripheral drops mid-op */
		self->op_status = -1;
		self->op_done = TRUE;
		g_cond_broadcast(&self->op_cond);
	}
	return channels;
}

static binder_status_t
fu_android_bluetooth_device_gatt_cb_on_transact(AIBinder *binder,
						transaction_code_t code,
						const AParcel *in,
						AParcel *out)
{
	FuAndroidBluetoothDeviceCbCtx *cb_ctx = AIBinder_getUserData(binder);
	g_autoptr(GError) error = NULL;

	if (cb_ctx == NULL)
		return STATUS_OK;

	switch (code) {
	case FU_ANDROID_BLUETOOTH_GATT_CB_TX_ON_CLIENT_REGISTERED: {
		int32_t status = -1;
		if (AParcel_readInt32(in, &status) != STATUS_OK)
			return STATUS_BAD_VALUE;
		g_mutex_lock(&cb_ctx->lock);
		if (cb_ctx->device != NULL) {
			FuAndroidBluetoothDevice *self = cb_ctx->device;
			g_mutex_lock(&self->op_lock);
			self->registered = (status == FU_ANDROID_BLUETOOTH_GATT_STATUS_SUCCESS);
			if (self->pending_op == FU_ANDROID_BLUETOOTH_OP_KIND_REGISTER_CLIENT) {
				self->op_status = status;
				self->op_done = TRUE;
				g_cond_broadcast(&self->op_cond);
			}
			g_mutex_unlock(&self->op_lock);
		}
		g_mutex_unlock(&cb_ctx->lock);
		break;
	}
	case FU_ANDROID_BLUETOOTH_GATT_CB_TX_ON_CONNECTION_STATE: {
		int32_t status = -1;
		bool connected = false;
		g_autoptr(GArray) channels = NULL;

		if (AParcel_readInt32(in, &status) != STATUS_OK ||
		    AParcel_readBool(in, &connected) != STATUS_OK)
			return STATUS_BAD_VALUE;
		g_mutex_lock(&cb_ctx->lock);
		if (cb_ctx->device != NULL) {
			FuAndroidBluetoothDevice *self = cb_ctx->device;
			g_mutex_lock(&self->op_lock);
			channels = fu_android_bluetooth_device_handle_connection_state_locked(
			    self,
			    status,
			    connected ? TRUE : FALSE);
			g_mutex_unlock(&self->op_lock);
		}
		g_mutex_unlock(&cb_ctx->lock);
		fu_android_bluetooth_device_close_notify_channels(channels);
		break;
	}
	case FU_ANDROID_BLUETOOTH_GATT_CB_TX_ON_SEARCH_COMPLETE: {
		int32_t status = -1;
		g_autoptr(GPtrArray) services = NULL;

		services = fu_android_bluetooth_parcel_read_gatt_service_list(in, &error);
		if (services == NULL) {
			g_debug("failed to parse onSearchComplete services: %s", error->message);
			return STATUS_BAD_VALUE;
		}
		if (AParcel_readInt32(in, &status) != STATUS_OK)
			return STATUS_BAD_VALUE;
		g_mutex_lock(&cb_ctx->lock);
		if (cb_ctx->device != NULL) {
			FuAndroidBluetoothDevice *self = cb_ctx->device;
			g_mutex_lock(&self->op_lock);
			if (self->pending_op == FU_ANDROID_BLUETOOTH_OP_KIND_DISCOVER_SERVICES) {
				g_clear_pointer(&self->discovered_services, g_ptr_array_unref);
				self->discovered_services = g_steal_pointer(&services);
				self->op_status = status;
				self->op_done = TRUE;
				g_cond_broadcast(&self->op_cond);
			}
			g_mutex_unlock(&self->op_lock);
		}
		g_mutex_unlock(&cb_ctx->lock);
		break;
	}
	case FU_ANDROID_BLUETOOTH_GATT_CB_TX_ON_CHAR_READ: {
		int32_t status = -1;
		int32_t handle = 0;
		g_autoptr(GByteArray) value = NULL;

		if (AParcel_readInt32(in, &status) != STATUS_OK ||
		    AParcel_readInt32(in, &handle) != STATUS_OK)
			return STATUS_BAD_VALUE;
		value = fu_android_bluetooth_parcel_read_byte_array(in, &error);
		if (value == NULL)
			return STATUS_BAD_VALUE;
		g_mutex_lock(&cb_ctx->lock);
		if (cb_ctx->device != NULL) {
			FuAndroidBluetoothDevice *self = cb_ctx->device;
			g_mutex_lock(&self->op_lock);
			if (self->pending_op == FU_ANDROID_BLUETOOTH_OP_KIND_READ_CHAR &&
			    self->pending_handle == handle) {
				g_clear_pointer(&self->op_data, g_byte_array_unref);
				self->op_data = g_steal_pointer(&value);
				self->op_status = status;
				self->op_done = TRUE;
				g_cond_broadcast(&self->op_cond);
			}
			g_mutex_unlock(&self->op_lock);
		}
		g_mutex_unlock(&cb_ctx->lock);
		break;
	}
	case FU_ANDROID_BLUETOOTH_GATT_CB_TX_ON_CHAR_WRITE: {
		int32_t status = -1;
		int32_t handle = 0;
		g_autoptr(GByteArray) value = NULL;

		if (AParcel_readInt32(in, &status) != STATUS_OK ||
		    AParcel_readInt32(in, &handle) != STATUS_OK)
			return STATUS_BAD_VALUE;
		value = fu_android_bluetooth_parcel_read_byte_array(in, &error);
		if (value == NULL)
			return STATUS_BAD_VALUE;
		g_mutex_lock(&cb_ctx->lock);
		if (cb_ctx->device != NULL) {
			FuAndroidBluetoothDevice *self = cb_ctx->device;
			g_mutex_lock(&self->op_lock);
			if (self->pending_op == FU_ANDROID_BLUETOOTH_OP_KIND_WRITE_CHAR &&
			    self->pending_handle == handle) {
				self->op_status = status;
				self->op_done = TRUE;
				g_cond_broadcast(&self->op_cond);
			}
			g_mutex_unlock(&self->op_lock);
		}
		g_mutex_unlock(&cb_ctx->lock);
		break;
	}
	case FU_ANDROID_BLUETOOTH_GATT_CB_TX_ON_DESC_WRITE: {
		int32_t status = -1;
		int32_t handle = 0;
		g_autoptr(GByteArray) value = NULL;

		if (AParcel_readInt32(in, &status) != STATUS_OK ||
		    AParcel_readInt32(in, &handle) != STATUS_OK)
			return STATUS_BAD_VALUE;
		value = fu_android_bluetooth_parcel_read_byte_array(in, &error);
		if (value == NULL)
			return STATUS_BAD_VALUE;
		g_mutex_lock(&cb_ctx->lock);
		if (cb_ctx->device != NULL) {
			FuAndroidBluetoothDevice *self = cb_ctx->device;
			g_mutex_lock(&self->op_lock);
			if (self->pending_op == FU_ANDROID_BLUETOOTH_OP_KIND_WRITE_DESC &&
			    self->pending_handle == handle) {
				self->op_status = status;
				self->op_done = TRUE;
				g_cond_broadcast(&self->op_cond);
			}
			g_mutex_unlock(&self->op_lock);
		}
		g_mutex_unlock(&cb_ctx->lock);
		break;
	}
	case FU_ANDROID_BLUETOOTH_GATT_CB_TX_ON_NOTIFY: {
		int32_t handle = 0;
		g_autofree gchar *notify_uuid = NULL;
		g_autoptr(GByteArray) value = NULL;

		if (AParcel_readInt32(in, &handle) != STATUS_OK)
			return STATUS_BAD_VALUE;
		value = fu_android_bluetooth_parcel_read_byte_array(in, &error);
		if (value == NULL)
			return STATUS_BAD_VALUE;
		g_mutex_lock(&cb_ctx->lock);
		if (cb_ctx->device != NULL) {
			FuAndroidBluetoothDevice *self = cb_ctx->device;
			g_mutex_lock(&self->op_lock);
			notify_uuid =
			    fu_android_bluetooth_device_handle_notify_locked(self, handle, value);
			g_mutex_unlock(&self->op_lock);
		}
		g_mutex_unlock(&cb_ctx->lock);
		if (notify_uuid != NULL) {
			FuAndroidBluetoothNotifyEmit *emit =
			    g_new0(FuAndroidBluetoothNotifyEmit, 1);
			GSource *source = g_idle_source_new();

			emit->cb_ctx = fu_android_bluetooth_device_cb_ctx_ref(cb_ctx);
			emit->uuid = g_steal_pointer(&notify_uuid);
			g_source_set_priority(source, G_PRIORITY_DEFAULT);
			g_source_set_callback(
			    source,
			    fu_android_bluetooth_device_emit_changed_cb,
			    emit,
			    (GDestroyNotify)fu_android_bluetooth_device_notify_emit_free);
			g_source_attach(source, cb_ctx->main_ctx);
			g_source_unref(source);
		}
		break;
	}
	case FU_ANDROID_BLUETOOTH_GATT_CB_TX_ON_CONFIGURE_MTU: {
		int32_t mtu = 0;
		int32_t status = -1;

		if (AParcel_readInt32(in, &mtu) != STATUS_OK ||
		    AParcel_readInt32(in, &status) != STATUS_OK)
			return STATUS_BAD_VALUE;
		g_mutex_lock(&cb_ctx->lock);
		if (cb_ctx->device != NULL) {
			FuAndroidBluetoothDevice *self = cb_ctx->device;
			g_mutex_lock(&self->op_lock);
			if (status == FU_ANDROID_BLUETOOTH_GATT_STATUS_SUCCESS &&
			    mtu > FU_ANDROID_BLUETOOTH_ATT_HDR_SZ) {
				self->mtu = mtu;
				g_debug("GATT MTU updated to %d", (gint)mtu);
			}
			g_mutex_unlock(&self->op_lock);
		}
		g_mutex_unlock(&cb_ctx->lock);
		break;
	}
	default:
		break;
	}
	return STATUS_OK;
}

static AIBinder_Class *
fu_android_bluetooth_device_get_gatt_cb_class(void)
{
	static AIBinder_Class *cb_class = NULL;
	if (cb_class == NULL) {
		cb_class = AIBinder_Class_define(FU_ANDROID_BLUETOOTH_GATT_CB_DESCRIPTOR,
						 fu_android_bluetooth_device_cb_on_create,
						 fu_android_bluetooth_device_cb_on_destroy,
						 fu_android_bluetooth_device_gatt_cb_on_transact);
	}
	return cb_class;
}

static void
fu_android_bluetooth_device_begin_op(FuAndroidBluetoothDevice *self,
				     FuAndroidBluetoothOpKind op,
				     gint32 handle)
{
	g_mutex_lock(&self->op_lock);
	self->pending_op = op;
	self->pending_handle = handle;
	self->op_done = FALSE;
	self->op_status = -1;
	g_clear_pointer(&self->op_data, g_byte_array_unref);
	g_mutex_unlock(&self->op_lock);
}

static void
fu_android_bluetooth_device_clear_op(FuAndroidBluetoothDevice *self)
{
	g_mutex_lock(&self->op_lock);
	self->pending_op = FU_ANDROID_BLUETOOTH_OP_KIND_NONE;
	g_mutex_unlock(&self->op_lock);
}

static gboolean
fu_android_bluetooth_device_wait_op(FuAndroidBluetoothDevice *self,
				    guint timeout_ms,
				    GError **error)
{
	FuAndroidBluetoothOpKind op;
	const gchar *op_name;
	gint64 end_time = g_get_monotonic_time() + ((gint64)timeout_ms * G_TIME_SPAN_MILLISECOND);
	gboolean done;
	gboolean connected;
	gint32 op_status;

	g_mutex_lock(&self->op_lock);
	op = self->pending_op;
	op_name = fu_android_bluetooth_op_kind_to_string(op);
	while (!self->op_done) {
		if (!g_cond_wait_until(&self->op_cond, &self->op_lock, end_time))
			break;
	}
	done = self->op_done;
	op_status = self->op_status;
	connected = self->connected;
	self->pending_op = FU_ANDROID_BLUETOOTH_OP_KIND_NONE;
	g_mutex_unlock(&self->op_lock);

	if (!done) {
		/*
		 * IBluetoothGatt has no per-request sequence ID: tear down
		 * the GATT client session after an I/O timeout so a late
		 * callback cannot erroneously complete a subsequent retry.
		 */
		if (op == FU_ANDROID_BLUETOOTH_OP_KIND_READ_CHAR ||
		    op == FU_ANDROID_BLUETOOTH_OP_KIND_WRITE_CHAR ||
		    op == FU_ANDROID_BLUETOOTH_OP_KIND_WRITE_DESC) {
			fu_android_bluetooth_device_gatt_disconnect(self);
			self->gatt_needs_reconnect = TRUE;
		}
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_TIMED_OUT,
			    "timed out waiting for GATT %s after %ums",
			    op_name,
			    timeout_ms);
		return FALSE;
	}

	if (op_status != FU_ANDROID_BLUETOOTH_GATT_STATUS_SUCCESS) {
		g_set_error(error,
			    FWUPD_ERROR,
			    (!connected) ? FWUPD_ERROR_TIMED_OUT : FWUPD_ERROR_INTERNAL,
			    "GATT %s failed with status %d",
			    op_name,
			    (gint)op_status);
		return FALSE;
	}
	return TRUE;
}

static gboolean
fu_android_bluetooth_device_read_adapter_string(FuAndroidBluetoothDevice *self,
						transaction_code_t tx_code,
						gchar **out_str,
						GError **error)
{
	AParcel *in = NULL;
	AParcel *out = NULL;
	binder_status_t rc;
	g_autofree gchar *str = NULL;
	g_autoptr(GError) error_local = NULL;

	if (self->adapter_binder == NULL || self->address == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "Android Bluetooth adapter binder or address not set");
		return FALSE;
	}

	rc = AIBinder_prepareTransaction(self->adapter_binder, &in);
	if (rc != STATUS_OK)
		return fu_android_bluetooth_binder_status_to_error(rc, "getRemoteString", error);
	rc = fu_android_bluetooth_parcel_write_device(in, self->address, self->address_type);
	if (rc == STATUS_OK)
		rc = fu_android_bluetooth_parcel_write_attribution_source(in);
	if (rc != STATUS_OK) {
		AParcel_delete(in);
		return fu_android_bluetooth_binder_status_to_error(rc, "getRemoteString", error);
	}

	rc = AIBinder_transact(self->adapter_binder, tx_code, &in, &out, 0);
	if (rc != STATUS_OK || out == NULL) {
		if (out != NULL)
			AParcel_delete(out);
		return fu_android_bluetooth_binder_status_to_error(rc, "getRemoteString", error);
	}
	if (!fu_android_bluetooth_parcel_check_status(out, error)) {
		AParcel_delete(out);
		return FALSE;
	}
	str = fu_android_bluetooth_parcel_read_string(out, &error_local);
	AParcel_delete(out);
	if (error_local != NULL) {
		g_propagate_error(error, g_steal_pointer(&error_local));
		return FALSE;
	}
	*out_str = g_steal_pointer(&str);
	return TRUE;
}

static gboolean
fu_android_bluetooth_device_ensure_name(FuAndroidBluetoothDevice *self, GError **error)
{
	FuDevice *parent;
	g_autofree gchar *name = NULL;

	parent = fu_device_get_parent(FU_DEVICE(self), error);
	if (parent == NULL)
		return FALSE;
	if (!fu_android_bluetooth_device_read_adapter_string(
		self,
		FU_ANDROID_BLUETOOTH_ADAPTER_TX_GET_REMOTE_NAME,
		&name,
		error))
		return FALSE;
	if (name == NULL || name[0] == '\0')
		return TRUE;

	fu_device_set_name(parent, name);
	fu_device_add_instance_str(parent, "NAME", name);
	return fu_device_build_instance_id_full(parent,
						FU_DEVICE_INSTANCE_FLAG_VISIBLE |
						    FU_DEVICE_INSTANCE_FLAG_QUIRKS,
						error,
						"BLUETOOTH",
						"NAME",
						NULL);
}

static gboolean
fu_android_bluetooth_device_ensure_alias(FuAndroidBluetoothDevice *self, GError **error)
{
	FuDevice *parent;
	g_autofree gchar *alias = NULL;

	parent = fu_device_get_parent(FU_DEVICE(self), error);
	if (parent == NULL)
		return FALSE;
	if (!fu_android_bluetooth_device_read_adapter_string(
		self,
		FU_ANDROID_BLUETOOTH_ADAPTER_TX_GET_REMOTE_ALIAS,
		&alias,
		error))
		return FALSE;
	if (alias == NULL || alias[0] == '\0')
		return TRUE;

	fu_device_set_name(parent, alias);
	fu_device_add_instance_str(parent, "ALIAS", alias);
	return fu_device_build_instance_id_full(parent,
						FU_DEVICE_INSTANCE_FLAG_QUIRKS,
						error,
						"BLUETOOTH",
						"ALIAS",
						NULL);
}

static gboolean
fu_android_bluetooth_device_ensure_adapter_battery(FuAndroidBluetoothDevice *self, GError **error)
{
	FuDevice *parent;
	AParcel *in = NULL;
	AParcel *out = NULL;
	int32_t level = -1;
	binder_status_t rc;

	parent = fu_device_get_parent(FU_DEVICE(self), error);
	if (parent == NULL)
		return FALSE;
	if (self->adapter_binder == NULL || self->address == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "Android Bluetooth adapter binder or address not set");
		return FALSE;
	}

	rc = AIBinder_prepareTransaction(self->adapter_binder, &in);
	if (rc != STATUS_OK)
		return fu_android_bluetooth_binder_status_to_error(rc, "getBatteryLevel", error);
	rc = fu_android_bluetooth_parcel_write_device(in, self->address, self->address_type);
	if (rc == STATUS_OK)
		rc = fu_android_bluetooth_parcel_write_attribution_source(in);
	if (rc != STATUS_OK) {
		AParcel_delete(in);
		return fu_android_bluetooth_binder_status_to_error(rc, "getBatteryLevel", error);
	}

	rc = AIBinder_transact(self->adapter_binder,
			       FU_ANDROID_BLUETOOTH_ADAPTER_TX_GET_BATTERY_LEVEL,
			       &in,
			       &out,
			       0);
	if (rc != STATUS_OK || out == NULL) {
		if (out != NULL)
			AParcel_delete(out);
		return fu_android_bluetooth_binder_status_to_error(rc, "getBatteryLevel", error);
	}
	if (!fu_android_bluetooth_parcel_check_status(out, error)) {
		AParcel_delete(out);
		return FALSE;
	}
	rc = AParcel_readInt32(out, &level);
	AParcel_delete(out);
	if (rc != STATUS_OK)
		return fu_android_bluetooth_binder_status_to_error(rc, "getBatteryLevel", error);

	if (level >= 0 && level <= 100)
		fu_device_set_battery_level(parent, (guint)level);
	return TRUE;
}

static gboolean
fu_android_bluetooth_device_gatt_register(FuAndroidBluetoothDevice *self, GError **error)
{
	AParcel *in = NULL;
	AParcel *out = NULL;
	binder_status_t rc;

	if (self->gatt_callback == NULL) {
		self->gatt_cb_ctx = fu_android_bluetooth_device_cb_ctx_new(self);
		self->gatt_callback =
		    AIBinder_new(fu_android_bluetooth_device_get_gatt_cb_class(),
				 fu_android_bluetooth_device_cb_ctx_ref(self->gatt_cb_ctx));
		if (self->gatt_callback == NULL) {
			fu_android_bluetooth_device_cb_ctx_unref(self->gatt_cb_ctx);
			fu_android_bluetooth_device_cb_ctx_detach(&self->gatt_cb_ctx);
			g_set_error_literal(error,
					    FWUPD_ERROR,
					    FWUPD_ERROR_INTERNAL,
					    "failed to allocate IBluetoothGattCallback binder");
			return FALSE;
		}
	}

	rc = AIBinder_prepareTransaction(self->gatt_binder, &in);
	if (rc != STATUS_OK)
		return fu_android_bluetooth_binder_status_to_error(rc, "registerClient", error);

	rc = AParcel_writeStrongBinder(in, self->gatt_callback);
	if (rc == STATUS_OK)
		rc = AParcel_writeBool(in, true); /* eatt_support */
	if (rc == STATUS_OK)
		rc = AParcel_writeInt32(in, FU_ANDROID_BLUETOOTH_TRANSPORT_LE);
	if (rc == STATUS_OK)
		rc = fu_android_bluetooth_parcel_write_attribution_source(in);
	if (rc != STATUS_OK) {
		AParcel_delete(in);
		return fu_android_bluetooth_binder_status_to_error(rc, "registerClient", error);
	}

	fu_android_bluetooth_device_begin_op(self, FU_ANDROID_BLUETOOTH_OP_KIND_REGISTER_CLIENT, 0);
	rc = AIBinder_transact(self->gatt_binder,
			       FU_ANDROID_BLUETOOTH_GATT_TX_REGISTER_CLIENT,
			       &in,
			       &out,
			       0);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_device_clear_op(self);
		if (out != NULL)
			AParcel_delete(out);
		return fu_android_bluetooth_binder_status_to_error(rc, "registerClient", error);
	}
	if (out != NULL) {
		gboolean ok = fu_android_bluetooth_parcel_check_status(out, error);
		AParcel_delete(out);
		if (!ok) {
			fu_android_bluetooth_device_clear_op(self);
			return FALSE;
		}
	}

	return fu_android_bluetooth_device_wait_op(self,
						   FU_ANDROID_BLUETOOTH_TIMEOUT_REGISTER_MS,
						   error);
}

static gboolean
fu_android_bluetooth_device_gatt_connect(FuAndroidBluetoothDevice *self, GError **error)
{
	AParcel *in = NULL;
	AParcel *out = NULL;
	binder_status_t rc;

	rc = AIBinder_prepareTransaction(self->gatt_binder, &in);
	if (rc != STATUS_OK)
		return fu_android_bluetooth_binder_status_to_error(rc, "clientConnect", error);

	rc = AParcel_writeStrongBinder(in, self->gatt_callback);
	if (rc == STATUS_OK)
		rc =
		    fu_android_bluetooth_parcel_write_device(in, self->address, self->address_type);
	if (rc == STATUS_OK)
		rc = fu_android_bluetooth_parcel_write_connection_settings(in);
	if (rc == STATUS_OK)
		rc = fu_android_bluetooth_parcel_write_attribution_source(in);
	if (rc != STATUS_OK) {
		AParcel_delete(in);
		return fu_android_bluetooth_binder_status_to_error(rc, "clientConnect", error);
	}

	fu_android_bluetooth_device_begin_op(self, FU_ANDROID_BLUETOOTH_OP_KIND_CONNECT, 0);
	rc = AIBinder_transact(self->gatt_binder,
			       FU_ANDROID_BLUETOOTH_GATT_TX_CLIENT_CONNECT,
			       &in,
			       &out,
			       0);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_device_clear_op(self);
		if (out != NULL)
			AParcel_delete(out);
		return fu_android_bluetooth_binder_status_to_error(rc, "clientConnect", error);
	}
	if (out != NULL) {
		gboolean ok = fu_android_bluetooth_parcel_check_status(out, error);
		AParcel_delete(out);
		if (!ok) {
			fu_android_bluetooth_device_clear_op(self);
			return FALSE;
		}
	}

	return fu_android_bluetooth_device_wait_op(self,
						   FU_ANDROID_BLUETOOTH_TIMEOUT_CONNECT_MS,
						   error);
}

static gboolean
fu_android_bluetooth_device_gatt_discover_services(FuAndroidBluetoothDevice *self, GError **error)
{
	AParcel *in = NULL;
	AParcel *out = NULL;
	binder_status_t rc;

	rc = AIBinder_prepareTransaction(self->gatt_binder, &in);
	if (rc != STATUS_OK)
		return fu_android_bluetooth_binder_status_to_error(rc, "discoverServices", error);

	rc = AParcel_writeStrongBinder(in, self->gatt_callback);
	if (rc == STATUS_OK)
		rc =
		    fu_android_bluetooth_parcel_write_device(in, self->address, self->address_type);
	if (rc == STATUS_OK)
		rc = fu_android_bluetooth_parcel_write_attribution_source(in);
	if (rc != STATUS_OK) {
		AParcel_delete(in);
		return fu_android_bluetooth_binder_status_to_error(rc, "discoverServices", error);
	}

	fu_android_bluetooth_device_begin_op(self,
					     FU_ANDROID_BLUETOOTH_OP_KIND_DISCOVER_SERVICES,
					     0);
	rc = AIBinder_transact(self->gatt_binder,
			       FU_ANDROID_BLUETOOTH_GATT_TX_DISCOVER_SERVICES,
			       &in,
			       &out,
			       0);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_device_clear_op(self);
		if (out != NULL)
			AParcel_delete(out);
		return fu_android_bluetooth_binder_status_to_error(rc, "discoverServices", error);
	}
	if (out != NULL) {
		gboolean ok = fu_android_bluetooth_parcel_check_status(out, error);
		AParcel_delete(out);
		if (!ok) {
			fu_android_bluetooth_device_clear_op(self);
			return FALSE;
		}
	}

	return fu_android_bluetooth_device_wait_op(self,
						   FU_ANDROID_BLUETOOTH_TIMEOUT_DISCOVER_MS,
						   error);
}

static void
fu_android_bluetooth_device_gatt_disconnect(FuAndroidBluetoothDevice *self)
{
	gboolean was_connected;
	gboolean was_registered;
	AIBinder *gatt_callback;
	g_autoptr(GArray) channels = NULL;

	/*
	 * Detach the callback context first so any in-flight Binder worker
	 * finishes and all future late replies from this session are dropped.
	 */
	fu_android_bluetooth_device_cb_ctx_detach(&self->gatt_cb_ctx);

	g_mutex_lock(&self->op_lock);
	channels = fu_android_bluetooth_device_take_all_notify_channels_locked(self);
	was_connected = self->connected;
	was_registered = self->registered;
	self->connected = FALSE;
	self->registered = FALSE;
	self->pending_op = FU_ANDROID_BLUETOOTH_OP_KIND_NONE;
	g_mutex_unlock(&self->op_lock);

	fu_android_bluetooth_device_close_notify_channels(channels);

	gatt_callback = g_steal_pointer(&self->gatt_callback);
	if (self->gatt_binder == NULL || gatt_callback == NULL) {
		if (gatt_callback != NULL)
			AIBinder_decStrong(gatt_callback);
		return;
	}

	if (was_connected && self->address != NULL) {
		AParcel *in = NULL;
		AParcel *out = NULL;
		if (AIBinder_prepareTransaction(self->gatt_binder, &in) == STATUS_OK) {
			binder_status_t rc = AParcel_writeStrongBinder(in, gatt_callback);
			if (rc == STATUS_OK) {
				rc = fu_android_bluetooth_parcel_write_device(in,
									      self->address,
									      self->address_type);
			}
			if (rc == STATUS_OK)
				rc = fu_android_bluetooth_parcel_write_attribution_source(in);
			if (rc == STATUS_OK) {
				AIBinder_transact(self->gatt_binder,
						  FU_ANDROID_BLUETOOTH_GATT_TX_CLIENT_DISCONNECT,
						  &in,
						  &out,
						  0);
				if (out != NULL)
					AParcel_delete(out);
			} else {
				AParcel_delete(in);
			}
		}
	}

	if (was_registered) {
		AParcel *in = NULL;
		AParcel *out = NULL;
		if (AIBinder_prepareTransaction(self->gatt_binder, &in) == STATUS_OK) {
			binder_status_t rc = AParcel_writeStrongBinder(in, gatt_callback);
			if (rc == STATUS_OK)
				rc = fu_android_bluetooth_parcel_write_attribution_source(in);
			if (rc == STATUS_OK) {
				AIBinder_transact(self->gatt_binder,
						  FU_ANDROID_BLUETOOTH_GATT_TX_UNREGISTER_CLIENT,
						  &in,
						  &out,
						  0);
				if (out != NULL)
					AParcel_delete(out);
			} else {
				AParcel_delete(in);
			}
		}
	}

	AIBinder_decStrong(gatt_callback);
}

static gboolean
fu_android_bluetooth_device_ensure_connected(FuAndroidBluetoothDevice *self, GError **error)
{
	if (self->gatt_binder == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "Android Bluetooth GATT client is not connected");
		return FALSE;
	}
	if (self->gatt_callback != NULL && fu_android_bluetooth_device_is_connected(self))
		return TRUE;

	if (self->gatt_needs_reconnect && self->address != NULL) {
		g_debug("re-establishing Android Bluetooth GATT session after timeout");
		self->gatt_needs_reconnect = FALSE;
		if (!fu_android_bluetooth_device_gatt_register(self, error) ||
		    !fu_android_bluetooth_device_gatt_connect(self, error) ||
		    !fu_android_bluetooth_device_gatt_discover_services(self, error) ||
		    !fu_android_bluetooth_device_ensure_gatt_interfaces(self, TRUE, error)) {
			fu_android_bluetooth_device_gatt_disconnect(self);
			self->gatt_needs_reconnect = TRUE;
			return FALSE;
		}
		return TRUE;
	}

	g_set_error_literal(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "Android Bluetooth GATT client is not connected");
	return FALSE;
}

static GByteArray *
fu_android_bluetooth_device_read(FuBluetoothProxy *device_proxy, const gchar *uuid, GError **error)
{
	FuAndroidBluetoothDevice *self = FU_ANDROID_BLUETOOTH_DEVICE(device_proxy);
	FuAndroidBluetoothDeviceUuidItem *item;
	gint32 handle;
	AParcel *in = NULL;
	AParcel *out = NULL;
	binder_status_t rc;
	g_autofree gchar *title = NULL;
	g_autoptr(GByteArray) buf = NULL;

	if (!fu_android_bluetooth_device_ensure_connected(self, error))
		return NULL;

	g_mutex_lock(&self->op_lock);
	item = fu_android_bluetooth_device_get_uuid_item_locked(self, uuid, error);
	if (item == NULL) {
		g_mutex_unlock(&self->op_lock);
		return NULL;
	}
	handle = item->handle;
	g_mutex_unlock(&self->op_lock);

	rc = AIBinder_prepareTransaction(self->gatt_binder, &in);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_binder_status_to_error(rc, "readCharacteristic", error);
		return NULL;
	}
	rc = AParcel_writeStrongBinder(in, self->gatt_callback);
	if (rc == STATUS_OK)
		rc =
		    fu_android_bluetooth_parcel_write_device(in, self->address, self->address_type);
	if (rc == STATUS_OK)
		rc = AParcel_writeInt32(in, handle);
	if (rc == STATUS_OK)
		rc = AParcel_writeInt32(in, FU_ANDROID_BLUETOOTH_GATT_AUTH_NONE);
	if (rc == STATUS_OK)
		rc = fu_android_bluetooth_parcel_write_attribution_source(in);
	if (rc != STATUS_OK) {
		AParcel_delete(in);
		fu_android_bluetooth_binder_status_to_error(rc, "readCharacteristic", error);
		return NULL;
	}

	fu_android_bluetooth_device_begin_op(self, FU_ANDROID_BLUETOOTH_OP_KIND_READ_CHAR, handle);
	rc = AIBinder_transact(self->gatt_binder,
			       FU_ANDROID_BLUETOOTH_GATT_TX_READ_CHARACTERISTIC,
			       &in,
			       &out,
			       0);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_device_clear_op(self);
		if (out != NULL)
			AParcel_delete(out);
		fu_android_bluetooth_binder_status_to_error(rc, "readCharacteristic", error);
		return NULL;
	}
	if (out != NULL) {
		gboolean ok = fu_android_bluetooth_parcel_check_status(out, error);
		AParcel_delete(out);
		if (!ok) {
			fu_android_bluetooth_device_clear_op(self);
			return NULL;
		}
	}

	if (!fu_android_bluetooth_device_wait_op(self,
						 FU_ANDROID_BLUETOOTH_TIMEOUT_GATT_IO_MS,
						 error))
		return NULL;

	g_mutex_lock(&self->op_lock);
	buf = (self->op_data != NULL) ? g_steal_pointer(&self->op_data) : g_byte_array_new();
	g_mutex_unlock(&self->op_lock);

	title = g_strdup_printf("ReadCharacteristic[%s]", uuid);
	fu_dump_raw(G_LOG_DOMAIN, title, buf->data, buf->len);
	return g_steal_pointer(&buf);
}

static gboolean
fu_android_bluetooth_device_write(FuBluetoothProxy *device_proxy,
				  const gchar *uuid,
				  GByteArray *buf,
				  GError **error)
{
	FuAndroidBluetoothDevice *self = FU_ANDROID_BLUETOOTH_DEVICE(device_proxy);
	FuAndroidBluetoothDeviceUuidItem *item;
	gint32 handle;
	gint32 properties;
	gint32 item_write_type;
	AParcel *in = NULL;
	AParcel *out = NULL;
	int32_t ret_status = 0;
	gint32 write_type;
	binder_status_t rc;
	g_autofree gchar *title = NULL;

	if (!fu_android_bluetooth_device_ensure_connected(self, error))
		return FALSE;

	g_mutex_lock(&self->op_lock);
	item = fu_android_bluetooth_device_get_uuid_item_locked(self, uuid, error);
	if (item == NULL) {
		g_mutex_unlock(&self->op_lock);
		return FALSE;
	}
	handle = item->handle;
	properties = item->properties;
	item_write_type = item->write_type;
	g_mutex_unlock(&self->op_lock);

	title = g_strdup_printf("WriteCharacteristic[%s]", uuid);
	fu_dump_raw(G_LOG_DOMAIN, title, buf->data, buf->len);

	/* prefer write-with-response when supported, otherwise use characteristic write_type */
	if ((properties & FU_ANDROID_BLUETOOTH_GATT_PROP_WRITE) != 0)
		write_type = FU_ANDROID_BLUETOOTH_GATT_WRITE_TYPE_DEFAULT;
	else if (item_write_type != 0)
		write_type = item_write_type;
	else
		write_type = FU_ANDROID_BLUETOOTH_GATT_WRITE_TYPE_NO_RESPONSE;

	rc = AIBinder_prepareTransaction(self->gatt_binder, &in);
	if (rc != STATUS_OK)
		return fu_android_bluetooth_binder_status_to_error(rc,
								   "writeCharacteristic",
								   error);

	rc = AParcel_writeStrongBinder(in, self->gatt_callback);
	if (rc == STATUS_OK)
		rc =
		    fu_android_bluetooth_parcel_write_device(in, self->address, self->address_type);
	if (rc == STATUS_OK)
		rc = AParcel_writeInt32(in, handle);
	if (rc == STATUS_OK)
		rc = AParcel_writeInt32(in, write_type);
	if (rc == STATUS_OK)
		rc = AParcel_writeInt32(in, FU_ANDROID_BLUETOOTH_GATT_AUTH_NONE);
	if (rc == STATUS_OK)
		rc = fu_android_bluetooth_parcel_write_byte_array(in, buf);
	if (rc == STATUS_OK)
		rc = fu_android_bluetooth_parcel_write_attribution_source(in);
	if (rc != STATUS_OK) {
		AParcel_delete(in);
		return fu_android_bluetooth_binder_status_to_error(rc,
								   "writeCharacteristic",
								   error);
	}

	fu_android_bluetooth_device_begin_op(self, FU_ANDROID_BLUETOOTH_OP_KIND_WRITE_CHAR, handle);
	rc = AIBinder_transact(self->gatt_binder,
			       FU_ANDROID_BLUETOOTH_GATT_TX_WRITE_CHARACTERISTIC,
			       &in,
			       &out,
			       0);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_device_clear_op(self);
		if (out != NULL)
			AParcel_delete(out);
		return fu_android_bluetooth_binder_status_to_error(rc,
								   "writeCharacteristic",
								   error);
	}
	if (out != NULL) {
		gboolean ok = fu_android_bluetooth_parcel_check_status(out, error);
		if (ok && AParcel_readInt32(out, &ret_status) != STATUS_OK) {
			AParcel_delete(out);
			fu_android_bluetooth_device_clear_op(self);
			g_set_error_literal(error,
					    FWUPD_ERROR,
					    FWUPD_ERROR_INTERNAL,
					    "failed to read writeCharacteristic return status");
			return FALSE;
		}
		AParcel_delete(out);
		if (!ok) {
			fu_android_bluetooth_device_clear_op(self);
			return FALSE;
		}
		if (ret_status != FU_ANDROID_BLUETOOTH_GATT_STATUS_SUCCESS) {
			fu_android_bluetooth_device_clear_op(self);
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_WRITE,
				    "writeCharacteristic rejected with status %d",
				    (gint)ret_status);
			return FALSE;
		}
	}

	return fu_android_bluetooth_device_wait_op(self,
						   FU_ANDROID_BLUETOOTH_TIMEOUT_GATT_IO_MS,
						   error);
}

static gboolean
fu_android_bluetooth_device_write_descriptor(FuAndroidBluetoothDevice *self,
					     gint32 handle,
					     const guint8 *data,
					     gsize datasz,
					     GError **error)
{
	AParcel *in = NULL;
	AParcel *out = NULL;
	int32_t ret_status = 0;
	binder_status_t rc;
	g_autoptr(GByteArray) buf = g_byte_array_sized_new((guint)datasz);

	g_byte_array_append(buf, data, (guint)datasz);

	rc = AIBinder_prepareTransaction(self->gatt_binder, &in);
	if (rc != STATUS_OK)
		return fu_android_bluetooth_binder_status_to_error(rc, "writeDescriptor", error);

	rc = AParcel_writeStrongBinder(in, self->gatt_callback);
	if (rc == STATUS_OK)
		rc =
		    fu_android_bluetooth_parcel_write_device(in, self->address, self->address_type);
	if (rc == STATUS_OK)
		rc = AParcel_writeInt32(in, handle);
	if (rc == STATUS_OK)
		rc = AParcel_writeInt32(in, FU_ANDROID_BLUETOOTH_GATT_AUTH_NONE);
	if (rc == STATUS_OK)
		rc = fu_android_bluetooth_parcel_write_byte_array(in, buf);
	if (rc == STATUS_OK)
		rc = fu_android_bluetooth_parcel_write_attribution_source(in);
	if (rc != STATUS_OK) {
		AParcel_delete(in);
		return fu_android_bluetooth_binder_status_to_error(rc, "writeDescriptor", error);
	}

	fu_android_bluetooth_device_begin_op(self, FU_ANDROID_BLUETOOTH_OP_KIND_WRITE_DESC, handle);
	rc = AIBinder_transact(self->gatt_binder,
			       FU_ANDROID_BLUETOOTH_GATT_TX_WRITE_DESCRIPTOR,
			       &in,
			       &out,
			       0);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_device_clear_op(self);
		if (out != NULL)
			AParcel_delete(out);
		return fu_android_bluetooth_binder_status_to_error(rc, "writeDescriptor", error);
	}
	if (out != NULL) {
		gboolean ok = fu_android_bluetooth_parcel_check_status(out, error);
		if (ok && AParcel_readInt32(out, &ret_status) != STATUS_OK) {
			AParcel_delete(out);
			fu_android_bluetooth_device_clear_op(self);
			g_set_error_literal(error,
					    FWUPD_ERROR,
					    FWUPD_ERROR_INTERNAL,
					    "failed to read writeDescriptor return status");
			return FALSE;
		}
		AParcel_delete(out);
		if (!ok) {
			fu_android_bluetooth_device_clear_op(self);
			return FALSE;
		}
		if (ret_status != FU_ANDROID_BLUETOOTH_GATT_STATUS_SUCCESS) {
			fu_android_bluetooth_device_clear_op(self);
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_WRITE,
				    "writeDescriptor rejected with status %d",
				    (gint)ret_status);
			return FALSE;
		}
	}

	return fu_android_bluetooth_device_wait_op(self,
						   FU_ANDROID_BLUETOOTH_TIMEOUT_GATT_IO_MS,
						   error);
}

static gboolean
fu_android_bluetooth_device_register_notification(FuAndroidBluetoothDevice *self,
						  gint32 handle,
						  gboolean enable,
						  GError **error)
{
	AParcel *in = NULL;
	AParcel *out = NULL;
	binder_status_t rc;

	rc = AIBinder_prepareTransaction(self->gatt_binder, &in);
	if (rc != STATUS_OK) {
		return fu_android_bluetooth_binder_status_to_error(rc,
								   "registerForNotification",
								   error);
	}
	rc = AParcel_writeStrongBinder(in, self->gatt_callback);
	if (rc == STATUS_OK)
		rc =
		    fu_android_bluetooth_parcel_write_device(in, self->address, self->address_type);
	if (rc == STATUS_OK)
		rc = AParcel_writeInt32(in, handle);
	if (rc == STATUS_OK)
		rc = AParcel_writeBool(in, enable ? true : false);
	if (rc == STATUS_OK)
		rc = fu_android_bluetooth_parcel_write_attribution_source(in);
	if (rc != STATUS_OK) {
		AParcel_delete(in);
		return fu_android_bluetooth_binder_status_to_error(rc,
								   "registerForNotification",
								   error);
	}

	rc = AIBinder_transact(self->gatt_binder,
			       FU_ANDROID_BLUETOOTH_GATT_TX_REGISTER_NOTIFICATION,
			       &in,
			       &out,
			       0);
	if (rc != STATUS_OK) {
		if (out != NULL)
			AParcel_delete(out);
		return fu_android_bluetooth_binder_status_to_error(rc,
								   "registerForNotification",
								   error);
	}
	if (out != NULL) {
		gboolean ok = fu_android_bluetooth_parcel_check_status(out, error);
		AParcel_delete(out);
		if (!ok)
			return FALSE;
	}
	return TRUE;
}

static gboolean
fu_android_bluetooth_device_notify_start(FuBluetoothProxy *device_proxy,
					 const gchar *uuid,
					 GError **error)
{
	FuAndroidBluetoothDevice *self = FU_ANDROID_BLUETOOTH_DEVICE(device_proxy);
	FuAndroidBluetoothDeviceUuidItem *item;
	gint32 handle;
	gint32 cccd_handle;
	gint32 properties;

	if (!fu_android_bluetooth_device_ensure_connected(self, error))
		return FALSE;

	g_mutex_lock(&self->op_lock);
	item = fu_android_bluetooth_device_get_uuid_item_locked(self, uuid, error);
	if (item == NULL) {
		g_mutex_unlock(&self->op_lock);
		return FALSE;
	}
	handle = item->handle;
	cccd_handle = item->cccd_handle;
	properties = item->properties;
	g_mutex_unlock(&self->op_lock);

	if (!fu_android_bluetooth_device_register_notification(self, handle, TRUE, error))
		return FALSE;

	if (cccd_handle > 0) {
		guint8 cccd_val[2] = {0x01, 0x00};
		if ((properties & FU_ANDROID_BLUETOOTH_GATT_PROP_NOTIFY) == 0 &&
		    (properties & FU_ANDROID_BLUETOOTH_GATT_PROP_INDICATE) != 0)
			cccd_val[0] = 0x02;
		if (!fu_android_bluetooth_device_write_descriptor(self,
								  cccd_handle,
								  cccd_val,
								  sizeof(cccd_val),
								  error)) {
			if (self->gatt_callback != NULL &&
			    fu_android_bluetooth_device_is_connected(self)) {
				fu_android_bluetooth_device_register_notification(self,
										  handle,
										  FALSE,
										  NULL);
			}
			return FALSE;
		}
	}

	g_mutex_lock(&self->op_lock);
	item = fu_android_bluetooth_device_get_uuid_item_locked(self, uuid, NULL);
	if (item != NULL)
		item->notify_enabled = TRUE;
	g_mutex_unlock(&self->op_lock);
	return TRUE;
}

static gboolean
fu_android_bluetooth_device_notify_stop(FuBluetoothProxy *device_proxy,
					const gchar *uuid,
					GError **error)
{
	FuAndroidBluetoothDevice *self = FU_ANDROID_BLUETOOTH_DEVICE(device_proxy);
	FuAndroidBluetoothDeviceUuidItem *item;
	FuAndroidBluetoothNotifyChannel chan = {.source = NULL, .fd = -1};
	gint32 handle;
	gint32 cccd_handle;
	gboolean connected;
	g_autoptr(GError) error_cccd = NULL;
	g_autoptr(GError) error_reg = NULL;

	g_mutex_lock(&self->op_lock);
	item = fu_android_bluetooth_device_get_uuid_item_locked(self, uuid, error);
	if (item == NULL) {
		g_mutex_unlock(&self->op_lock);
		return FALSE;
	}
	handle = item->handle;
	cccd_handle = item->cccd_handle;
	fu_android_bluetooth_device_take_notify_channel_locked(item, &chan);
	item->notify_enabled = FALSE;
	connected = self->connected;
	g_mutex_unlock(&self->op_lock);

	fu_android_bluetooth_device_notify_channel_close(&chan);

	if (self->gatt_binder == NULL || self->gatt_callback == NULL || !connected)
		return TRUE;

	if (cccd_handle > 0) {
		const guint8 cccd_val[2] = {0x00, 0x00};
		if (!fu_android_bluetooth_device_write_descriptor(self,
								  cccd_handle,
								  cccd_val,
								  sizeof(cccd_val),
								  &error_cccd)) {
			g_debug("failed to clear CCCD for %s: %s", uuid, error_cccd->message);
		}
	}

	/* always perform local Binder unregistration even if CCCD clear failed */
	if (self->gatt_callback != NULL && fu_android_bluetooth_device_is_connected(self)) {
		fu_android_bluetooth_device_register_notification(self, handle, FALSE, &error_reg);
	}

	if (error_cccd != NULL) {
		g_propagate_error(error, g_steal_pointer(&error_cccd));
		return FALSE;
	}
	if (error_reg != NULL) {
		g_propagate_error(error, g_steal_pointer(&error_reg));
		return FALSE;
	}
	return TRUE;
}

static FuIOChannel *
fu_android_bluetooth_device_aquire_notify(FuBluetoothProxy *device_proxy,
					  const gchar *uuid,
					  gint32 *mtu,
					  GError **error)
{
	FuAndroidBluetoothDevice *self = FU_ANDROID_BLUETOOTH_DEVICE(device_proxy);
	GMainContext *main_ctx = fu_android_bluetooth_device_get_main_context(self);
	FuAndroidBluetoothDeviceUuidItem *item;
	gint fds[2] = {-1, -1};
	gboolean has_existing = FALSE;
	gboolean is_stale = FALSE;
	gint32 cur_mtu;
	g_autoptr(FuIOChannel) io = NULL;

	if (!fu_android_bluetooth_device_ensure_connected(self, error))
		return NULL;

	/* if a previous consumer already closed its peer, finish cleaning it up first */
	g_mutex_lock(&self->op_lock);
	item = fu_android_bluetooth_device_get_uuid_item_locked(self, uuid, error);
	if (item == NULL) {
		g_mutex_unlock(&self->op_lock);
		return NULL;
	}
	if (item->notify_fd >= 0) {
		struct pollfd pfd = {
		    .fd = item->notify_fd,
		    .events = POLLHUP | POLLERR,
		    .revents = 0,
		};
		has_existing = TRUE;
		is_stale =
		    poll(&pfd, 1, 0) > 0 && (pfd.revents & (POLLHUP | POLLERR | POLLNVAL)) != 0;
	}
	g_mutex_unlock(&self->op_lock);

	if (has_existing) {
		if (!is_stale) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_BUSY,
				    "notification channel already acquired for %s",
				    uuid);
			return NULL;
		}
		{
			g_autoptr(GError) error_local = NULL;
			if (!fu_android_bluetooth_device_notify_stop(device_proxy,
								     uuid,
								     &error_local)) {
				g_debug("failed to clean up stale notify channel for %s: %s",
					uuid,
					error_local->message);
			}
		}
		/* re-validate connection in case cleanup triggered timeout teardown */
		if (!fu_android_bluetooth_device_ensure_connected(self, error))
			return NULL;
	}

	/*
	 * Create and install the SEQPACKET channel before enabling remote
	 * notifications so the first packet cannot be dropped.
	 */
	if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, fds) < 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "failed to create notification socketpair: %s",
			    fwupd_strerror(errno));
		return NULL;
	}

	g_mutex_lock(&self->op_lock);
	item = fu_android_bluetooth_device_get_uuid_item_locked(self, uuid, error);
	if (item == NULL) {
		g_mutex_unlock(&self->op_lock);
		close(fds[0]);
		close(fds[1]);
		return NULL;
	}
	if (item->notify_fd >= 0) {
		g_mutex_unlock(&self->op_lock);
		close(fds[0]);
		close(fds[1]);
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_BUSY,
			    "notification channel already acquired for %s",
			    uuid);
		return NULL;
	}
	item->notify_fd = fds[1];
	item->notify_source = NULL;
	g_mutex_unlock(&self->op_lock);

	if (!fu_android_bluetooth_device_notify_start(device_proxy, uuid, error)) {
		FuAndroidBluetoothNotifyChannel chan = {.source = NULL, .fd = -1};
		close(fds[0]);
		/* gatt_disconnect() on timeout may already have closed item->notify_fd */
		g_mutex_lock(&self->op_lock);
		item = fu_android_bluetooth_device_get_uuid_item_locked(self, uuid, NULL);
		if (item != NULL && item->notify_fd == fds[1])
			fu_android_bluetooth_device_take_notify_channel_locked(item, &chan);
		g_mutex_unlock(&self->op_lock);
		fu_android_bluetooth_device_notify_channel_close(&chan);
		return NULL;
	}

	g_mutex_lock(&self->op_lock);
	item = fu_android_bluetooth_device_get_uuid_item_locked(self, uuid, NULL);
	if (!self->connected || item == NULL || item->notify_fd != fds[1]) {
		g_mutex_unlock(&self->op_lock);
		close(fds[0]);
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_TIMED_OUT,
			    "Android Bluetooth device disconnected while acquiring notify for %s",
			    uuid);
		return NULL;
	}
	item->notify_source =
	    fu_android_bluetooth_device_notify_watch_new(self, item->uuid, item->notify_fd);
	g_source_attach(item->notify_source, main_ctx);
	cur_mtu = self->mtu;
	g_mutex_unlock(&self->op_lock);

	io = fu_io_channel_unix_new(fds[0]);
	if (mtu != NULL) {
		*mtu = (cur_mtu > FU_ANDROID_BLUETOOTH_ATT_HDR_SZ)
			   ? (cur_mtu - FU_ANDROID_BLUETOOTH_ATT_HDR_SZ)
			   : (FU_ANDROID_BLUETOOTH_DEFAULT_MTU - FU_ANDROID_BLUETOOTH_ATT_HDR_SZ);
	}
	return g_steal_pointer(&io);
}

static FuIOChannel *
fu_android_bluetooth_device_aquire_write(FuBluetoothProxy *device_proxy,
					 const gchar *uuid,
					 gint32 *mtu,
					 GError **error)
{
	g_set_error_literal(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "AcquireWrite is not supported on Android Bluetooth");
	return NULL;
}

static gboolean
fu_android_bluetooth_device_ensure_gatt_interfaces(FuAndroidBluetoothDevice *self,
						   gboolean replace_uuids,
						   GError **error)
{
	FuDevice *parent;
	guint valid = 0;
	g_autoptr(GPtrArray) services = NULL;
	g_autoptr(GPtrArray) new_uuids = g_ptr_array_new_with_free_func(
	    (GDestroyNotify)fu_android_bluetooth_device_uuid_item_free);
	g_autoptr(GPtrArray) old_uuids = NULL;

	parent = fu_device_get_parent(FU_DEVICE(self), error);
	if (parent == NULL)
		return FALSE;

	g_mutex_lock(&self->op_lock);
	if (self->discovered_services != NULL)
		services = g_ptr_array_ref(self->discovered_services);
	g_mutex_unlock(&self->op_lock);

	if (services == NULL || services->len == 0) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "no GATT services discovered");
		return FALSE;
	}

	for (guint i = 0; i < services->len; i++) {
		FuAndroidBluetoothGattService *svc = g_ptr_array_index(services, i);

		if (svc->uuid != NULL) {
			fu_device_add_instance_str(parent, "\\GATT", svc->uuid);
			if (!fu_device_build_instance_id_full(parent,
							      FU_DEVICE_INSTANCE_FLAG_QUIRKS,
							      error,
							      "BLUETOOTH",
							      "GATT",
							      NULL)) {
				g_prefix_error(error, "failed to register %s service: ", svc->uuid);
				return FALSE;
			}
			valid += 1;
		}
		if (svc->characteristics == NULL)
			continue;
		for (guint j = 0; j < svc->characteristics->len; j++) {
			FuAndroidBluetoothGattChar *ch = g_ptr_array_index(svc->characteristics, j);
			if (ch->uuid == NULL)
				continue;
			fu_android_bluetooth_device_uuid_array_add(new_uuids,
								   ch->uuid,
								   ch->handle,
								   ch->cccd_handle,
								   ch->properties,
								   ch->write_type);
			valid += 1;
		}
	}

	if (valid == 0) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "no supported GATT characteristic or service");
		return FALSE;
	}

	g_mutex_lock(&self->op_lock);
	if (replace_uuids && !self->connected) {
		g_mutex_unlock(&self->op_lock);
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_TIMED_OUT,
				    "Android Bluetooth device disconnected during GATT reconnect");
		return FALSE;
	}
	if (replace_uuids) {
		old_uuids = self->uuids;
		self->uuids = g_steal_pointer(&new_uuids);
	} else {
		for (guint i = 0; i < new_uuids->len; i++) {
			FuAndroidBluetoothDeviceUuidItem *item = g_ptr_array_index(new_uuids, i);
			fu_android_bluetooth_device_uuid_array_add(self->uuids,
								   item->uuid,
								   item->handle,
								   item->cccd_handle,
								   item->properties,
								   item->write_type);
		}
	}
	g_mutex_unlock(&self->op_lock);
	return TRUE;
}

static gboolean
fu_android_bluetooth_device_ensure_pnp_id(FuAndroidBluetoothDevice *self, GError **error)
{
	FuDevice *parent;
	g_autofree gchar *modalias = NULL;
	g_autoptr(GByteArray) buf = NULL;

	parent = fu_device_get_parent(FU_DEVICE(self), error);
	if (parent == NULL)
		return FALSE;
	if (!fu_android_bluetooth_device_has_uuid(self, FU_BLUETOOTH_DEVICE_UUID_DI_PNP_UID))
		return TRUE;

	buf = fu_android_bluetooth_device_read(FU_BLUETOOTH_PROXY(self),
					       FU_BLUETOOTH_DEVICE_UUID_DI_PNP_UID,
					       error);
	if (buf == NULL)
		return FALSE;
	modalias = fu_android_bluetooth_pnp_id_to_modalias(buf->data, buf->len, error);
	if (modalias == NULL)
		return FALSE;
	fu_bluetooth_device_set_modalias(FU_BLUETOOTH_DEVICE(parent), modalias);
	return TRUE;
}

static gboolean
fu_android_bluetooth_device_ensure_battery(FuAndroidBluetoothDevice *self, GError **error)
{
	FuDevice *parent;

	parent = fu_device_get_parent(FU_DEVICE(self), error);
	if (parent == NULL)
		return FALSE;

	/* read standard Battery Level characteristic (0x2A19) when present */
	if (fu_android_bluetooth_device_has_uuid(self, FU_ANDROID_BLUETOOTH_UUID_BATTERY_LEVEL)) {
		g_autoptr(GError) error_local = NULL;
		g_autoptr(GByteArray) buf =
		    fu_android_bluetooth_device_read(FU_BLUETOOTH_PROXY(self),
						     FU_ANDROID_BLUETOOTH_UUID_BATTERY_LEVEL,
						     &error_local);
		if (buf != NULL && buf->len >= 1 && buf->data[0] <= 100) {
			fu_device_set_battery_level(parent, buf->data[0]);
			return TRUE;
		}
		if (error_local != NULL)
			g_debug("failed to read battery characteristic: %s", error_local->message);
	}

	/* fall back to adapter-cached battery level */
	return fu_android_bluetooth_device_ensure_adapter_battery(self, error);
}

static gboolean
fu_android_bluetooth_device_probe(FuDevice *device, GError **error)
{
	FuAndroidBluetoothDevice *self = FU_ANDROID_BLUETOOTH_DEVICE(device);
	FuDevice *parent;
	g_autoptr(GError) error_local = NULL;

	self->probe_failed = TRUE;
	parent = fu_device_get_parent(FU_DEVICE(self), error);
	if (parent == NULL)
		return FALSE;
	if (self->address == NULL || self->gatt_binder == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "Android Bluetooth address or GATT binder not set");
		return FALSE;
	}

	fu_device_set_logical_id(FU_DEVICE(self), self->address);
	fu_device_set_physical_id(FU_DEVICE(self), "android-bluetooth");

	/* apply default 20% BLE battery threshold before quirks can override it */
	if (fu_device_get_battery_threshold(parent) == FWUPD_BATTERY_LEVEL_INVALID)
		fu_device_set_battery_threshold(parent,
						FU_ANDROID_BLUETOOTH_DEFAULT_BATTERY_THRESH);

	if (!fu_android_bluetooth_device_ensure_name(self, &error_local)) {
		g_debug("failed to get remote name: %s", error_local->message);
		g_clear_error(&error_local);
	}
	if (!fu_android_bluetooth_device_ensure_alias(self, &error_local)) {
		g_debug("failed to get remote alias: %s", error_local->message);
		g_clear_error(&error_local);
	}

	if (!fu_android_bluetooth_device_gatt_register(self, error) ||
	    !fu_android_bluetooth_device_gatt_connect(self, error) ||
	    !fu_android_bluetooth_device_gatt_discover_services(self, error) ||
	    !fu_android_bluetooth_device_ensure_gatt_interfaces(self, FALSE, error)) {
		fu_android_bluetooth_device_gatt_disconnect(self);
		return FALSE;
	}

	if (!fu_android_bluetooth_device_ensure_pnp_id(self, &error_local)) {
		g_debug("failed to read PnP ID modalias: %s", error_local->message);
		g_clear_error(&error_local);
	}
	if (!fu_android_bluetooth_device_ensure_battery(self, &error_local)) {
		g_debug("failed to get battery level: %s", error_local->message);
		g_clear_error(&error_local);
	}

	/*
	 * Reject probe if the peripheral actually disconnected during optional
	 * metadata reads; allow probe to succeed if we intentionally tore down
	 * the GATT client after a read timeout so later I/O can reconnect.
	 */
	if (!fu_android_bluetooth_device_is_connected(self) && !self->gatt_needs_reconnect) {
		fu_android_bluetooth_device_gatt_disconnect(self);
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_FOUND,
				    "Android Bluetooth device disconnected during probe");
		return FALSE;
	}

	self->probe_failed = FALSE;
	return TRUE;
}

static void
fu_android_bluetooth_device_to_string(FuDevice *device, guint idt, GString *str)
{
	FuAndroidBluetoothDevice *self = FU_ANDROID_BLUETOOTH_DEVICE(device);

	g_mutex_lock(&self->op_lock);
	fwupd_codec_string_append_int(str, idt, "Mtu", self->mtu);
	for (guint i = 0; i < self->uuids->len; i++) {
		FuAndroidBluetoothDeviceUuidItem *item = g_ptr_array_index(self->uuids, i);
		g_autofree gchar *val = g_strdup_printf("0x%x", (guint)item->handle);
		fwupd_codec_string_append(str, idt + 1, item->uuid, val);
	}
	g_mutex_unlock(&self->op_lock);
}

static void
fu_android_bluetooth_device_incorporate(FuDevice *device, FuDevice *donor)
{
	FuAndroidBluetoothDevice *self = FU_ANDROID_BLUETOOTH_DEVICE(device);
	FuAndroidBluetoothDevice *udonor = FU_ANDROID_BLUETOOTH_DEVICE(donor);
	gint32 donor_mtu;
	g_autofree gchar *donor_address = NULL;
	g_autoptr(GPtrArray) donor_uuids = g_ptr_array_new_with_free_func(
	    (GDestroyNotify)fu_android_bluetooth_device_uuid_item_free);

	g_return_if_fail(FU_IS_ANDROID_BLUETOOTH_DEVICE(device));
	g_return_if_fail(FU_IS_ANDROID_BLUETOOTH_DEVICE(donor));
	if (self == udonor)
		return;

	g_mutex_lock(&udonor->op_lock);
	donor_mtu = udonor->mtu;
	donor_address = g_strdup(udonor->address);
	for (guint i = 0; i < udonor->uuids->len; i++) {
		FuAndroidBluetoothDeviceUuidItem *item = g_ptr_array_index(udonor->uuids, i);
		fu_android_bluetooth_device_uuid_array_add(donor_uuids,
							   item->uuid,
							   item->handle,
							   item->cccd_handle,
							   item->properties,
							   item->write_type);
	}
	g_mutex_unlock(&udonor->op_lock);

	g_mutex_lock(&self->op_lock);
	for (guint i = 0; i < donor_uuids->len; i++) {
		FuAndroidBluetoothDeviceUuidItem *item = g_ptr_array_index(donor_uuids, i);
		fu_android_bluetooth_device_uuid_array_add(self->uuids,
							   item->uuid,
							   item->handle,
							   item->cccd_handle,
							   item->properties,
							   item->write_type);
	}
	if (self->address == NULL && donor_address != NULL) {
		self->address = g_steal_pointer(&donor_address);
		self->address_type = udonor->address_type;
	}
	if (donor_mtu > FU_ANDROID_BLUETOOTH_ATT_HDR_SZ)
		self->mtu = donor_mtu;
	g_mutex_unlock(&self->op_lock);

	if (self->adapter_binder == NULL && udonor->adapter_binder != NULL) {
		AIBinder_incStrong(udonor->adapter_binder);
		self->adapter_binder = udonor->adapter_binder;
	}
	if (self->gatt_binder == NULL && udonor->gatt_binder != NULL) {
		AIBinder_incStrong(udonor->gatt_binder);
		self->gatt_binder = udonor->gatt_binder;
	}
}

static gchar *
fu_android_bluetooth_device_convert_version(FuDevice *device, guint64 version_raw)
{
	return fu_version_from_uint16(version_raw, fu_device_get_version_format(device));
}

static void
fu_android_bluetooth_device_export(FuDevice *device,
				   FwupdJsonObject *json_obj,
				   FwupdCodecFlags flags)
{
	FuAndroidBluetoothDevice *self = FU_ANDROID_BLUETOOTH_DEVICE(device);

	g_mutex_lock(&self->op_lock);
	if (self->uuids->len > 0) {
		g_autoptr(FwupdJsonArray) json_arr = fwupd_json_array_new();
		for (guint i = 0; i < self->uuids->len; i++) {
			FuAndroidBluetoothDeviceUuidItem *item = g_ptr_array_index(self->uuids, i);
			g_autoptr(FwupdJsonObject) json_obj_tmp = fwupd_json_object_new();
			fwupd_json_object_add_string(json_obj_tmp, "Uuid", item->uuid);
			fwupd_json_object_add_integer(json_obj_tmp, "Handle", item->handle);
			if (item->cccd_handle > 0) {
				fwupd_json_object_add_integer(json_obj_tmp,
							      "CccdHandle",
							      item->cccd_handle);
			}
			fwupd_json_array_add_object(json_arr, json_obj_tmp);
		}
		fwupd_json_object_add_array(json_obj, "Uuids", json_arr);
	}
	g_mutex_unlock(&self->op_lock);
}

static gboolean
fu_android_bluetooth_device_build(FuDevice *device, FwupdJsonObject *json_obj, GError **error)
{
	FuAndroidBluetoothDevice *self = FU_ANDROID_BLUETOOTH_DEVICE(device);

	if (fwupd_json_object_has_node(json_obj, "Uuids")) {
		g_autoptr(FwupdJsonArray) json_arr =
		    fwupd_json_object_get_array(json_obj, "Uuids", error);
		if (json_arr == NULL)
			return FALSE;
		for (guint i = 0; i < fwupd_json_array_get_size(json_arr); i++) {
			const gchar *uuid = NULL;
			gint64 handle = 0;
			gint64 cccd_handle = 0;
			g_autoptr(FwupdJsonObject) json_obj_tmp = NULL;

			json_obj_tmp = fwupd_json_array_get_object(json_arr, i, error);
			if (json_obj_tmp == NULL)
				return FALSE;
			uuid = fwupd_json_object_get_string(json_obj_tmp, "Uuid", error);
			if (uuid == NULL)
				return FALSE;
			if (!fwupd_json_object_get_integer(json_obj_tmp, "Handle", &handle, error))
				return FALSE;
			if (handle < 0 || handle > G_MAXINT32) {
				g_set_error(error,
					    FWUPD_ERROR,
					    FWUPD_ERROR_INVALID_DATA,
					    "Handle %" G_GINT64_FORMAT " is out of range",
					    handle);
				return FALSE;
			}
			if (!fwupd_json_object_get_integer_with_default(json_obj_tmp,
									"CccdHandle",
									&cccd_handle,
									0,
									error))
				return FALSE;
			if (cccd_handle < 0 || cccd_handle > G_MAXINT32) {
				g_set_error(error,
					    FWUPD_ERROR,
					    FWUPD_ERROR_INVALID_DATA,
					    "CccdHandle %" G_GINT64_FORMAT " is out of range",
					    cccd_handle);
				return FALSE;
			}
			fu_android_bluetooth_device_add_uuid_handle(
			    self,
			    uuid,
			    (gint32)handle,
			    (gint32)cccd_handle,
			    FU_ANDROID_BLUETOOTH_GATT_PROP_WRITE,
			    FU_ANDROID_BLUETOOTH_GATT_WRITE_TYPE_DEFAULT);
		}
	}

	return TRUE;
}

static void
fu_android_bluetooth_device_get_property(GObject *object,
					 guint prop_id,
					 GValue *value,
					 GParamSpec *pspec)
{
	FuAndroidBluetoothDevice *self = FU_ANDROID_BLUETOOTH_DEVICE(object);

	switch (prop_id) {
	case PROP_ADDRESS:
		g_mutex_lock(&self->op_lock);
		g_value_set_string(value, self->address);
		g_mutex_unlock(&self->op_lock);
		break;
	case PROP_ADDRESS_TYPE:
		g_value_set_int(value, self->address_type);
		break;
	case PROP_ADAPTER_BINDER:
		g_value_set_pointer(value, self->adapter_binder);
		break;
	case PROP_GATT_BINDER:
		g_value_set_pointer(value, self->gatt_binder);
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID(object, prop_id, pspec);
		break;
	}
}

static void
fu_android_bluetooth_device_set_property(GObject *object,
					 guint prop_id,
					 const GValue *value,
					 GParamSpec *pspec)
{
	FuAndroidBluetoothDevice *self = FU_ANDROID_BLUETOOTH_DEVICE(object);

	switch (prop_id) {
	case PROP_ADDRESS:
		g_mutex_lock(&self->op_lock);
		g_free(self->address);
		self->address = g_value_dup_string(value);
		g_mutex_unlock(&self->op_lock);
		break;
	case PROP_ADDRESS_TYPE:
		self->address_type = g_value_get_int(value);
		break;
	case PROP_ADAPTER_BINDER: {
		AIBinder *binder = g_value_get_pointer(value);
		if (self->adapter_binder != NULL)
			AIBinder_decStrong(self->adapter_binder);
		self->adapter_binder = binder;
		if (self->adapter_binder != NULL)
			AIBinder_incStrong(self->adapter_binder);
		break;
	}
	case PROP_GATT_BINDER: {
		AIBinder *binder = g_value_get_pointer(value);
		if (self->gatt_binder != NULL)
			AIBinder_decStrong(self->gatt_binder);
		self->gatt_binder = binder;
		if (self->gatt_binder != NULL)
			AIBinder_incStrong(self->gatt_binder);
		break;
	}
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID(object, prop_id, pspec);
		break;
	}
}

static void
fu_android_bluetooth_device_finalize(GObject *object)
{
	FuAndroidBluetoothDevice *self = FU_ANDROID_BLUETOOTH_DEVICE(object);

	fu_android_bluetooth_device_gatt_disconnect(self);

	if (self->gatt_binder != NULL)
		AIBinder_decStrong(self->gatt_binder);
	if (self->adapter_binder != NULL)
		AIBinder_decStrong(self->adapter_binder);

	g_clear_pointer(&self->op_data, g_byte_array_unref);
	g_clear_pointer(&self->discovered_services, g_ptr_array_unref);
	g_ptr_array_unref(self->uuids);
	g_free(self->address);
	g_cond_clear(&self->op_cond);
	g_mutex_clear(&self->op_lock);
	G_OBJECT_CLASS(fu_android_bluetooth_device_parent_class)->finalize(object);
}

static void
fu_android_bluetooth_device_init(FuAndroidBluetoothDevice *self)
{
	g_mutex_init(&self->op_lock);
	g_cond_init(&self->op_cond);
	self->mtu = FU_ANDROID_BLUETOOTH_DEFAULT_MTU;
	self->uuids = g_ptr_array_new_with_free_func(
	    (GDestroyNotify)fu_android_bluetooth_device_uuid_item_free);
}

static void
fu_android_bluetooth_device_class_init(FuAndroidBluetoothDeviceClass *klass)
{
	FuDeviceClass *device_class = FU_DEVICE_CLASS(klass);
	FuBluetoothProxyClass *bluetooth_proxy_class = FU_BLUETOOTH_PROXY_CLASS(klass);
	GObjectClass *object_class = G_OBJECT_CLASS(klass);
	GParamSpec *pspec;

	object_class->get_property = fu_android_bluetooth_device_get_property;
	object_class->set_property = fu_android_bluetooth_device_set_property;
	object_class->finalize = fu_android_bluetooth_device_finalize;
	device_class->probe = fu_android_bluetooth_device_probe;
	device_class->to_string = fu_android_bluetooth_device_to_string;
	device_class->incorporate = fu_android_bluetooth_device_incorporate;
	device_class->convert_version = fu_android_bluetooth_device_convert_version;
	device_class->build = fu_android_bluetooth_device_build;
	device_class->export = fu_android_bluetooth_device_export;

	bluetooth_proxy_class->read = fu_android_bluetooth_device_read;
	bluetooth_proxy_class->write = fu_android_bluetooth_device_write;
	bluetooth_proxy_class->notify_start = fu_android_bluetooth_device_notify_start;
	bluetooth_proxy_class->notify_stop = fu_android_bluetooth_device_notify_stop;
	bluetooth_proxy_class->aquire_notify = fu_android_bluetooth_device_aquire_notify;
	bluetooth_proxy_class->aquire_write = fu_android_bluetooth_device_aquire_write;

	pspec = g_param_spec_string("address",
				    NULL,
				    NULL,
				    NULL,
				    G_PARAM_READWRITE | G_PARAM_CONSTRUCT | G_PARAM_STATIC_NAME);
	g_object_class_install_property(object_class, PROP_ADDRESS, pspec);

	pspec = g_param_spec_int("address-type",
				 NULL,
				 NULL,
				 0,
				 G_MAXINT,
				 FU_ANDROID_BLUETOOTH_ADDRESS_TYPE_PUBLIC,
				 G_PARAM_READWRITE | G_PARAM_CONSTRUCT | G_PARAM_STATIC_NAME);
	g_object_class_install_property(object_class, PROP_ADDRESS_TYPE, pspec);

	pspec = g_param_spec_pointer("adapter-binder",
				     NULL,
				     NULL,
				     G_PARAM_READWRITE | G_PARAM_CONSTRUCT | G_PARAM_STATIC_NAME);
	g_object_class_install_property(object_class, PROP_ADAPTER_BINDER, pspec);

	pspec = g_param_spec_pointer("gatt-binder",
				     NULL,
				     NULL,
				     G_PARAM_READWRITE | G_PARAM_CONSTRUCT | G_PARAM_STATIC_NAME);
	g_object_class_install_property(object_class, PROP_GATT_BINDER, pspec);
}
