/*
 * Copyright 2026 Harsha Muttavarapu <harshams@google.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-android-bluetooth-backend.h"
#include "fu-android-bluetooth-common.h"
#include "fu-android-bluetooth-device.h"

#include <dlfcn.h>

#include "fu-bluetooth-proxy.h"
#include "fu-context-private.h"
#include "fu-device-private.h"

static const gchar *json_uuids = "{\n"
				 "  \"Uuids\": [\n"
				 "    {\n"
				 "      \"Uuid\": \"00002a26-0000-1000-8000-00805f9b34fb\",\n"
				 "      \"Handle\": 18\n"
				 "    },\n"
				 "    {\n"
				 "      \"Uuid\": \"00002a28-0000-1000-8000-00805f9b34fb\",\n"
				 "      \"Handle\": 21,\n"
				 "      \"CccdHandle\": 22\n"
				 "    }\n"
				 "  ]\n"
				 "}";

static void
fu_android_bluetooth_device_json_func(void)
{
	gboolean ret;
	g_autofree gchar *str = NULL;
	g_autofree gchar *str2 = NULL;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuDevice) dev =
	    g_object_new(FU_TYPE_ANDROID_BLUETOOTH_DEVICE, "context", ctx, NULL);
	g_autoptr(FuDevice) dev2 =
	    g_object_new(FU_TYPE_ANDROID_BLUETOOTH_DEVICE, "context", ctx, NULL);
	g_autoptr(FwupdJsonObject) json_obj = NULL;
	g_autoptr(FwupdJsonObject) json_obj_out = fwupd_json_object_new();
	g_autoptr(FwupdJsonParser) parser = fwupd_json_parser_new();
	g_autoptr(FwupdJsonNode) node = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GString) json_out = NULL;

	/* parse the UUID -> handle map from JSON */
	node =
	    fwupd_json_parser_load_from_data(parser, json_uuids, FWUPD_JSON_LOAD_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_nonnull(node);
	json_obj = fwupd_json_node_get_object(node, &error);
	g_assert_no_error(error);
	g_assert_nonnull(json_obj);
	ret = fu_device_build(dev, json_obj, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* the UUIDs and handles show up in the daemon string */
	str = fu_device_to_string(dev);
	g_assert_nonnull(g_strstr_len(str, -1, "00002a26-0000-1000-8000-00805f9b34fb"));
	g_assert_nonnull(g_strstr_len(str, -1, "0x15"));

	/* serialize back out */
	fu_device_export(dev, json_obj_out, FWUPD_CODEC_FLAG_NONE);
	json_out = fwupd_json_object_to_string(json_obj_out, FWUPD_JSON_EXPORT_FLAG_NONE);
	g_assert_nonnull(json_out);
	g_assert_nonnull(g_strstr_len(json_out->str, -1, "00002a28-0000-1000-8000-00805f9b34fb"));
	g_assert_nonnull(g_strstr_len(json_out->str, -1, "CccdHandle"));

	/* incorporating copies the UUID map to another device */
	fu_device_incorporate(dev2, dev, FU_DEVICE_INCORPORATE_FLAG_ALL);
	str2 = fu_device_to_string(dev2);
	g_assert_nonnull(g_strstr_len(str2, -1, "00002a26-0000-1000-8000-00805f9b34fb"));
	g_assert_nonnull(g_strstr_len(str2, -1, "00002a28-0000-1000-8000-00805f9b34fb"));
}

static void
fu_android_bluetooth_device_json_invalid_func(void)
{
	gboolean ret;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuDevice) dev =
	    g_object_new(FU_TYPE_ANDROID_BLUETOOTH_DEVICE, "context", ctx, NULL);
	g_autoptr(FwupdJsonParser) parser = fwupd_json_parser_new();
	g_autoptr(GError) error = NULL;
	/* an entry missing the "Handle" key */
	const gchar *json_bad = "{\"Uuids\":[{\"Uuid\":\"00002a26-0000-1000-8000-00805f9b34fb\"}]}";
	const gchar *json_handle_overflow = "{\"Uuids\":[{\"Uuid\":\"00002a26-0000-1000-8000-"
					    "00805f9b34fb\",\"Handle\":4294967297}]}";
	const gchar *json_handle_neg =
	    "{\"Uuids\":[{\"Uuid\":\"00002a26-0000-1000-8000-00805f9b34fb\",\"Handle\":-1}]}";
	const gchar *json_cccd_overflow =
	    "{\"Uuids\":[{\"Uuid\":\"00002a26-0000-1000-8000-00805f9b34fb\",\"Handle\":18,"
	    "\"CccdHandle\":4294967297}]}";
	const gchar *json_uuids_not_array = "{\"Uuids\":{}}";
	const gchar *invalid_cases[] = {
	    json_bad,
	    json_handle_overflow,
	    json_handle_neg,
	    json_cccd_overflow,
	    json_uuids_not_array,
	};

	for (guint i = 0; i < G_N_ELEMENTS(invalid_cases); i++) {
		g_autoptr(FwupdJsonNode) case_node = NULL;
		g_autoptr(FwupdJsonObject) case_obj = NULL;

		case_node = fwupd_json_parser_load_from_data(parser,
							     invalid_cases[i],
							     FWUPD_JSON_LOAD_FLAG_NONE,
							     &error);
		g_assert_no_error(error);
		g_assert_nonnull(case_node);
		case_obj = fwupd_json_node_get_object(case_node, &error);
		g_assert_no_error(error);
		g_assert_nonnull(case_obj);
		ret = fu_device_build(dev, case_obj, &error);
		g_assert_false(ret);
		if (i > 0)
			g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA);
		else
			g_assert_nonnull(error);
		g_clear_error(&error);
	}
}

