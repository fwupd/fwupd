/*
 * Copyright 2026 Harsha Muttavarapu <harshams@google.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define G_LOG_DOMAIN "FuBackend"

#include "config.h"

#include "fu-android-bluetooth-backend.h"
#include "fu-android-bluetooth-common.h"
#include "fu-android-bluetooth-device.h"

#include "fu-bluetooth-device.h"

/* bounded retry for LE-only devices where onDeviceConnected fires before BOND_BONDED */
#define FU_ANDROID_BLUETOOTH_BOND_RETRY_INTERVAL_MS  500
#define FU_ANDROID_BLUETOOTH_BOND_RETRY_MAX_ATTEMPTS 20
#define FU_ANDROID_BLUETOOTH_MAX_PENDING_BONDS	     32

typedef struct {
	gatomicrefcount refcnt;
	gint detached;
	GWeakRef backend_weak;
	GMainContext *main_ctx;
	AIBinder *adapter_binder;
} FuAndroidBluetoothBackendCbCtx;

typedef enum {
	FU_ANDROID_BLUETOOTH_BACKEND_EVENT_CONN_CONNECTED,
	FU_ANDROID_BLUETOOTH_BACKEND_EVENT_CONN_DISCONNECTED,
	FU_ANDROID_BLUETOOTH_BACKEND_EVENT_MGR_SERVICE_UP,
	FU_ANDROID_BLUETOOTH_BACKEND_EVENT_MGR_SERVICE_DOWN,
	FU_ANDROID_BLUETOOTH_BACKEND_EVENT_MGR_BT_OFF,
	FU_ANDROID_BLUETOOTH_BACKEND_EVENT_MGR_BT_ON,
} FuAndroidBluetoothBackendEventKind;

typedef struct {
	FuAndroidBluetoothBackendCbCtx *cb_ctx;
	FuAndroidBluetoothBackendEventKind kind;
	FuAndroidBluetoothAddr *addr;
	AIBinder *adapter;
	gboolean le_still_connected;
} FuAndroidBluetoothBackendEvent;

typedef struct {
	FuAndroidBluetoothBackend *backend;
	gchar *addr_key;
	FuAndroidBluetoothAddr *addr;
	GSource *source;
	guint attempts;
} FuAndroidBluetoothPendingBond;

struct _FuAndroidBluetoothBackend {
	FuBackend parent_instance;
	gchar *manager_service_name;
	AIBinder *manager_binder;
	AIBinder *manager_callback;
	FuAndroidBluetoothBackendCbCtx *manager_cb_ctx;
	AIBinder *adapter_binder;
	AIBinder *gatt_binder;
	AIBinder *connection_callback;
	FuAndroidBluetoothBackendCbCtx *connection_cb_ctx;
	GHashTable *pending_bonds; /* gchar *addr_key -> FuAndroidBluetoothPendingBond */
	gboolean use_hotplug;
};

enum { PROP_0, PROP_MANAGER_SERVICE_NAME, PROP_LAST };

G_DEFINE_TYPE(FuAndroidBluetoothBackend, fu_android_bluetooth_backend, FU_TYPE_BACKEND)

static GMainContext *
fu_android_bluetooth_backend_get_main_context(FuAndroidBluetoothBackend *self)
{
	FuContext *ctx = fu_backend_get_context(FU_BACKEND(self));
	GMainContext *main_ctx = (ctx != NULL) ? fu_context_get_main_context(ctx) : NULL;
	return (main_ctx != NULL) ? main_ctx : g_main_context_default();
}

static FuAndroidBluetoothBackendCbCtx *
fu_android_bluetooth_backend_cb_ctx_new(FuAndroidBluetoothBackend *self, AIBinder *adapter_binder)
{
	FuAndroidBluetoothBackendCbCtx *cb_ctx = g_new0(FuAndroidBluetoothBackendCbCtx, 1);

	g_atomic_ref_count_init(&cb_ctx->refcnt);
	g_weak_ref_init(&cb_ctx->backend_weak, self);
	cb_ctx->main_ctx = g_main_context_ref(fu_android_bluetooth_backend_get_main_context(self));
	if (adapter_binder != NULL) {
		AIBinder_incStrong(adapter_binder);
		cb_ctx->adapter_binder = adapter_binder;
	}
	return cb_ctx;
}

static FuAndroidBluetoothBackendCbCtx *
fu_android_bluetooth_backend_cb_ctx_ref(FuAndroidBluetoothBackendCbCtx *cb_ctx)
{
	g_atomic_ref_count_inc(&cb_ctx->refcnt);
	return cb_ctx;
}

static void
fu_android_bluetooth_backend_cb_ctx_unref(FuAndroidBluetoothBackendCbCtx *cb_ctx)
{
	if (cb_ctx == NULL)
		return;
	if (g_atomic_ref_count_dec(&cb_ctx->refcnt)) {
		g_weak_ref_clear(&cb_ctx->backend_weak);
		g_clear_pointer(&cb_ctx->main_ctx, g_main_context_unref);
		if (cb_ctx->adapter_binder != NULL)
			AIBinder_decStrong(cb_ctx->adapter_binder);
		g_free(cb_ctx);
	}
}

static void
fu_android_bluetooth_backend_cb_ctx_detach(FuAndroidBluetoothBackendCbCtx **cb_ctx_ptr)
{
	FuAndroidBluetoothBackendCbCtx *cb_ctx = g_steal_pointer(cb_ctx_ptr);
	if (cb_ctx == NULL)
		return;
	g_atomic_int_set(&cb_ctx->detached, 1);
	g_weak_ref_set(&cb_ctx->backend_weak, NULL);
	fu_android_bluetooth_backend_cb_ctx_unref(cb_ctx);
}

static void
fu_android_bluetooth_backend_event_free(FuAndroidBluetoothBackendEvent *ev)
{
	if (ev == NULL)
		return;
	fu_android_bluetooth_backend_cb_ctx_unref(ev->cb_ctx);
	fu_android_bluetooth_addr_free(ev->addr);
	if (ev->adapter != NULL)
		AIBinder_decStrong(ev->adapter);
	g_free(ev);
}

