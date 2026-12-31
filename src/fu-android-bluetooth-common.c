/*
 * Copyright 2026 Harsha Muttavarapu <harshams@google.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define G_LOG_DOMAIN "FuAndroidBluetooth"

#include "config.h"

#include "fu-android-bluetooth-common.h"

#include <dlfcn.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>

/* cap incoming parcel list counts against malformed IPC payloads */
#define FU_ANDROID_BLUETOOTH_MAX_PARCEL_ITEMS 1024

typedef AIBinder *(*FuAndroidCheckServiceFn)(const char *instance); /* nocheck:name */
typedef bool (*FuAndroidIsThreadPoolStartedFn)(void);		    /* nocheck:name */
typedef bool (*FuAndroidSetThreadPoolMaxFn)(uint32_t num_threads);  /* nocheck:name */
typedef void (*FuAndroidStartThreadPoolFn)(void);		    /* nocheck:name */

void
fu_android_bluetooth_addr_free(FuAndroidBluetoothAddr *addr)
{
	if (addr == NULL)
		return;
	g_free(addr->address);
	g_free(addr);
}

void
fu_android_bluetooth_gatt_char_free(FuAndroidBluetoothGattChar *gatt_char)
{
	if (gatt_char == NULL)
		return;
	g_free(gatt_char->uuid);
	g_free(gatt_char);
}

void
fu_android_bluetooth_gatt_service_free(FuAndroidBluetoothGattService *service)
{
	if (service == NULL)
		return;
	g_free(service->uuid);
	if (service->characteristics != NULL)
		g_ptr_array_unref(service->characteristics);
	g_free(service);
}

gchar *
fu_android_bluetooth_uuid_from_parts(gint64 msb, gint64 lsb)
{
	guint64 umsb = (guint64)msb;
	guint64 ulsb = (guint64)lsb;

	return g_strdup_printf("%08x-%04x-%04x-%04x-%012" G_GINT64_MODIFIER "x",
			       (guint32)(umsb >> 32),
			       (guint32)((umsb >> 16) & 0xffff),
			       (guint32)(umsb & 0xffff),
			       (guint32)((ulsb >> 48) & 0xffff),
			       (guint64)(ulsb & G_GUINT64_CONSTANT(0xffffffffffff)));
}

/* parse standard 7-byte Bluetooth DIS PnP ID (0x2A50) into a modalias string */
gchar *
fu_android_bluetooth_pnp_id_to_modalias(const guint8 *buf, gsize bufsz, GError **error)
{
	const gchar *prefix;
	FuAndroidBluetoothPnpVendorSource vendor_src;
	g_autoptr(FuStructAndroidBluetoothPnpId) st = NULL;

	g_return_val_if_fail(buf != NULL || bufsz == 0, NULL);
	g_return_val_if_fail(error == NULL || *error == NULL, NULL);

	if (buf == NULL || bufsz < FU_STRUCT_ANDROID_BLUETOOTH_PNP_ID_SIZE) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "PnP ID payload too short: %" G_GSIZE_FORMAT " bytes",
			    bufsz);
		return NULL;
	}

	st = fu_struct_android_bluetooth_pnp_id_parse(buf, bufsz, 0x0, error);
	if (st == NULL)
		return NULL;

	vendor_src = fu_struct_android_bluetooth_pnp_id_get_vendor_id_source(st);
	if (vendor_src == FU_ANDROID_BLUETOOTH_PNP_VENDOR_SOURCE_BLUETOOTH) {
		prefix = "bluetooth";
	} else if (vendor_src == FU_ANDROID_BLUETOOTH_PNP_VENDOR_SOURCE_USB) {
		prefix = "usb";
	} else {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "unsupported PnP ID vendor source: 0x%02x",
			    (guint)vendor_src);
		return NULL;
	}

	return g_strdup_printf("%s:v%04Xp%04Xd%04X",
			       prefix,
			       fu_struct_android_bluetooth_pnp_id_get_vendor_id(st),
			       fu_struct_android_bluetooth_pnp_id_get_product_id(st),
			       fu_struct_android_bluetooth_pnp_id_get_product_version(st));
}