static void
fu_android_bluetooth_device_version_func(void)
{
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuDevice) dev =
	    g_object_new(FU_TYPE_ANDROID_BLUETOOTH_DEVICE, "context", ctx, NULL);

	fu_device_set_version_format(dev, FWUPD_VERSION_FORMAT_BCD);
	fu_device_set_version_raw(dev, 0x0102);
	g_assert_cmpstr(fu_device_get_version(dev), ==, "1.2");
}

static void
fu_android_bluetooth_uuid_func(void)
{
	g_autofree gchar *uuid_fw_rev = NULL;
	g_autofree gchar *uuid_vendor = NULL;

	uuid_fw_rev =
	    fu_android_bluetooth_uuid_from_parts(G_GINT64_CONSTANT(0x00002a2600001000),
						 (gint64)G_GUINT64_CONSTANT(0x800000805f9b34fb));
	g_assert_cmpstr(uuid_fw_rev, ==, "00002a26-0000-1000-8000-00805f9b34fb");

	uuid_vendor = fu_android_bluetooth_uuid_from_parts(G_GINT64_CONSTANT(0x0001020304050607),
							   G_GINT64_CONSTANT(0x08090a0b0c0d2b12));
	g_assert_cmpstr(uuid_vendor, ==, "00010203-0405-0607-0809-0a0b0c0d2b12");
}