static void *
fu_android_bluetooth_backend_cb_on_create(void *args)
{
	return args;
}

static void
fu_android_bluetooth_backend_cb_on_destroy(void *user_data)
{
	fu_android_bluetooth_backend_cb_ctx_unref(user_data);
}

static void
fu_android_bluetooth_backend_proxy_on_destroy(void *user_data)
{
	(void)user_data;
}

static binder_status_t
fu_android_bluetooth_backend_proxy_on_transact(AIBinder *binder,
					       transaction_code_t code,
					       const AParcel *in,
					       AParcel *out)
{
	return STATUS_UNKNOWN_TRANSACTION;
}

static AIBinder_Class *
fu_android_bluetooth_backend_get_manager_class(void)
{
	static AIBinder_Class *cls = NULL;
	if (cls == NULL) {
		cls = AIBinder_Class_define(FU_ANDROID_BLUETOOTH_MANAGER_DESCRIPTOR,
					    fu_android_bluetooth_backend_cb_on_create,
					    fu_android_bluetooth_backend_proxy_on_destroy,
					    fu_android_bluetooth_backend_proxy_on_transact);
	}
	return cls;
}

static AIBinder_Class *
fu_android_bluetooth_backend_get_adapter_class(void)
{
	static AIBinder_Class *cls = NULL;
	if (cls == NULL) {
		cls = AIBinder_Class_define(FU_ANDROID_BLUETOOTH_ADAPTER_DESCRIPTOR,
					    fu_android_bluetooth_backend_cb_on_create,
					    fu_android_bluetooth_backend_proxy_on_destroy,
					    fu_android_bluetooth_backend_proxy_on_transact);
	}
	return cls;
}

static AIBinder_Class *
fu_android_bluetooth_backend_get_gatt_class(void)
{
	static AIBinder_Class *cls = NULL;
	if (cls == NULL) {
		cls = AIBinder_Class_define(FU_ANDROID_BLUETOOTH_GATT_DESCRIPTOR,
					    fu_android_bluetooth_backend_cb_on_create,
					    fu_android_bluetooth_backend_proxy_on_destroy,
					    fu_android_bluetooth_backend_proxy_on_transact);
	}
	return cls;
}

static gchar *
fu_android_bluetooth_backend_make_device_id(const gchar *address)
{
	return g_strdup_printf("android-bluetooth/%s", address);
}

static gint32
fu_android_bluetooth_backend_query_device_int32(AIBinder *adapter_binder,
						const FuAndroidBluetoothAddr *addr,
						transaction_code_t tx_code,
						gint32 default_val)
{
	AParcel *in = NULL;
	AParcel *out = NULL;
	int32_t value = default_val;
	binder_status_t rc;
	g_autoptr(GError) error_local = NULL;

	if (adapter_binder == NULL || addr == NULL || addr->address == NULL)
		return default_val;

	rc = AIBinder_prepareTransaction(adapter_binder, &in);
	if (rc != STATUS_OK)
		return default_val;
	rc = fu_android_bluetooth_parcel_write_device(in, addr->address, addr->address_type);
	if (rc == STATUS_OK)
		rc = fu_android_bluetooth_parcel_write_attribution_source(in);
	if (rc != STATUS_OK) {
		AParcel_delete(in);
		return default_val;
	}

	rc = AIBinder_transact(adapter_binder, tx_code, &in, &out, 0);
	if (rc != STATUS_OK || out == NULL) {
		if (out != NULL)
			AParcel_delete(out);
		return default_val;
	}
	if (fu_android_bluetooth_parcel_check_status(out, &error_local))
		AParcel_readInt32(out, &value);
	AParcel_delete(out);
	return value;
}

static gint32
fu_android_bluetooth_backend_get_remote_type(FuAndroidBluetoothBackend *self,
					     const FuAndroidBluetoothAddr *addr)
{
	return fu_android_bluetooth_backend_query_device_int32(
	    self->adapter_binder,
	    addr,
	    FU_ANDROID_BLUETOOTH_ADAPTER_TX_GET_REMOTE_TYPE,
	    FU_ANDROID_BLUETOOTH_DEVICE_TYPE_UNKNOWN);
}

static gboolean
fu_android_bluetooth_backend_is_device_bonded(FuAndroidBluetoothBackend *self,
					      const FuAndroidBluetoothAddr *addr)
{
	gint32 bond_state = fu_android_bluetooth_backend_query_device_int32(
	    self->adapter_binder,
	    addr,
	    FU_ANDROID_BLUETOOTH_ADAPTER_TX_GET_BOND_STATE,
	    FU_ANDROID_BLUETOOTH_BOND_STATE_NONE);
	return bond_state == FU_ANDROID_BLUETOOTH_BOND_STATE_BONDED;
}

static void
fu_android_bluetooth_backend_pending_bond_free(FuAndroidBluetoothPendingBond *pb)
{
	if (pb == NULL)
		return;
	if (pb->source != NULL) {
		g_source_destroy(pb->source);
		g_source_unref(pb->source);
	}
	fu_android_bluetooth_addr_free(pb->addr);
	g_free(pb->addr_key);
	g_free(pb);
}

static gint32
fu_android_bluetooth_backend_get_connection_state(FuAndroidBluetoothBackend *self,
						  const FuAndroidBluetoothAddr *addr)
{
	return fu_android_bluetooth_backend_query_device_int32(
	    self->adapter_binder,
	    addr,
	    FU_ANDROID_BLUETOOTH_ADAPTER_TX_GET_CONNECTION_STATE,
	    -1);
}