/* redact the first three octets of a BD_ADDR for diagnostic logs */
gchar *
fu_android_bluetooth_anonymize_address(const gchar *address)
{
	gsize len;

	g_return_val_if_fail(address != NULL, NULL);

	len = strlen(address);
	if (len == 17 && address[2] == ':' && address[5] == ':' && address[8] == ':' &&
	    address[11] == ':' && address[14] == ':') {
		return g_strdup_printf("XX:XX:XX:%s", address + 9);
	}
	return g_strdup("XX:XX:XX:XX:XX:XX");
}

gboolean
fu_android_bluetooth_binder_status_to_error(binder_status_t status, const gchar *op, GError **error)
{
	g_return_val_if_fail(op != NULL, FALSE);
	g_return_val_if_fail(error == NULL || *error == NULL, FALSE);

	if (status == STATUS_OK)
		return TRUE;

	if (status == STATUS_TIMED_OUT) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_TIMED_OUT,
			    "binder %s timed out (%d)",
			    op,
			    (gint)status);
		return FALSE;
	}
	if (status == STATUS_PERMISSION_DENIED) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_PERMISSION_DENIED,
			    "binder %s permission denied (%d)",
			    op,
			    (gint)status);
		return FALSE;
	}
	g_set_error(error,
		    FWUPD_ERROR,
		    FWUPD_ERROR_INTERNAL,
		    "binder %s failed with status %d",
		    op,
		    (gint)status);
	return FALSE;
}

gboolean
fu_android_bluetooth_parcel_check_status(const AParcel *reply, GError **error)
{
	AStatus *astatus = NULL;
	binder_status_t rc;

	g_return_val_if_fail(reply != NULL, FALSE);
	g_return_val_if_fail(error == NULL || *error == NULL, FALSE);

	rc = AParcel_readStatusHeader(reply, &astatus);
	if (rc != STATUS_OK) {
		if (astatus != NULL)
			AStatus_delete(astatus);
		return fu_android_bluetooth_binder_status_to_error(rc, "readStatusHeader", error);
	}
	if (astatus == NULL)
		return TRUE;
	if (!AStatus_isOk(astatus)) {
		binder_exception_t ex = AStatus_getExceptionCode(astatus);
		const char *msg = AStatus_getMessage(astatus);
		gint err_code = (ex == EX_SECURITY) ? FWUPD_ERROR_PERMISSION_DENIED
						    : FWUPD_ERROR_INTERNAL;
		g_set_error(error,
			    FWUPD_ERROR,
			    err_code,
			    "Android Bluetooth Binder exception %d: %s",
			    (gint)ex,
			    (msg != NULL && msg[0] != '\0') ? msg : "unknown error");
		AStatus_delete(astatus);
		return FALSE;
	}
	AStatus_delete(astatus);
	return TRUE;
}

binder_status_t
fu_android_bluetooth_parcel_write_string(AParcel *parcel, const gchar *str)
{
	g_return_val_if_fail(parcel != NULL, STATUS_BAD_VALUE);

	if (str == NULL)
		return AParcel_writeString(parcel, NULL, -1);
	return AParcel_writeString(parcel, str, (int32_t)strlen(str));
}

static bool
fu_android_bluetooth_string_allocator_cb(void *string_data, int32_t length, char **buffer)
{
	gchar **out = (gchar **)string_data;

	if (length < 0) {
		*out = NULL;
		return true;
	}
	*out = g_malloc0((gsize)length + 1);
	*buffer = *out;
	return true;
}

gchar *
fu_android_bluetooth_parcel_read_string(const AParcel *parcel, GError **error)
{
	g_autofree gchar *str = NULL;
	binder_status_t rc;

	g_return_val_if_fail(parcel != NULL, NULL);
	g_return_val_if_fail(error == NULL || *error == NULL, NULL);

	rc = AParcel_readString(parcel, &str, fu_android_bluetooth_string_allocator_cb);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_binder_status_to_error(rc, "readString", error);
		return NULL;
	}
	return g_steal_pointer(&str);
}

binder_status_t
fu_android_bluetooth_parcel_write_byte_array(AParcel *parcel, GByteArray *buf)
{
	g_return_val_if_fail(parcel != NULL, STATUS_BAD_VALUE);
	g_return_val_if_fail(buf != NULL, STATUS_BAD_VALUE);

	return AParcel_writeByteArray(parcel, (const int8_t *)buf->data, (int32_t)buf->len);
}