static void
fu_android_bluetooth_pnp_id_func(void)
{
	const guint8 pnp_bt[] = {0x01, 0x0a, 0x00, 0x34, 0x12, 0x02, 0x01};
	const guint8 pnp_usb[] = {0x02, 0xef, 0x17, 0x09, 0x60, 0x01, 0x00};
	const guint8 pnp_short[] = {0x01, 0x02, 0x03};
	const guint8 pnp_bad_src[] = {0x99, 0x01, 0x00, 0x02, 0x00, 0x03, 0x00};
	g_autofree gchar *modalias_bt = NULL;
	g_autofree gchar *modalias_usb = NULL;
	g_autofree gchar *modalias_err = NULL;
	g_autoptr(GError) error = NULL;

	modalias_bt = fu_android_bluetooth_pnp_id_to_modalias(pnp_bt, sizeof(pnp_bt), &error);
	g_assert_no_error(error);
	g_assert_cmpstr(modalias_bt, ==, "bluetooth:v000Ap1234d0102");

	modalias_usb = fu_android_bluetooth_pnp_id_to_modalias(pnp_usb, sizeof(pnp_usb), &error);
	g_assert_no_error(error);
	g_assert_cmpstr(modalias_usb, ==, "usb:v17EFp6009d0001");

	modalias_err = fu_android_bluetooth_pnp_id_to_modalias(NULL, 0, &error);
	g_assert_null(modalias_err);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA);
	g_clear_error(&error);

	modalias_err =
	    fu_android_bluetooth_pnp_id_to_modalias(pnp_short, sizeof(pnp_short), &error);
	g_assert_null(modalias_err);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA);
	g_clear_error(&error);

	modalias_err =
	    fu_android_bluetooth_pnp_id_to_modalias(pnp_bad_src, sizeof(pnp_bad_src), &error);
	g_assert_null(modalias_err);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
}

static void
fu_android_bluetooth_anonymize_func(void)
{
	g_autofree gchar *anon1 = fu_android_bluetooth_anonymize_address("00:11:22:AA:BB:CC");
	g_autofree gchar *anon2 = fu_android_bluetooth_anonymize_address("invalid");

	g_assert_cmpstr(anon1, ==, "XX:XX:XX:AA:BB:CC");
	g_assert_cmpstr(anon2, ==, "XX:XX:XX:XX:XX:XX");
}

static void
fu_android_bluetooth_status_error_func(void)
{
	gboolean ret;
	g_autoptr(GError) error = NULL;

	ret = fu_android_bluetooth_binder_status_to_error(STATUS_OK, "noop", &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	ret = fu_android_bluetooth_binder_status_to_error(STATUS_TIMED_OUT, "read", &error);
	g_assert_false(ret);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_TIMED_OUT);
	g_clear_error(&error);

	ret = fu_android_bluetooth_binder_status_to_error(STATUS_PERMISSION_DENIED,
							  "connect",
							  &error);
	g_assert_false(ret);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_PERMISSION_DENIED);
}

static void
fu_android_bluetooth_disconnected_proxy_func(void)
{
	gboolean ret;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuDevice) dev =
	    g_object_new(FU_TYPE_ANDROID_BLUETOOTH_DEVICE, "context", ctx, NULL);
	g_autoptr(GByteArray) buf_in = g_byte_array_new();
	g_autoptr(GByteArray) buf_out = NULL;
	g_autoptr(FuIOChannel) io = NULL;
	g_autoptr(GError) error = NULL;

	buf_out = fu_bluetooth_proxy_read(FU_BLUETOOTH_PROXY(dev),
					  FU_BLUETOOTH_DEVICE_UUID_DI_FIRMWARE_REVISION,
					  &error);
	g_assert_null(buf_out);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
	g_clear_error(&error);

	ret = fu_bluetooth_proxy_write(FU_BLUETOOTH_PROXY(dev),
				       FU_BLUETOOTH_DEVICE_UUID_DI_FIRMWARE_REVISION,
				       buf_in,
				       &error);
	g_assert_false(ret);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
	g_clear_error(&error);

	io = fu_bluetooth_proxy_aquire_write(FU_BLUETOOTH_PROXY(dev),
					     FU_BLUETOOTH_DEVICE_UUID_DI_FIRMWARE_REVISION,
					     NULL,
					     &error);
	g_assert_null(io);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
}