static gboolean
fu_android_bluetooth_backend_is_device_connected(FuAndroidBluetoothBackend *self,
						 const FuAndroidBluetoothAddr *addr)
{
	gint32 conn_state = fu_android_bluetooth_backend_get_connection_state(self, addr);
	return conn_state >= 0 && (conn_state & FU_ANDROID_BLUETOOTH_CONN_STATE_CONNECTED) != 0;
}

static gboolean
fu_android_bluetooth_backend_is_le_connected(AIBinder *adapter_binder,
					     const FuAndroidBluetoothAddr *addr)
{
	gint32 conn_state = fu_android_bluetooth_backend_query_device_int32(
	    adapter_binder,
	    addr,
	    FU_ANDROID_BLUETOOTH_ADAPTER_TX_GET_CONNECTION_STATE,
	    -1);
	return conn_state >= 0 && (conn_state & FU_ANDROID_BLUETOOTH_CONN_STATE_ENCRYPTED_LE) != 0;
}

static void
fu_android_bluetooth_backend_add_device(FuAndroidBluetoothBackend *self,
					const FuAndroidBluetoothAddr *addr)
{
	FuContext *ctx = fu_backend_get_context(FU_BACKEND(self));
	FuDevice *device_tmp;
	gint32 dev_type;
	g_autofree gchar *backend_id = NULL;
	g_autofree gchar *anon_addr = NULL;
	g_autoptr(FuAndroidBluetoothDevice) device_proxy = NULL;
	g_autoptr(FuBluetoothDevice) device = NULL;

	if (self->adapter_binder == NULL || self->gatt_binder == NULL)
		return;
	if (addr == NULL || addr->address == NULL)
		return;

	backend_id = fu_android_bluetooth_backend_make_device_id(addr->address);
	anon_addr = fu_android_bluetooth_anonymize_address(addr->address);
	device_tmp = fu_backend_lookup_by_id(FU_BACKEND(self), backend_id);
	if (device_tmp != NULL) {
		FuDevice *proxy_tmp = fu_device_get_proxy(device_tmp, NULL);
		if (proxy_tmp != NULL && FU_IS_ANDROID_BLUETOOTH_DEVICE(proxy_tmp) &&
		    fu_android_bluetooth_device_has_probe_failed(
			FU_ANDROID_BLUETOOTH_DEVICE(proxy_tmp))) {
			g_debug("replacing Android Bluetooth device %s after earlier failed probe",
				anon_addr);
			fu_backend_device_removed(FU_BACKEND(self), device_tmp);
		} else {
			g_debug("bluetooth device already tracked, ignoring duplicate");
			return;
		}
	}

	/* skip classic-only peripherals; BLE and dual-mode devices are supported */
	dev_type = fu_android_bluetooth_backend_get_remote_type(self, addr);
	if (dev_type == FU_ANDROID_BLUETOOTH_DEVICE_TYPE_CLASSIC) {
		g_debug("ignoring classic-only Bluetooth device %s", anon_addr);
		return;
	}

	device_proxy = g_object_new(FU_TYPE_ANDROID_BLUETOOTH_DEVICE,
				    "context",
				    ctx,
				    "address",
				    addr->address,
				    "address-type",
				    addr->address_type,
				    "adapter-binder",
				    self->adapter_binder,
				    "gatt-binder",
				    self->gatt_binder,
				    NULL);
	device =
	    g_object_new(FU_TYPE_BLUETOOTH_DEVICE, "context", ctx, "backend-id", backend_id, NULL);
	fu_device_set_proxy(FU_DEVICE(device), FU_DEVICE(device_proxy));
	fwupd_device_set_parent(FWUPD_DEVICE(device_proxy), FWUPD_DEVICE(device));

	g_info("adding Android Bluetooth device %s", anon_addr);
	fu_backend_device_added(FU_BACKEND(self), FU_DEVICE(device));

	/* clean up failed probes so later discovery events can retry */
	if (fu_android_bluetooth_device_has_probe_failed(device_proxy) &&
	    fu_backend_lookup_by_id(FU_BACKEND(self), backend_id) == FU_DEVICE(device)) {
		g_debug("removing Android Bluetooth device %s after failed probe", anon_addr);
		fu_backend_device_removed(FU_BACKEND(self), FU_DEVICE(device));
	}
}

static void
fu_android_bluetooth_backend_remove_device(FuAndroidBluetoothBackend *self,
					   const FuAndroidBluetoothAddr *addr)
{
	FuDevice *device_tmp;
	g_autofree gchar *backend_id = NULL;
	g_autofree gchar *anon_addr = NULL;

	if (addr == NULL || addr->address == NULL)
		return;

	backend_id = fu_android_bluetooth_backend_make_device_id(addr->address);
	device_tmp = fu_backend_lookup_by_id(FU_BACKEND(self), backend_id);
	if (device_tmp == NULL)
		return;

	anon_addr = fu_android_bluetooth_anonymize_address(addr->address);
	g_info("removing Android Bluetooth device %s", anon_addr);
	fu_backend_device_removed(FU_BACKEND(self), device_tmp);
}

static void
fu_android_bluetooth_backend_cancel_bond_retry(FuAndroidBluetoothBackend *self,
					       const FuAndroidBluetoothAddr *addr)
{
	g_autofree gchar *addr_key = NULL;

	if (self->pending_bonds == NULL || addr == NULL || addr->address == NULL)
		return;
	addr_key = g_ascii_strdown(addr->address, -1);
	g_hash_table_remove(self->pending_bonds, addr_key);
}