static bool
fu_android_bluetooth_byte_array_allocator_cb(void *array_data, int32_t length, int8_t **out_buffer)
{
	GByteArray **out = (GByteArray **)array_data;

	if (length < 0) {
		*out = NULL;
		return true;
	}
	*out = g_byte_array_sized_new((guint)length);
	g_byte_array_set_size(*out, (guint)length);
	*out_buffer = (int8_t *)(*out)->data;
	return true;
}

GByteArray *
fu_android_bluetooth_parcel_read_byte_array(const AParcel *parcel, GError **error)
{
	g_autoptr(GByteArray) buf = NULL;
	binder_status_t rc;

	g_return_val_if_fail(parcel != NULL, NULL);
	g_return_val_if_fail(error == NULL || *error == NULL, NULL);

	rc = AParcel_readByteArray(parcel, &buf, fu_android_bluetooth_byte_array_allocator_cb);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_binder_status_to_error(rc, "readByteArray", error);
		return NULL;
	}
	if (buf == NULL)
		return g_byte_array_new();
	return g_steal_pointer(&buf);
}

/* write typed BluetoothDevice parcelable: present(1), address(String), addressType(int32) */
binder_status_t
fu_android_bluetooth_parcel_write_device(AParcel *parcel, const gchar *address, gint32 address_type)
{
	binder_status_t rc;

	g_return_val_if_fail(parcel != NULL, STATUS_BAD_VALUE);
	g_return_val_if_fail(address != NULL, STATUS_BAD_VALUE);

	rc = AParcel_writeInt32(parcel, 1);
	if (rc != STATUS_OK)
		return rc;
	rc = fu_android_bluetooth_parcel_write_string(parcel, address);
	if (rc != STATUS_OK)
		return rc;
	return AParcel_writeInt32(parcel, address_type);
}

static FuAndroidBluetoothAddr *
fu_android_bluetooth_parcel_read_device_body(const AParcel *parcel, GError **error)
{
	g_autoptr(FuAndroidBluetoothAddr) addr = g_new0(FuAndroidBluetoothAddr, 1);
	binder_status_t rc;

	addr->address = fu_android_bluetooth_parcel_read_string(parcel, error);
	if (addr->address == NULL) {
		if (error != NULL && *error == NULL) {
			g_set_error_literal(error,
					    FWUPD_ERROR,
					    FWUPD_ERROR_INVALID_DATA,
					    "BluetoothDevice parcel contained NULL address");
			return NULL;
		}
		return NULL;
	}
	rc = AParcel_readInt32(parcel, &addr->address_type);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_binder_status_to_error(rc, "readInt32(addressType)", error);
		return NULL;
	}
	return g_steal_pointer(&addr);
}

FuAndroidBluetoothAddr *
fu_android_bluetooth_parcel_read_device(const AParcel *parcel, GError **error)
{
	int32_t present = 0;
	binder_status_t rc;

	g_return_val_if_fail(parcel != NULL, NULL);
	g_return_val_if_fail(error == NULL || *error == NULL, NULL);

	rc = AParcel_readInt32(parcel, &present);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_binder_status_to_error(rc, "readInt32(device)", error);
		return NULL;
	}
	if (present == 0) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "BluetoothDevice parcel was NULL");
		return NULL;
	}
	return fu_android_bluetooth_parcel_read_device_body(parcel, error);
}