static void
fu_android_bluetooth_backend_unavailable_func(void)
{
	gboolean ret;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuBackend) backend = fu_android_bluetooth_backend_new(ctx);
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GPtrArray) devices = NULL;
	g_autoptr(GError) error = NULL;

	g_assert_cmpstr(fu_backend_get_name(backend), ==, "android-bluetooth");

	/* point at a nonexistent service so this test is independent of host bluetooth_manager */
	g_object_set(backend, "manager-service-name", "fwupd_nonexistent_bluetooth_manager", NULL);

	/* setup and coldplug must succeed non-fatally when bluetooth_manager is absent */
	ret = fu_backend_setup(backend, FU_BACKEND_SETUP_FLAG_NONE, progress, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	ret = fu_backend_coldplug(backend, progress, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	devices = fu_backend_get_devices(backend);
	g_assert_nonnull(devices);
	g_assert_cmpuint(devices->len, ==, 0);
}

static void
fu_android_bluetooth_parcel_roundtrip_func(void)
{
	AParcel *parcel;
	g_autoptr(FuAndroidBluetoothAddr) addr = NULL;
	g_autoptr(GPtrArray) services = NULL;
	g_autoptr(GError) error = NULL;

	/* NDK stub libbinder_ndk.so on host Bionic tests has no AParcel implementation */
	if (dlsym(RTLD_DEFAULT, "AServiceManager_checkService") == NULL) {
		g_test_skip("platform libbinder_ndk.so not present");
		return;
	}

	parcel = AParcel_create();
	g_assert_nonnull(parcel);

	/* round-trip a typed BluetoothDevice */
	g_assert_cmpint(
	    fu_android_bluetooth_parcel_write_device(parcel,
						     "AA:BB:CC:DD:EE:FF",
						     FU_ANDROID_BLUETOOTH_ADDRESS_TYPE_RANDOM),
	    ==,
	    STATUS_OK);
	g_assert_cmpint(AParcel_setDataPosition(parcel, 0), ==, STATUS_OK);
	addr = fu_android_bluetooth_parcel_read_device(parcel, &error);
	g_assert_no_error(error);
	g_assert_nonnull(addr);
	g_assert_cmpstr(addr->address, ==, "AA:BB:CC:DD:EE:FF");
	g_assert_cmpint(addr->address_type, ==, FU_ANDROID_BLUETOOTH_ADDRESS_TYPE_RANDOM);

	/* build and parse a 1-service GATT list with 1 characteristic + CCCD descriptor */
	AParcel_reset(parcel);
	g_assert_cmpint(AParcel_writeInt32(parcel, 1), ==, STATUS_OK); /* service count */
	g_assert_cmpint(AParcel_writeInt32(parcel, 1), ==, STATUS_OK); /* service present */
	g_assert_cmpint(AParcel_writeInt64(parcel, G_GINT64_CONSTANT(0x0000180a00001000)),
			==,
			STATUS_OK);
	g_assert_cmpint(AParcel_writeInt64(parcel, (gint64)G_GUINT64_CONSTANT(0x800000805f9b34fb)),
			==,
			STATUS_OK);
	g_assert_cmpint(AParcel_writeInt32(parcel, 1), ==, STATUS_OK); /* instance_id */
	g_assert_cmpint(AParcel_writeInt32(parcel, 0), ==, STATUS_OK); /* primary */
	g_assert_cmpint(AParcel_writeInt32(parcel, 1), ==, STATUS_OK); /* char count */
	g_assert_cmpint(AParcel_writeInt32(parcel, 1), ==, STATUS_OK); /* char present */
	g_assert_cmpint(AParcel_writeInt64(parcel, G_GINT64_CONSTANT(0x00002a2600001000)),
			==,
			STATUS_OK);
	g_assert_cmpint(AParcel_writeInt64(parcel, (gint64)G_GUINT64_CONSTANT(0x800000805f9b34fb)),
			==,
			STATUS_OK);
	g_assert_cmpint(AParcel_writeInt32(parcel, 42), ==, STATUS_OK); /* handle */
	g_assert_cmpint(AParcel_writeInt32(parcel, FU_ANDROID_BLUETOOTH_GATT_PROP_NOTIFY),
			==,
			STATUS_OK);
	g_assert_cmpint(AParcel_writeInt32(parcel, 0), ==, STATUS_OK);	/* permissions */
	g_assert_cmpint(AParcel_writeInt32(parcel, 16), ==, STATUS_OK); /* key_size */
	g_assert_cmpint(AParcel_writeInt32(parcel, FU_ANDROID_BLUETOOTH_GATT_WRITE_TYPE_DEFAULT),
			==,
			STATUS_OK);
	g_assert_cmpint(AParcel_writeInt32(parcel, 1), ==, STATUS_OK); /* desc count */
	g_assert_cmpint(AParcel_writeInt32(parcel, 1), ==, STATUS_OK); /* desc present */
	g_assert_cmpint(AParcel_writeInt64(parcel, G_GINT64_CONSTANT(0x0000290200001000)),
			==,
			STATUS_OK);
	g_assert_cmpint(AParcel_writeInt64(parcel, (gint64)G_GUINT64_CONSTANT(0x800000805f9b34fb)),
			==,
			STATUS_OK);
	g_assert_cmpint(AParcel_writeInt32(parcel, 43), ==, STATUS_OK); /* cccd handle */
	g_assert_cmpint(AParcel_writeInt32(parcel, 0), ==, STATUS_OK);	/* desc perms */
	g_assert_cmpint(AParcel_writeInt32(parcel, 0), ==, STATUS_OK);	/* included services */

	g_assert_cmpint(AParcel_setDataPosition(parcel, 0), ==, STATUS_OK);
	services = fu_android_bluetooth_parcel_read_gatt_service_list(parcel, &error);
	g_assert_no_error(error);
	g_assert_nonnull(services);
	g_assert_cmpuint(services->len, ==, 1);
	{
		FuAndroidBluetoothGattService *svc = g_ptr_array_index(services, 0);
		FuAndroidBluetoothGattChar *ch;
		g_assert_cmpstr(svc->uuid, ==, "0000180a-0000-1000-8000-00805f9b34fb");
		g_assert_cmpuint(svc->characteristics->len, ==, 1);
		ch = g_ptr_array_index(svc->characteristics, 0);
		g_assert_cmpstr(ch->uuid, ==, "00002a26-0000-1000-8000-00805f9b34fb");
		g_assert_cmpint(ch->handle, ==, 42);
		g_assert_cmpint(ch->cccd_handle, ==, 43);
	}

	AParcel_delete(parcel);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/fwupd/android-bluetooth/device/json",
			fu_android_bluetooth_device_json_func);
	g_test_add_func("/fwupd/android-bluetooth/device/json-invalid",
			fu_android_bluetooth_device_json_invalid_func);
	g_test_add_func("/fwupd/android-bluetooth/device/version",
			fu_android_bluetooth_device_version_func);
	g_test_add_func("/fwupd/android-bluetooth/uuid", fu_android_bluetooth_uuid_func);
	g_test_add_func("/fwupd/android-bluetooth/pnp-id", fu_android_bluetooth_pnp_id_func);
	g_test_add_func("/fwupd/android-bluetooth/anonymize", fu_android_bluetooth_anonymize_func);
	g_test_add_func("/fwupd/android-bluetooth/status-error",
			fu_android_bluetooth_status_error_func);
	g_test_add_func("/fwupd/android-bluetooth/disconnected-proxy",
			fu_android_bluetooth_disconnected_proxy_func);
	g_test_add_func("/fwupd/android-bluetooth/backend/unavailable",
			fu_android_bluetooth_backend_unavailable_func);
	g_test_add_func("/fwupd/android-bluetooth/parcel-roundtrip",
			fu_android_bluetooth_parcel_roundtrip_func);
	return g_test_run();
}