static gboolean
fu_android_bluetooth_backend_pending_bond_cb(gpointer user_data)
{
	FuAndroidBluetoothPendingBond *pb = (FuAndroidBluetoothPendingBond *)user_data;
	FuAndroidBluetoothBackend *self = pb->backend;
	gint32 conn_state;
	g_autoptr(FuAndroidBluetoothAddr) addr = NULL;

	if (self->adapter_binder == NULL || self->gatt_binder == NULL) {
		g_hash_table_remove(self->pending_bonds, pb->addr_key);
		return G_SOURCE_REMOVE;
	}
	conn_state = fu_android_bluetooth_backend_get_connection_state(self, pb->addr);
	if (conn_state == FU_ANDROID_BLUETOOTH_CONN_STATE_DISCONNECTED) {
		g_hash_table_remove(self->pending_bonds, pb->addr_key);
		return G_SOURCE_REMOVE;
	}
	if (conn_state > 0 && (conn_state & FU_ANDROID_BLUETOOTH_CONN_STATE_CONNECTED) != 0 &&
	    fu_android_bluetooth_backend_is_device_bonded(self, pb->addr)) {
		addr = g_steal_pointer(&pb->addr);
		g_hash_table_remove(self->pending_bonds, pb->addr_key);
		fu_android_bluetooth_backend_add_device(self, addr);
		return G_SOURCE_REMOVE;
	}

	pb->attempts += 1;
	if (pb->attempts >= FU_ANDROID_BLUETOOTH_BOND_RETRY_MAX_ATTEMPTS) {
		g_debug("timed out waiting for Android Bluetooth bonding to complete");
		g_hash_table_remove(self->pending_bonds, pb->addr_key);
		return G_SOURCE_REMOVE;
	}
	return G_SOURCE_CONTINUE;
}

static void
fu_android_bluetooth_backend_schedule_bond_retry(FuAndroidBluetoothBackend *self,
						 const FuAndroidBluetoothAddr *addr)
{
	FuAndroidBluetoothPendingBond *pb;
	g_autofree gchar *addr_key = NULL;

	if (self->pending_bonds == NULL || addr == NULL || addr->address == NULL)
		return;
	if (fu_android_bluetooth_backend_get_remote_type(self, addr) ==
	    FU_ANDROID_BLUETOOTH_DEVICE_TYPE_CLASSIC)
		return;

	addr_key = g_ascii_strdown(addr->address, -1);
	pb = g_hash_table_lookup(self->pending_bonds, addr_key);
	if (pb != NULL) {
		pb->attempts = 0;
		return;
	}
	if (g_hash_table_size(self->pending_bonds) >= FU_ANDROID_BLUETOOTH_MAX_PENDING_BONDS) {
		g_debug("pending Bluetooth bond retry limit reached");
		return;
	}

	pb = g_new0(FuAndroidBluetoothPendingBond, 1);
	pb->backend = self;
	pb->addr_key = g_steal_pointer(&addr_key);
	pb->addr = g_new0(FuAndroidBluetoothAddr, 1);
	pb->addr->address = g_strdup(addr->address);
	pb->addr->address_type = addr->address_type;
	pb->source = g_timeout_source_new(FU_ANDROID_BLUETOOTH_BOND_RETRY_INTERVAL_MS);
	g_source_set_callback(pb->source, fu_android_bluetooth_backend_pending_bond_cb, pb, NULL);
	g_source_attach(pb->source, fu_android_bluetooth_backend_get_main_context(self));
	g_hash_table_insert(self->pending_bonds, pb->addr_key, pb);
}

static void
fu_android_bluetooth_backend_remove_all_devices(FuAndroidBluetoothBackend *self)
{
	g_autoptr(GPtrArray) devices = fu_backend_get_devices(FU_BACKEND(self));

	for (guint i = 0; i < devices->len; i++) {
		FuDevice *device = g_ptr_array_index(devices, i);
		fu_backend_device_removed(FU_BACKEND(self), device);
	}
}

static gboolean
fu_android_bluetooth_backend_event_cb(gpointer user_data);

static void
fu_android_bluetooth_backend_post_event(FuAndroidBluetoothBackendCbCtx *cb_ctx,
					FuAndroidBluetoothBackendEventKind kind,
					FuAndroidBluetoothAddr *addr,
					AIBinder *adapter,
					gboolean le_still_connected)
{
	FuAndroidBluetoothBackendEvent *ev = g_new0(FuAndroidBluetoothBackendEvent, 1);
	GSource *source;

	ev->cb_ctx = fu_android_bluetooth_backend_cb_ctx_ref(cb_ctx);
	ev->kind = kind;
	ev->addr = addr;
	ev->adapter = adapter;
	ev->le_still_connected = le_still_connected;

	/* always queue on main_ctx rather than g_main_context_invoke_full(), which
	 * can execute inline on the Binder worker if main_ctx is not yet acquired */
	source = g_idle_source_new();
	g_source_set_priority(source, G_PRIORITY_DEFAULT);
	g_source_set_callback(source,
			      fu_android_bluetooth_backend_event_cb,
			      ev,
			      (GDestroyNotify)fu_android_bluetooth_backend_event_free);
	g_source_attach(source, cb_ctx->main_ctx);
	g_source_unref(source);
}

static binder_status_t
fu_android_bluetooth_backend_conn_cb_on_transact(AIBinder *binder,
						 transaction_code_t code,
						 const AParcel *in,
						 AParcel *out)
{
	FuAndroidBluetoothBackendCbCtx *cb_ctx = AIBinder_getUserData(binder);
	g_autoptr(GError) error = NULL;

	if (cb_ctx == NULL || g_atomic_int_get(&cb_ctx->detached) != 0)
		return STATUS_OK;

	switch (code) {
	case FU_ANDROID_BLUETOOTH_CONN_CB_TX_ON_CONNECTED: {
		g_autoptr(FuAndroidBluetoothAddr) addr =
		    fu_android_bluetooth_parcel_read_device(in, &error);
		if (addr == NULL) {
			g_debug("failed to parse onDeviceConnected: %s", error->message);
			return STATUS_BAD_VALUE;
		}
		fu_android_bluetooth_backend_post_event(
		    cb_ctx,
		    FU_ANDROID_BLUETOOTH_BACKEND_EVENT_CONN_CONNECTED,
		    g_steal_pointer(&addr),
		    NULL,
		    FALSE);
		break;
	}
	case FU_ANDROID_BLUETOOTH_CONN_CB_TX_ON_DISCONNECTED: {
		int32_t hci_reason = 0;
		gboolean le_still_connected = FALSE;
		g_autoptr(FuAndroidBluetoothAddr) addr =
		    fu_android_bluetooth_parcel_read_device(in, &error);
		if (addr == NULL) {
			g_debug("failed to parse onDeviceDisconnected: %s", error->message);
			return STATUS_BAD_VALUE;
		}
		AParcel_readInt32(in, &hci_reason);
		/*
		 * Snapshot ENCRYPTED_LE immediately on the Binder worker thread:
		 * if the main loop is blocked in a plugin sleep during a fast
		 * device reboot, querying getConnectionState() later in event_cb
		 * could see the post-reboot LE link and swallow the disconnect.
		 */
		le_still_connected =
		    fu_android_bluetooth_backend_is_le_connected(cb_ctx->adapter_binder, addr);
		fu_android_bluetooth_backend_post_event(
		    cb_ctx,
		    FU_ANDROID_BLUETOOTH_BACKEND_EVENT_CONN_DISCONNECTED,
		    g_steal_pointer(&addr),
		    NULL,
		    le_still_connected);
		break;
	}
	default:
		break;
	}
	return STATUS_OK;
}