GPtrArray *
fu_android_bluetooth_parcel_read_device_list(const AParcel *parcel, GError **error)
{
	int32_t count = 0;
	binder_status_t rc;
	g_autoptr(GPtrArray) devices =
	    g_ptr_array_new_with_free_func((GDestroyNotify)fu_android_bluetooth_addr_free);

	g_return_val_if_fail(parcel != NULL, NULL);
	g_return_val_if_fail(error == NULL || *error == NULL, NULL);

	rc = AParcel_readInt32(parcel, &count);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_binder_status_to_error(rc, "readInt32(deviceList)", error);
		return NULL;
	}
	if (count <= 0)
		return g_steal_pointer(&devices);
	if (count > FU_ANDROID_BLUETOOTH_MAX_PARCEL_ITEMS) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "BluetoothDevice list too large: %d",
			    (gint)count);
		return NULL;
	}
	for (int32_t i = 0; i < count; i++) {
		int32_t present = 0;
		g_autoptr(FuAndroidBluetoothAddr) addr = NULL;

		rc = AParcel_readInt32(parcel, &present);
		if (rc != STATUS_OK) {
			fu_android_bluetooth_binder_status_to_error(rc, "readInt32(elem)", error);
			return NULL;
		}
		if (present == 0)
			continue;
		addr = fu_android_bluetooth_parcel_read_device_body(parcel, error);
		if (addr == NULL)
			return NULL;
		g_ptr_array_add(devices, g_steal_pointer(&addr));
	}
	return g_steal_pointer(&devices);
}

/*
 * write typed android.content.AttributionSource (wraps structured AIDL
 * AttributionSourceState parcelable) for the current native daemon process
 */
binder_status_t
fu_android_bluetooth_parcel_write_attribution_source(AParcel *parcel)
{
	int32_t start_pos;
	int32_t end_pos;
	binder_status_t rc;

	g_return_val_if_fail(parcel != NULL, STATUS_BAD_VALUE);

	/* typed object presence flag */
	rc = AParcel_writeInt32(parcel, 1);
	if (rc != STATUS_OK)
		return rc;

	/* AttributionSourceState structured parcelable header */
	start_pos = AParcel_getDataPosition(parcel);
	rc = AParcel_writeInt32(parcel, 0);
	if (rc != STATUS_OK)
		return rc;

	/* pid, uid, deviceId (DEVICE_ID_DEFAULT = 0) */
	rc = AParcel_writeInt32(parcel, (int32_t)getpid());
	if (rc != STATUS_OK)
		return rc;
	rc = AParcel_writeInt32(parcel, (int32_t)getuid());
	if (rc != STATUS_OK)
		return rc;
	rc = AParcel_writeInt32(parcel, 0);
	if (rc != STATUS_OK)
		return rc;

	/* packageName (null), attributionTag ("fwupd"), token (null) */
	rc = fu_android_bluetooth_parcel_write_string(parcel, NULL);
	if (rc != STATUS_OK)
		return rc;
	rc = fu_android_bluetooth_parcel_write_string(parcel, "fwupd");
	if (rc != STATUS_OK)
		return rc;
	rc = AParcel_writeStrongBinder(parcel, NULL);
	if (rc != STATUS_OK)
		return rc;

	/* renouncedPermissions (null string array = -1), next (empty parcelable array = 0) */
	rc = AParcel_writeInt32(parcel, -1);
	if (rc != STATUS_OK)
		return rc;
	rc = AParcel_writeInt32(parcel, 0);
	if (rc != STATUS_OK)
		return rc;

	/* backpatch structured parcelable byte size */
	end_pos = AParcel_getDataPosition(parcel);
	rc = AParcel_setDataPosition(parcel, start_pos);
	if (rc != STATUS_OK)
		return rc;
	rc = AParcel_writeInt32(parcel, end_pos - start_pos);
	if (rc != STATUS_OK)
		return rc;
	return AParcel_setDataPosition(parcel, end_pos);
}

/* write typed BluetoothGattConnectionSettings.InnerParcel for direct LE GATT client */
binder_status_t
fu_android_bluetooth_parcel_write_connection_settings(AParcel *parcel)
{
	binder_status_t rc;

	g_return_val_if_fail(parcel != NULL, STATUS_BAD_VALUE);

	/* typed object presence flag */
	rc = AParcel_writeInt32(parcel, 1);
	if (rc != STATUS_OK)
		return rc;
	/* isDirectConnection = true */
	rc = AParcel_writeBool(parcel, true);
	if (rc != STATUS_OK)
		return rc;
	/* transport = TRANSPORT_LE */
	rc = AParcel_writeInt32(parcel, FU_ANDROID_BLUETOOTH_TRANSPORT_LE);
	if (rc != STATUS_OK)
		return rc;
	/* isOpportunistic = false */
	rc = AParcel_writeBool(parcel, false);
	if (rc != STATUS_OK)
		return rc;
	/* isAutoMtuEnabled = true */
	rc = AParcel_writeBool(parcel, true);
	if (rc != STATUS_OK)
		return rc;
	/* pathlossThresholdDb, rssiThresholdDbm */
	rc = AParcel_writeInt32(parcel, FU_ANDROID_BLUETOOTH_PATHLOSS_NOT_SET);
	if (rc != STATUS_OK)
		return rc;
	return AParcel_writeInt32(parcel, FU_ANDROID_BLUETOOTH_RSSI_NOT_SET);
}

