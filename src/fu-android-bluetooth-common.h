/*
 * Copyright 2026 Harsha Muttavarapu <harshams@google.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#include "fu-android-bluetooth-struct.h"
#include <android/binder_ibinder.h>
#include <android/binder_parcel.h>
#include <android/binder_status.h>

G_BEGIN_DECLS

/* Android Bluetooth Binder service and interface descriptors */
#define FU_ANDROID_BLUETOOTH_MANAGER_SERVICE	   "bluetooth_manager"
#define FU_ANDROID_BLUETOOTH_MANAGER_DESCRIPTOR	   "android.bluetooth.IBluetoothManager"
#define FU_ANDROID_BLUETOOTH_MANAGER_CB_DESCRIPTOR "android.bluetooth.IBluetoothManagerCallback"
#define FU_ANDROID_BLUETOOTH_ADAPTER_DESCRIPTOR	   "android.bluetooth.IBluetooth"
#define FU_ANDROID_BLUETOOTH_CONNECTION_CB_DESCRIPTOR                                              \
	"android.bluetooth.IBluetoothConnectionCallback"
#define FU_ANDROID_BLUETOOTH_GATT_DESCRIPTOR	"android.bluetooth.IBluetoothGatt"
#define FU_ANDROID_BLUETOOTH_GATT_CB_DESCRIPTOR "android.bluetooth.IBluetoothGattCallback"

/* BluetoothGattConnectionSettings defaults */
#define FU_ANDROID_BLUETOOTH_PATHLOSS_NOT_SET (-1)
#define FU_ANDROID_BLUETOOTH_RSSI_NOT_SET     (-128)

/* GATT defaults */
#define FU_ANDROID_BLUETOOTH_DEFAULT_MTU	    23
#define FU_ANDROID_BLUETOOTH_ATT_HDR_SZ		    3
#define FU_ANDROID_BLUETOOTH_DEFAULT_BATTERY_THRESH 20

/* Standard GATT UUIDs */
#define FU_ANDROID_BLUETOOTH_UUID_CCCD		"00002902-0000-1000-8000-00805f9b34fb"
#define FU_ANDROID_BLUETOOTH_UUID_BATTERY_LEVEL "00002a19-0000-1000-8000-00805f9b34fb"

/* Bounded synchronous GATT timeouts (ms) */
#define FU_ANDROID_BLUETOOTH_TIMEOUT_REGISTER_MS 2000
#define FU_ANDROID_BLUETOOTH_TIMEOUT_CONNECT_MS	 5000
#define FU_ANDROID_BLUETOOTH_TIMEOUT_DISCOVER_MS 10000
#define FU_ANDROID_BLUETOOTH_TIMEOUT_GATT_IO_MS	 5000

typedef struct {
	gchar *address;
	gint32 address_type;
} FuAndroidBluetoothAddr;

typedef struct {
	gchar *uuid;
	gint32 handle;
	gint32 cccd_handle;
	gint32 properties;
	gint32 write_type;
} FuAndroidBluetoothGattChar;

typedef struct {
	gchar *uuid;
	gint32 instance_id;
	gint32 service_type;
	GPtrArray *characteristics; /* element-type FuAndroidBluetoothGattChar */
} FuAndroidBluetoothGattService;

void
fu_android_bluetooth_addr_free(FuAndroidBluetoothAddr *addr);
G_DEFINE_AUTOPTR_CLEANUP_FUNC(FuAndroidBluetoothAddr, fu_android_bluetooth_addr_free)

void
fu_android_bluetooth_gatt_char_free(FuAndroidBluetoothGattChar *gatt_char);
G_DEFINE_AUTOPTR_CLEANUP_FUNC(FuAndroidBluetoothGattChar, fu_android_bluetooth_gatt_char_free)

void
fu_android_bluetooth_gatt_service_free(FuAndroidBluetoothGattService *service);
G_DEFINE_AUTOPTR_CLEANUP_FUNC(FuAndroidBluetoothGattService, fu_android_bluetooth_gatt_service_free)

gchar *
fu_android_bluetooth_uuid_from_parts(gint64 msb, gint64 lsb);
gchar *
fu_android_bluetooth_pnp_id_to_modalias(const guint8 *buf, gsize bufsz, GError **error);
gchar *
fu_android_bluetooth_anonymize_address(const gchar *address) G_GNUC_NON_NULL(1);

gboolean
fu_android_bluetooth_binder_status_to_error(binder_status_t status, const gchar *op, GError **error)
    G_GNUC_NON_NULL(2);
gboolean
fu_android_bluetooth_parcel_check_status(const AParcel *reply, GError **error) G_GNUC_NON_NULL(1);

binder_status_t
fu_android_bluetooth_parcel_write_string(AParcel *parcel, const gchar *str) G_GNUC_NON_NULL(1);
gchar *
fu_android_bluetooth_parcel_read_string(const AParcel *parcel, GError **error) G_GNUC_NON_NULL(1);
binder_status_t
fu_android_bluetooth_parcel_write_byte_array(AParcel *parcel, GByteArray *buf)
    G_GNUC_NON_NULL(1, 2);
GByteArray *
fu_android_bluetooth_parcel_read_byte_array(const AParcel *parcel, GError **error)
    G_GNUC_NON_NULL(1);

binder_status_t
fu_android_bluetooth_parcel_write_device(AParcel *parcel, const gchar *address, gint32 address_type)
    G_GNUC_NON_NULL(1, 2);
FuAndroidBluetoothAddr *
fu_android_bluetooth_parcel_read_device(const AParcel *parcel, GError **error) G_GNUC_NON_NULL(1);
GPtrArray *
fu_android_bluetooth_parcel_read_device_list(const AParcel *parcel, GError **error)
    G_GNUC_NON_NULL(1);

binder_status_t
fu_android_bluetooth_parcel_write_attribution_source(AParcel *parcel) G_GNUC_NON_NULL(1);
binder_status_t
fu_android_bluetooth_parcel_write_connection_settings(AParcel *parcel) G_GNUC_NON_NULL(1);
GPtrArray *
fu_android_bluetooth_parcel_read_gatt_service_list(const AParcel *parcel, GError **error)
    G_GNUC_NON_NULL(1);

/* dynamic platform libbinder_ndk entry points (safe on host Bionic stub) */
AIBinder *
fu_android_bluetooth_check_service(const gchar *name) G_GNUC_NON_NULL(1);
gboolean
fu_android_bluetooth_ensure_thread_pool(void);

G_END_DECLS