static AIBinder_Class *
fu_android_bluetooth_backend_get_conn_cb_class(void)
{
	static AIBinder_Class *cls = NULL;
	if (cls == NULL) {
		cls = AIBinder_Class_define(FU_ANDROID_BLUETOOTH_CONNECTION_CB_DESCRIPTOR,
					    fu_android_bluetooth_backend_cb_on_create,
					    fu_android_bluetooth_backend_cb_on_destroy,
					    fu_android_bluetooth_backend_conn_cb_on_transact);
	}
	return cls;
}

static void
fu_android_bluetooth_backend_unregister_conn_cb(FuAndroidBluetoothBackend *self)
{
	if (self->adapter_binder != NULL && self->connection_callback != NULL) {
		AParcel *in = NULL;
		AParcel *out = NULL;
		if (AIBinder_prepareTransaction(self->adapter_binder, &in) == STATUS_OK) {
			binder_status_t rc =
			    AParcel_writeStrongBinder(in, self->connection_callback);
			if (rc == STATUS_OK)
				rc = fu_android_bluetooth_parcel_write_attribution_source(in);
			if (rc == STATUS_OK) {
				AIBinder_transact(
				    self->adapter_binder,
				    FU_ANDROID_BLUETOOTH_ADAPTER_TX_UNREGISTER_CONNECTION_CB,
				    &in,
				    &out,
				    FLAG_ONEWAY);
				if (out != NULL)
					AParcel_delete(out);
			} else {
				AParcel_delete(in);
			}
		}
	}
	fu_android_bluetooth_backend_cb_ctx_detach(&self->connection_cb_ctx);
	if (self->connection_callback != NULL) {
		AIBinder_decStrong(self->connection_callback);
		self->connection_callback = NULL;
	}
}

static void
fu_android_bluetooth_backend_clear_adapter(FuAndroidBluetoothBackend *self)
{
	if (self->pending_bonds != NULL)
		g_hash_table_remove_all(self->pending_bonds);
	fu_android_bluetooth_backend_unregister_conn_cb(self);
	if (self->gatt_binder != NULL) {
		AIBinder_decStrong(self->gatt_binder);
		self->gatt_binder = NULL;
	}
	if (self->adapter_binder != NULL) {
		AIBinder_decStrong(self->adapter_binder);
		self->adapter_binder = NULL;
	}
}

static AIBinder *
fu_android_bluetooth_backend_fetch_gatt_binder(FuAndroidBluetoothBackend *self)
{
	AParcel *in = NULL;
	AParcel *out = NULL;
	AIBinder *gatt = NULL;
	binder_status_t rc;
	g_autoptr(GError) error_local = NULL;

	if (self->adapter_binder == NULL)
		return NULL;

	rc = AIBinder_prepareTransaction(self->adapter_binder, &in);
	if (rc != STATUS_OK)
		return NULL;

	rc = AIBinder_transact(self->adapter_binder,
			       FU_ANDROID_BLUETOOTH_ADAPTER_TX_GET_BLUETOOTH_GATT,
			       &in,
			       &out,
			       0);
	if (rc != STATUS_OK || out == NULL) {
		if (out != NULL)
			AParcel_delete(out);
		return NULL;
	}
	if (fu_android_bluetooth_parcel_check_status(out, &error_local))
		AParcel_readStrongBinder(out, &gatt);
	AParcel_delete(out);

	if (gatt != NULL)
		AIBinder_associateClass(gatt, fu_android_bluetooth_backend_get_gatt_class());
	return gatt;
}

static void
fu_android_bluetooth_backend_register_conn_cb(FuAndroidBluetoothBackend *self)
{
	AParcel *in = NULL;
	AParcel *out = NULL;
	binder_status_t rc;

	if (!self->use_hotplug || self->adapter_binder == NULL)
		return;

	fu_android_bluetooth_backend_unregister_conn_cb(self);

	self->connection_cb_ctx =
	    fu_android_bluetooth_backend_cb_ctx_new(self, self->adapter_binder);
	self->connection_callback =
	    AIBinder_new(fu_android_bluetooth_backend_get_conn_cb_class(),
			 fu_android_bluetooth_backend_cb_ctx_ref(self->connection_cb_ctx));
	if (self->connection_callback == NULL) {
		fu_android_bluetooth_backend_cb_ctx_unref(self->connection_cb_ctx);
		fu_android_bluetooth_backend_cb_ctx_detach(&self->connection_cb_ctx);
		return;
	}

	rc = AIBinder_prepareTransaction(self->adapter_binder, &in);
	if (rc != STATUS_OK)
		return;
	rc = AParcel_writeStrongBinder(in, self->connection_callback);
	if (rc == STATUS_OK)
		rc = fu_android_bluetooth_parcel_write_attribution_source(in);
	if (rc != STATUS_OK) {
		AParcel_delete(in);
		return;
	}
	rc = AIBinder_transact(self->adapter_binder,
			       FU_ANDROID_BLUETOOTH_ADAPTER_TX_REGISTER_CONNECTION_CB,
			       &in,
			       &out,
			       FLAG_ONEWAY);
	if (out != NULL)
		AParcel_delete(out);
	if (rc != STATUS_OK)
		g_debug("failed to register IBluetoothConnectionCallback: %d", (gint)rc);
}