static gchar *
fu_android_bluetooth_parcel_read_uuid(const AParcel *parcel, GError **error)
{
	int64_t msb = 0;
	int64_t lsb = 0;
	binder_status_t rc;

	rc = AParcel_readInt64(parcel, &msb);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_binder_status_to_error(rc, "readInt64(uuidMsb)", error);
		return NULL;
	}
	rc = AParcel_readInt64(parcel, &lsb);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_binder_status_to_error(rc, "readInt64(uuidLsb)", error);
		return NULL;
	}
	return fu_android_bluetooth_uuid_from_parts(msb, lsb);
}

static FuAndroidBluetoothGattChar *
fu_android_bluetooth_parcel_read_gatt_char(const AParcel *parcel, GError **error)
{
	int32_t permissions = 0;
	int32_t key_size = 0;
	int32_t desc_count = 0;
	binder_status_t rc;
	g_autoptr(FuAndroidBluetoothGattChar) gatt_char = g_new0(FuAndroidBluetoothGattChar, 1);

	gatt_char->uuid = fu_android_bluetooth_parcel_read_uuid(parcel, error);
	if (gatt_char->uuid == NULL)
		return NULL;
	rc = AParcel_readInt32(parcel, &gatt_char->handle);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_binder_status_to_error(rc, "readInt32(charHandle)", error);
		return NULL;
	}
	rc = AParcel_readInt32(parcel, &gatt_char->properties);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_binder_status_to_error(rc, "readInt32(charProps)", error);
		return NULL;
	}
	rc = AParcel_readInt32(parcel, &permissions);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_binder_status_to_error(rc, "readInt32(charPerms)", error);
		return NULL;
	}
	rc = AParcel_readInt32(parcel, &key_size);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_binder_status_to_error(rc, "readInt32(charKeySize)", error);
		return NULL;
	}
	rc = AParcel_readInt32(parcel, &gatt_char->write_type);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_binder_status_to_error(rc, "readInt32(charWriteType)", error);
		return NULL;
	}

	/* read typed descriptor list and capture CCCD (0x2902) handle if present */
	rc = AParcel_readInt32(parcel, &desc_count);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_binder_status_to_error(rc, "readInt32(descCount)", error);
		return NULL;
	}
	if (desc_count > FU_ANDROID_BLUETOOTH_MAX_PARCEL_ITEMS) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "GATT descriptor list too large: %d",
			    (gint)desc_count);
		return NULL;
	}
	for (int32_t i = 0; i < desc_count; i++) {
		int32_t present = 0;
		int32_t desc_handle = 0;
		int32_t desc_perms = 0;
		g_autofree gchar *desc_uuid = NULL;

		rc = AParcel_readInt32(parcel, &present);
		if (rc != STATUS_OK) {
			fu_android_bluetooth_binder_status_to_error(rc,
								    "readInt32(descPresent)",
								    error);
			return NULL;
		}
		if (present == 0)
			continue;
		desc_uuid = fu_android_bluetooth_parcel_read_uuid(parcel, error);
		if (desc_uuid == NULL)
			return NULL;
		rc = AParcel_readInt32(parcel, &desc_handle);
		if (rc != STATUS_OK) {
			fu_android_bluetooth_binder_status_to_error(rc,
								    "readInt32(descHandle)",
								    error);
			return NULL;
		}
		rc = AParcel_readInt32(parcel, &desc_perms);
		if (rc != STATUS_OK) {
			fu_android_bluetooth_binder_status_to_error(rc,
								    "readInt32(descPerms)",
								    error);
			return NULL;
		}
		if (g_ascii_strcasecmp(desc_uuid, FU_ANDROID_BLUETOOTH_UUID_CCCD) == 0)
			gatt_char->cccd_handle = desc_handle;
	}

	return g_steal_pointer(&gatt_char);
}