static void
fu_android_bluetooth_backend_bind_adapter(FuAndroidBluetoothBackend *self, AIBinder *adapter)
{
	fu_android_bluetooth_backend_clear_adapter(self);
	if (adapter == NULL)
		return;

	AIBinder_incStrong(adapter);
	AIBinder_associateClass(adapter, fu_android_bluetooth_backend_get_adapter_class());
	self->adapter_binder = adapter;
	self->gatt_binder = fu_android_bluetooth_backend_fetch_gatt_binder(self);
	if (self->gatt_binder == NULL) {
		g_debug("IBluetooth::getBluetoothGatt() returned NULL");
		return;
	}
	fu_android_bluetooth_backend_register_conn_cb(self);
}

static void
fu_android_bluetooth_backend_enumerate_bonded(FuAndroidBluetoothBackend *self)
{
	AParcel *in = NULL;
	AParcel *out = NULL;
	binder_status_t rc;
	g_autoptr(GError) error_local = NULL;
	g_autoptr(GPtrArray) devices = NULL;

	if (self->adapter_binder == NULL || self->gatt_binder == NULL)
		return;

	rc = AIBinder_prepareTransaction(self->adapter_binder, &in);
	if (rc != STATUS_OK)
		return;
	rc = fu_android_bluetooth_parcel_write_attribution_source(in);
	if (rc != STATUS_OK) {
		AParcel_delete(in);
		return;
	}

	rc = AIBinder_transact(self->adapter_binder,
			       FU_ANDROID_BLUETOOTH_ADAPTER_TX_GET_BONDED_DEVICES,
			       &in,
			       &out,
			       0);
	if (rc != STATUS_OK || out == NULL) {
		if (out != NULL)
			AParcel_delete(out);
		g_debug("IBluetooth::getBondedDevices() failed: %d", (gint)rc);
		return;
	}
	if (fu_android_bluetooth_parcel_check_status(out, &error_local))
		devices = fu_android_bluetooth_parcel_read_device_list(out, &error_local);
	AParcel_delete(out);

	if (devices == NULL) {
		if (error_local != NULL)
			g_debug("failed to enumerate bonded Bluetooth devices: %s",
				error_local->message);
		return;
	}

	for (guint i = 0; i < devices->len; i++) {
		FuAndroidBluetoothAddr *addr = g_ptr_array_index(devices, i);
		if (!fu_android_bluetooth_backend_is_device_connected(self, addr))
			continue;
		fu_android_bluetooth_backend_add_device(self, addr);
	}
}

static gboolean
fu_android_bluetooth_backend_event_cb(gpointer user_data)
{
	FuAndroidBluetoothBackendEvent *ev = (FuAndroidBluetoothBackendEvent *)user_data;
	g_autoptr(FuAndroidBluetoothBackend) self = NULL;

	if (ev == NULL || ev->cb_ctx == NULL || g_atomic_int_get(&ev->cb_ctx->detached) != 0)
		return G_SOURCE_REMOVE;
	self = g_weak_ref_get(&ev->cb_ctx->backend_weak);
	if (self == NULL)
		return G_SOURCE_REMOVE;

	switch (ev->kind) {
	case FU_ANDROID_BLUETOOTH_BACKEND_EVENT_CONN_CONNECTED:
		if (ev->addr != NULL) {
			if (!fu_android_bluetooth_backend_is_device_bonded(self, ev->addr)) {
				/*
				 * On LE-only devices, onDeviceConnected often fires while SMP
				 * pairing is still in progress before BOND_BONDED completes.
				 */
				g_debug("deferring unbonded Android Bluetooth connection");
				fu_android_bluetooth_backend_schedule_bond_retry(self, ev->addr);
				break;
			}
			fu_android_bluetooth_backend_cancel_bond_retry(self, ev->addr);
			fu_android_bluetooth_backend_add_device(self, ev->addr);
		}
		break;
	case FU_ANDROID_BLUETOOTH_BACKEND_EVENT_CONN_DISCONNECTED:
		if (ev->addr != NULL) {
			/*
			 * onDeviceDisconnected does not report which transport dropped.
			 * Use the ENCRYPTED_LE state snapshotted on callback arrival so
			 * closing an idle BR/EDR ACL does not evict an active BLE device,
			 * while an LE reboot disconnect during a main-thread sleep is not
			 * masked by a subsequent post-reboot reconnect.
			 */
			if (ev->le_still_connected) {
				g_debug("ignoring non-LE disconnect while LE link remains active");
				break;
			}
			fu_android_bluetooth_backend_cancel_bond_retry(self, ev->addr);
			fu_android_bluetooth_backend_remove_device(self, ev->addr);
		}
		break;
	case FU_ANDROID_BLUETOOTH_BACKEND_EVENT_MGR_SERVICE_UP:
		g_debug("bluetooth service up");
		fu_android_bluetooth_backend_bind_adapter(self, ev->adapter);
		fu_android_bluetooth_backend_enumerate_bonded(self);
		break;
	case FU_ANDROID_BLUETOOTH_BACKEND_EVENT_MGR_SERVICE_DOWN:
		g_debug("bluetooth service down");
		fu_android_bluetooth_backend_remove_all_devices(self);
		fu_android_bluetooth_backend_clear_adapter(self);
		break;
	case FU_ANDROID_BLUETOOTH_BACKEND_EVENT_MGR_BT_OFF:
		/*
		 * Keep adapter_binder across a Bluetooth off/on toggle because
		 * IBluetoothManagerCallback may emit onBluetoothOn() without a
		 * new onBluetoothServiceUp() callback.
		 */
		g_debug("bluetooth turned off");
		if (self->pending_bonds != NULL)
			g_hash_table_remove_all(self->pending_bonds);
		fu_android_bluetooth_backend_remove_all_devices(self);
		fu_android_bluetooth_backend_unregister_conn_cb(self);
		if (self->gatt_binder != NULL) {
			AIBinder_decStrong(self->gatt_binder);
			self->gatt_binder = NULL;
		}
		break;
	case FU_ANDROID_BLUETOOTH_BACKEND_EVENT_MGR_BT_ON:
		g_debug("bluetooth turned on");
		if (self->adapter_binder != NULL && self->gatt_binder == NULL) {
			self->gatt_binder = fu_android_bluetooth_backend_fetch_gatt_binder(self);
			if (self->gatt_binder != NULL)
				fu_android_bluetooth_backend_register_conn_cb(self);
		}
		fu_android_bluetooth_backend_enumerate_bonded(self);
		break;
	default:
		break;
	}
	return G_SOURCE_REMOVE;
}

static binder_status_t
fu_android_bluetooth_backend_mgr_cb_on_transact(AIBinder *binder,
						transaction_code_t code,
						const AParcel *in,
						AParcel *out)
{
	FuAndroidBluetoothBackendCbCtx *cb_ctx = AIBinder_getUserData(binder);

	if (cb_ctx == NULL || g_atomic_int_get(&cb_ctx->detached) != 0)
		return STATUS_OK;

	switch (code) {
	case FU_ANDROID_BLUETOOTH_MANAGER_CB_TX_ON_SERVICE_UP: {
		AIBinder *adapter = NULL;
		if (AParcel_readStrongBinder(in, &adapter) != STATUS_OK)
			return STATUS_BAD_VALUE;
		fu_android_bluetooth_backend_post_event(
		    cb_ctx,
		    FU_ANDROID_BLUETOOTH_BACKEND_EVENT_MGR_SERVICE_UP,
		    NULL,
		    adapter,
		    FALSE);
		break;
	}
	case FU_ANDROID_BLUETOOTH_MANAGER_CB_TX_ON_SERVICE_DOWN:
		fu_android_bluetooth_backend_post_event(
		    cb_ctx,
		    FU_ANDROID_BLUETOOTH_BACKEND_EVENT_MGR_SERVICE_DOWN,
		    NULL,
		    NULL,
		    FALSE);
		break;
	case FU_ANDROID_BLUETOOTH_MANAGER_CB_TX_ON_BT_OFF:
		fu_android_bluetooth_backend_post_event(
		    cb_ctx,
		    FU_ANDROID_BLUETOOTH_BACKEND_EVENT_MGR_BT_OFF,
		    NULL,
		    NULL,
		    FALSE);
		break;
	case FU_ANDROID_BLUETOOTH_MANAGER_CB_TX_ON_BT_ON:
		fu_android_bluetooth_backend_post_event(
		    cb_ctx,
		    FU_ANDROID_BLUETOOTH_BACKEND_EVENT_MGR_BT_ON,
		    NULL,
		    NULL,
		    FALSE);
		break;
	default:
		break;
	}
	return STATUS_OK;
}

static AIBinder_Class *
fu_android_bluetooth_backend_get_mgr_cb_class(void)
{
	static AIBinder_Class *cls = NULL;
	if (cls == NULL) {
		cls = AIBinder_Class_define(FU_ANDROID_BLUETOOTH_MANAGER_CB_DESCRIPTOR,
					    fu_android_bluetooth_backend_cb_on_create,
					    fu_android_bluetooth_backend_cb_on_destroy,
					    fu_android_bluetooth_backend_mgr_cb_on_transact);
	}
	return cls;
}

static gboolean
fu_android_bluetooth_backend_setup(FuBackend *backend,
				   FuBackendSetupFlags flags,
				   FuProgress *progress,
				   GError **error)
{
	FuAndroidBluetoothBackend *self = FU_ANDROID_BLUETOOTH_BACKEND(backend);
	AParcel *in = NULL;
	AParcel *out = NULL;
	AIBinder *adapter = NULL;
	binder_status_t rc;
	g_autoptr(GError) error_local = NULL;

	self->use_hotplug = (flags & FU_BACKEND_SETUP_FLAG_USE_HOTPLUG) != 0;

	/* non-fatal if bluetooth_manager is unavailable or running without binder */
	if (self->manager_service_name == NULL) {
		g_debug("no Android Bluetooth manager service configured, skipping backend");
		return TRUE;
	}
	self->manager_binder = fu_android_bluetooth_check_service(self->manager_service_name);
	if (self->manager_binder == NULL) {
		g_debug("binder %s service unavailable, skipping bluetooth backend",
			self->manager_service_name);
		return TRUE;
	}
	AIBinder_associateClass(self->manager_binder,
				fu_android_bluetooth_backend_get_manager_class());

	/* ensure a Binder worker thread pool is active for async callbacks */
	if (!fu_android_bluetooth_ensure_thread_pool()) {
		g_debug("binder thread pool unavailable, skipping bluetooth backend");
		return TRUE;
	}

	/* register with IBluetoothManager to obtain IBluetooth and track adapter state */
	self->manager_cb_ctx = fu_android_bluetooth_backend_cb_ctx_new(self, NULL);
	self->manager_callback =
	    AIBinder_new(fu_android_bluetooth_backend_get_mgr_cb_class(),
			 fu_android_bluetooth_backend_cb_ctx_ref(self->manager_cb_ctx));
	if (self->manager_callback == NULL) {
		fu_android_bluetooth_backend_cb_ctx_unref(self->manager_cb_ctx);
		fu_android_bluetooth_backend_cb_ctx_detach(&self->manager_cb_ctx);
		g_debug("failed to create IBluetoothManagerCallback binder");
		return TRUE;
	}

	rc = AIBinder_prepareTransaction(self->manager_binder, &in);
	if (rc != STATUS_OK) {
		g_debug("failed to prepare registerAdapter transaction: %d", (gint)rc);
		return TRUE;
	}
	rc = AParcel_writeStrongBinder(in, self->manager_callback);
	if (rc == STATUS_OK)
		rc = AParcel_writeInt32(in, 0); /* @nullable UserHandle user = null */
	if (rc != STATUS_OK) {
		AParcel_delete(in);
		g_debug("failed to marshal registerAdapter arguments: %d", (gint)rc);
		return TRUE;
	}

	rc = AIBinder_transact(self->manager_binder,
			       FU_ANDROID_BLUETOOTH_MANAGER_TX_REGISTER_ADAPTER,
			       &in,
			       &out,
			       0);
	if (rc != STATUS_OK || out == NULL) {
		if (out != NULL)
			AParcel_delete(out);
		g_debug("IBluetoothManager::registerAdapter() failed: %d", (gint)rc);
		return TRUE;
	}

	if (fu_android_bluetooth_parcel_check_status(out, &error_local))
		AParcel_readStrongBinder(out, &adapter);
	else
		g_debug("IBluetoothManager::registerAdapter() exception: %s", error_local->message);
	AParcel_delete(out);

	if (adapter != NULL) {
		fu_android_bluetooth_backend_bind_adapter(self, adapter);
		AIBinder_decStrong(adapter);
	} else {
		g_debug("bluetooth adapter currently disabled or unavailable");
	}

	return TRUE;
}