static FuAndroidBluetoothGattService *
fu_android_bluetooth_parcel_read_gatt_service(const AParcel *parcel, GError **error)
{
	int32_t char_count = 0;
	int32_t incl_count = 0;
	binder_status_t rc;
	g_autoptr(FuAndroidBluetoothGattService) service = g_new0(FuAndroidBluetoothGattService, 1);

	service->characteristics =
	    g_ptr_array_new_with_free_func((GDestroyNotify)fu_android_bluetooth_gatt_char_free);

	service->uuid = fu_android_bluetooth_parcel_read_uuid(parcel, error);
	if (service->uuid == NULL)
		return NULL;
	rc = AParcel_readInt32(parcel, &service->instance_id);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_binder_status_to_error(rc, "readInt32(svcInstance)", error);
		return NULL;
	}
	rc = AParcel_readInt32(parcel, &service->service_type);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_binder_status_to_error(rc, "readInt32(svcType)", error);
		return NULL;
	}

	/* read typed characteristics list */
	rc = AParcel_readInt32(parcel, &char_count);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_binder_status_to_error(rc, "readInt32(charCount)", error);
		return NULL;
	}
	if (char_count > FU_ANDROID_BLUETOOTH_MAX_PARCEL_ITEMS) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "GATT characteristic list too large: %d",
			    (gint)char_count);
		return NULL;
	}
	for (int32_t i = 0; i < char_count; i++) {
		int32_t present = 0;
		g_autoptr(FuAndroidBluetoothGattChar) gatt_char = NULL;

		rc = AParcel_readInt32(parcel, &present);
		if (rc != STATUS_OK) {
			fu_android_bluetooth_binder_status_to_error(rc,
								    "readInt32(charPresent)",
								    error);
			return NULL;
		}
		if (present == 0)
			continue;
		gatt_char = fu_android_bluetooth_parcel_read_gatt_char(parcel, error);
		if (gatt_char == NULL)
			return NULL;
		g_ptr_array_add(service->characteristics, g_steal_pointer(&gatt_char));
	}

	/* skip typed included-services list to keep parcel cursor aligned */
	rc = AParcel_readInt32(parcel, &incl_count);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_binder_status_to_error(rc, "readInt32(inclCount)", error);
		return NULL;
	}
	if (incl_count > FU_ANDROID_BLUETOOTH_MAX_PARCEL_ITEMS) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "GATT included-service list too large: %d",
			    (gint)incl_count);
		return NULL;
	}
	for (int32_t i = 0; i < incl_count; i++) {
		int32_t present = 0;
		int32_t incl_instance = 0;
		int32_t incl_type = 0;
		g_autofree gchar *incl_uuid = NULL;

		rc = AParcel_readInt32(parcel, &present);
		if (rc != STATUS_OK) {
			fu_android_bluetooth_binder_status_to_error(rc,
								    "readInt32(inclPresent)",
								    error);
			return NULL;
		}
		if (present == 0)
			continue;
		incl_uuid = fu_android_bluetooth_parcel_read_uuid(parcel, error);
		if (incl_uuid == NULL)
			return NULL;
		rc = AParcel_readInt32(parcel, &incl_instance);
		if (rc != STATUS_OK) {
			fu_android_bluetooth_binder_status_to_error(rc,
								    "readInt32(inclInstance)",
								    error);
			return NULL;
		}
		rc = AParcel_readInt32(parcel, &incl_type);
		if (rc != STATUS_OK) {
			fu_android_bluetooth_binder_status_to_error(rc,
								    "readInt32(inclType)",
								    error);
			return NULL;
		}
	}

	return g_steal_pointer(&service);
}

GPtrArray *
fu_android_bluetooth_parcel_read_gatt_service_list(const AParcel *parcel, GError **error)
{
	int32_t count = 0;
	binder_status_t rc;
	g_autoptr(GPtrArray) services =
	    g_ptr_array_new_with_free_func((GDestroyNotify)fu_android_bluetooth_gatt_service_free);

	g_return_val_if_fail(parcel != NULL, NULL);
	g_return_val_if_fail(error == NULL || *error == NULL, NULL);

	rc = AParcel_readInt32(parcel, &count);
	if (rc != STATUS_OK) {
		fu_android_bluetooth_binder_status_to_error(rc, "readInt32(serviceList)", error);
		return NULL;
	}
	if (count <= 0)
		return g_steal_pointer(&services);
	if (count > FU_ANDROID_BLUETOOTH_MAX_PARCEL_ITEMS) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "GATT service list too large: %d",
			    (gint)count);
		return NULL;
	}
	for (int32_t i = 0; i < count; i++) {
		int32_t present = 0;
		g_autoptr(FuAndroidBluetoothGattService) service = NULL;

		rc = AParcel_readInt32(parcel, &present);
		if (rc != STATUS_OK) {
			fu_android_bluetooth_binder_status_to_error(rc,
								    "readInt32(svcPresent)",
								    error);
			return NULL;
		}
		if (present == 0)
			continue;
		service = fu_android_bluetooth_parcel_read_gatt_service(parcel, error);
		if (service == NULL)
			return NULL;
		g_ptr_array_add(services, g_steal_pointer(&service));
	}
	return g_steal_pointer(&services);
}

static gpointer
fu_android_bluetooth_resolve_binder_sym(const gchar *symbol)
{
	gpointer fn = dlsym(RTLD_DEFAULT, symbol);
	if (fn == NULL) {
		void *handle = dlopen("libbinder_ndk.so", RTLD_LAZY | RTLD_NOLOAD);
		if (handle == NULL)
			handle = dlopen("libbinder_ndk.so", RTLD_LAZY);
		if (handle != NULL)
			fn = dlsym(handle, symbol);
	}
	return fn;
}

AIBinder *
fu_android_bluetooth_check_service(const gchar *name)
{
	FuAndroidCheckServiceFn check_service_fn;

	g_return_val_if_fail(name != NULL, NULL);

	/*
	 * Avoid calling into libbinder when /dev/binder is absent or blocked
	 * (e.g. early-boot one-shot fwupdtool without Binder access), because
	 * libbinder retries opening /dev/binder indefinitely on failure.
	 */
	if (access("/dev/binder", R_OK | W_OK) != 0) {
		g_debug("/dev/binder is not accessible (%s), skipping service lookup",
			fwupd_strerror(errno));
		return NULL;
	}

	check_service_fn = (FuAndroidCheckServiceFn)fu_android_bluetooth_resolve_binder_sym(
	    "AServiceManager_checkService");
	if (check_service_fn == NULL) {
		g_debug("AServiceManager_checkService not available in libbinder_ndk");
		return NULL;
	}
	return check_service_fn(name);
}

gboolean
fu_android_bluetooth_ensure_thread_pool(void)
{
	FuAndroidIsThreadPoolStartedFn is_started_fn;
	FuAndroidSetThreadPoolMaxFn set_max_fn;
	FuAndroidStartThreadPoolFn start_fn;

	if (access("/dev/binder", R_OK | W_OK) != 0) {
		g_debug("/dev/binder is not accessible (%s), skipping binder thread pool",
			fwupd_strerror(errno));
		return FALSE;
	}

	is_started_fn = (FuAndroidIsThreadPoolStartedFn)fu_android_bluetooth_resolve_binder_sym(
	    "ABinderProcess_isThreadPoolStarted");
	if (is_started_fn != NULL && is_started_fn())
		return TRUE;

	start_fn = (FuAndroidStartThreadPoolFn)fu_android_bluetooth_resolve_binder_sym(
	    "ABinderProcess_startThreadPool");
	if (start_fn == NULL) {
		g_debug("ABinderProcess_startThreadPool not available in libbinder_ndk");
		return FALSE;
	}

	set_max_fn = (FuAndroidSetThreadPoolMaxFn)fu_android_bluetooth_resolve_binder_sym(
	    "ABinderProcess_setThreadPoolMaxThreadCount");
	if (set_max_fn != NULL)
		set_max_fn(2);
	start_fn();
	return TRUE;
}