static gboolean
fu_android_bluetooth_backend_coldplug(FuBackend *backend, FuProgress *progress, GError **error)
{
	FuAndroidBluetoothBackend *self = FU_ANDROID_BLUETOOTH_BACKEND(backend);

	fu_android_bluetooth_backend_enumerate_bonded(self);
	return TRUE;
}

static void
fu_android_bluetooth_backend_finalize(GObject *object)
{
	FuAndroidBluetoothBackend *self = FU_ANDROID_BLUETOOTH_BACKEND(object);

	fu_android_bluetooth_backend_clear_adapter(self);

	if (self->manager_binder != NULL && self->manager_callback != NULL) {
		AParcel *in = NULL;
		AParcel *out = NULL;
		if (AIBinder_prepareTransaction(self->manager_binder, &in) == STATUS_OK) {
			if (AParcel_writeStrongBinder(in, self->manager_callback) == STATUS_OK) {
				AIBinder_transact(
				    self->manager_binder,
				    FU_ANDROID_BLUETOOTH_MANAGER_TX_UNREGISTER_ADAPTER,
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

	fu_android_bluetooth_backend_cb_ctx_detach(&self->manager_cb_ctx);
	g_clear_pointer(&self->pending_bonds, g_hash_table_unref);
	if (self->manager_callback != NULL)
		AIBinder_decStrong(self->manager_callback);
	if (self->manager_binder != NULL)
		AIBinder_decStrong(self->manager_binder);
	g_free(self->manager_service_name);

	G_OBJECT_CLASS(fu_android_bluetooth_backend_parent_class)->finalize(object);
}

static void
fu_android_bluetooth_backend_get_property(GObject *object,
					  guint prop_id,
					  GValue *value,
					  GParamSpec *pspec)
{
	FuAndroidBluetoothBackend *self = FU_ANDROID_BLUETOOTH_BACKEND(object);

	switch (prop_id) {
	case PROP_MANAGER_SERVICE_NAME:
		g_value_set_string(value, self->manager_service_name);
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID(object, prop_id, pspec);
		break;
	}
}

static void
fu_android_bluetooth_backend_set_property(GObject *object,
					  guint prop_id,
					  const GValue *value,
					  GParamSpec *pspec)
{
	FuAndroidBluetoothBackend *self = FU_ANDROID_BLUETOOTH_BACKEND(object);

	switch (prop_id) {
	case PROP_MANAGER_SERVICE_NAME:
		g_free(self->manager_service_name);
		self->manager_service_name = g_value_dup_string(value);
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID(object, prop_id, pspec);
		break;
	}
}

static void
fu_android_bluetooth_backend_init(FuAndroidBluetoothBackend *self)
{
	self->manager_service_name = g_strdup(FU_ANDROID_BLUETOOTH_MANAGER_SERVICE);
	self->pending_bonds =
	    g_hash_table_new_full(g_str_hash,
				  g_str_equal,
				  NULL,
				  (GDestroyNotify)fu_android_bluetooth_backend_pending_bond_free);
}

static void
fu_android_bluetooth_backend_class_init(FuAndroidBluetoothBackendClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS(klass);
	FuBackendClass *backend_class = FU_BACKEND_CLASS(klass);
	GParamSpec *pspec;

	object_class->finalize = fu_android_bluetooth_backend_finalize;
	object_class->get_property = fu_android_bluetooth_backend_get_property;
	object_class->set_property = fu_android_bluetooth_backend_set_property;
	backend_class->setup = fu_android_bluetooth_backend_setup;
	backend_class->coldplug = fu_android_bluetooth_backend_coldplug;

	pspec = g_param_spec_string("manager-service-name",
				    NULL,
				    NULL,
				    FU_ANDROID_BLUETOOTH_MANAGER_SERVICE,
				    G_PARAM_READWRITE | G_PARAM_STATIC_NAME);
	g_object_class_install_property(object_class, PROP_MANAGER_SERVICE_NAME, pspec);
}

FuBackend *
fu_android_bluetooth_backend_new(FuContext *ctx)
{
	return FU_BACKEND(g_object_new(FU_TYPE_ANDROID_BLUETOOTH_BACKEND,
				       "name",
				       "android-bluetooth",
				       "context",
				       ctx,
				       "device-gtype",
				       FU_TYPE_BLUETOOTH_DEVICE,
				       NULL));
}
