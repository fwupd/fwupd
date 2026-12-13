/*
 * Copyright 2017 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-config-private.h"
#include "fu-context-private.h"
#include "fu-device-private.h"
#include "fu-plugin-private.h"
#include "fu-redfish-backend.h"
#include "fu-redfish-common.h"
#include "fu-redfish-device.h"
#include "fu-redfish-hpe-device.h"
#include "fu-redfish-network.h"
#include "fu-redfish-nvidia-device.h"
#include "fu-redfish-plugin.h"
#include "fu-redfish-smc-device.h"
#include "fu-redfish-struct.h"

typedef struct {
	FuPlugin *plugin;
	FuPlugin *smc_plugin;
	FuPlugin *unlicensed_plugin;
	FuPlugin *hpe_plugin;
	FuPlugin *dell_plugin;
} FuTest;

static void
fu_redfish_firmware_func(void)
{
	GType firmware_gtype;
	g_autoptr(FuDevice) device = g_object_new(FU_TYPE_REDFISH_DEVICE, NULL);
	g_autoptr(FuFirmware) firmware = NULL;

	firmware_gtype = fu_device_get_firmware_gtype(device);
	g_assert_cmpint(firmware_gtype, !=, G_TYPE_INVALID);
	firmware = g_object_new(firmware_gtype, NULL);
	g_assert_cmpuint(fu_firmware_get_size_max(firmware), ==, 512 * FU_MB);
}

static void
fu_self_init(FuTest *self)
{
	gboolean ret;
	g_autofree gchar *testdatadir = NULL;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GError) error = NULL;

	/* set up test harness */
	testdatadir = g_test_build_filename(G_TEST_DIST, "tests", NULL);
	fu_context_set_path(ctx, FU_PATH_KIND_SYSFSDIR_FW, testdatadir);
	fu_context_set_path(ctx, FU_PATH_KIND_SYSCONFDIR_PKG, testdatadir);
	fu_context_add_flag(ctx, FU_CONTEXT_FLAG_NO_CACHE);

	/* load the config file */
	fu_config_set_basename(fu_context_get_config(ctx), "redfish-fwupd.conf");
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* generic BMC */
	self->plugin = fu_plugin_new_from_gtype(fu_redfish_plugin_get_type(), ctx);
	ret = fu_plugin_runner_startup(self->plugin, progress, &error);
	if (g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE)) {
		g_debug("ignoring: %s", error->message);
		g_test_skip("no redfish.py running");
		g_clear_error(&error);
	} else {
		g_assert_no_error(error);
		g_assert_true(ret);
		ret = fu_plugin_runner_coldplug(self->plugin, progress, &error);
		g_assert_no_error(error);
		g_assert_true(ret);
	}

	/* supermicro BMC */
	self->smc_plugin = fu_plugin_new_from_gtype(fu_redfish_plugin_get_type(), ctx);
	ret = fu_plugin_runner_startup(self->smc_plugin, progress, &error);
	if (g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE)) {
		g_debug("ignoring: %s", error->message);
		g_test_skip("no redfish.py running");
		g_clear_error(&error);
	} else {
		g_assert_no_error(error);
		g_assert_true(ret);
		fu_redfish_plugin_set_credentials(self->smc_plugin, "smc_username", "password2");
		ret = fu_redfish_plugin_reload(self->smc_plugin, progress, &error);
		g_assert_no_error(error);
		g_assert_true(ret);
		ret = fu_plugin_runner_coldplug(self->smc_plugin, progress, &error);
		g_assert_no_error(error);
		g_assert_true(ret);
	}

	/* unlicensed supermicro BMC */
	self->unlicensed_plugin = fu_plugin_new_from_gtype(fu_redfish_plugin_get_type(), ctx);
	ret = fu_plugin_runner_startup(self->unlicensed_plugin, progress, &error);
	if (g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE)) {
		g_debug("ignoring: %s", error->message);
		g_test_skip("no redfish.py running");
		g_clear_error(&error);
	} else {
		g_assert_no_error(error);
		g_assert_true(ret);
		fu_redfish_plugin_set_credentials(self->unlicensed_plugin,
						  "unlicensed_username",
						  "password2");
		ret = fu_redfish_plugin_reload(self->unlicensed_plugin, progress, &error);
		g_assert_no_error(error);
		g_assert_true(ret);
		ret = fu_plugin_runner_coldplug(self->unlicensed_plugin, progress, &error);
		g_assert_no_error(error);
		g_assert_true(ret);
	}

	/* HPE BMC */
	self->hpe_plugin = fu_plugin_new_from_gtype(fu_redfish_plugin_get_type(), ctx);
	ret = fu_plugin_runner_startup(self->hpe_plugin, progress, &error);
	if (g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE)) {
		g_debug("ignoring: %s", error->message);
		g_test_skip("no redfish.py running");
		g_clear_error(&error);
	} else {
		g_assert_no_error(error);
		g_assert_true(ret);

		fu_redfish_plugin_set_credentials(self->hpe_plugin, "hpe_username", "password2");
		/* We just changed the credentials and need to resetup again to discover the vendor
		 * Here we need to get a device to query the backend
		 */
		ret = fu_redfish_plugin_reload(self->hpe_plugin, progress, &error);
		g_assert_no_error(error);
		g_assert_true(ret);
		ret = fu_plugin_runner_coldplug(self->hpe_plugin, progress, &error);
		g_assert_no_error(error);
		g_assert_true(ret);
	}

	/* Dell BMC */
	self->dell_plugin = fu_plugin_new_from_gtype(fu_redfish_plugin_get_type(), ctx);
	ret = fu_plugin_runner_startup(self->dell_plugin, progress, &error);
	if (g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE)) {
		g_debug("ignoring: %s", error->message);
		g_test_skip("no redfish.py running");
	} else {
		g_assert_no_error(error);
		g_assert_true(ret);

		fu_redfish_plugin_set_credentials(self->dell_plugin, "dell_username", "password2");
		/* We just changed the credentials and need to resetup again to discover the vendor
		 * Here we need to get a device to query the backend
		 */
		ret = fu_redfish_plugin_reload(self->dell_plugin, progress, &error);
		g_assert_no_error(error);
		g_assert_true(ret);
		ret = fu_plugin_runner_coldplug(self->dell_plugin, progress, &error);
		g_assert_no_error(error);
		g_assert_true(ret);
	}
}

static void
fu_redfish_ipmi_probe_func(void)
{
#ifdef HAVE_LINUX_IPMI_H
	gboolean ret;
	g_autofree gchar *str = NULL;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuDevice) device = FU_DEVICE(fu_ipmi_device_new(ctx));
	g_autoptr(FuDeviceEvent) ev_exists = NULL;
	g_autoptr(GError) error = NULL;

	/* probe finds the first node that exists */
	fu_device_add_flag(device, FWUPD_DEVICE_FLAG_EMULATED);
	ev_exists = fu_device_event_new("FileExists:Filename=/dev/ipmi0");
	fu_device_event_set_i64(ev_exists, "Exists", 1);
	fu_device_add_event(device, ev_exists);
	ret = fu_device_probe(device, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpstr(fu_device_get_physical_id(device), ==, "/dev/ipmi0");

	/* the unset version info is still printable */
	str = fu_device_to_string(device);
	g_assert_nonnull(str);
#else
	g_test_skip("no linux/ipmi.h, so skipping");
#endif
}

static void
fu_redfish_ipmi_probe_missing_func(void)
{
#ifdef HAVE_LINUX_IPMI_H
	gboolean ret;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuDevice) device = FU_DEVICE(fu_ipmi_device_new(ctx));
	g_autoptr(FuDeviceEvent) ev_missing0 = NULL;
	g_autoptr(FuDeviceEvent) ev_missing1 = NULL;
	g_autoptr(FuDeviceEvent) ev_missing2 = NULL;
	g_autoptr(GError) error = NULL;

	/* probe fails when none of the nodes exist */
	fu_device_add_flag(device, FWUPD_DEVICE_FLAG_EMULATED);
	ev_missing0 = fu_device_event_new("FileExists:Filename=/dev/ipmi0");
	fu_device_event_set_i64(ev_missing0, "Exists", 0);
	fu_device_add_event(device, ev_missing0);
	ev_missing1 = fu_device_event_new("FileExists:Filename=/dev/ipmi/0");
	fu_device_event_set_i64(ev_missing1, "Exists", 0);
	fu_device_add_event(device, ev_missing1);
	ev_missing2 = fu_device_event_new("FileExists:Filename=/dev/ipmidev/0");
	fu_device_event_set_i64(ev_missing2, "Exists", 0);
	fu_device_add_event(device, ev_missing2);
	ret = fu_device_probe(device, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
	g_assert_false(ret);
#else
	g_test_skip("no linux/ipmi.h, so skipping");
#endif
}

static void
fu_redfish_ipmi_func(void)
{
#ifdef HAVE_LINUX_IPMI_H
	gboolean ret;
	g_autoptr(FuIpmiDevice) device = fu_ipmi_device_new(NULL);
	g_autoptr(FuDeviceLocker) locker = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *username = NULL;
	g_autofree gchar *str = NULL;

	/* sanity check */
	if (!g_file_test("/dev/ipmi0", G_FILE_TEST_EXISTS)) {
		g_test_skip("no IPMI hardware");
		return;
	}

	/* create device */
	locker = fu_device_locker_new(FU_DEVICE(device), &error);
	if (g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_PERMISSION_DENIED)) {
		g_test_skip("permission denied for access to IPMI hardware");
		return;
	}
	g_assert_no_error(error);
	g_assert_nonnull(locker);
	str = fu_device_to_string(FU_DEVICE(device));
	g_debug("%s", str);

	/* add user that can do redfish commands */
	if (g_getenv("FWUPD_REDFISH_SELF_TEST") == NULL) {
		g_test_skip("not doing destructive tests");
		return;
	}
	ret = fu_ipmi_device_set_user_name(device, 0x04, "fwupd", &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	username = fu_ipmi_device_get_user_password(device, 0x04, &error);
	g_assert_no_error(error);
	g_assert_nonnull(username);
	g_debug("username=%s", username);
	ret = fu_ipmi_device_set_user_enable(device, 0x04, TRUE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_ipmi_device_set_user_priv(device, 0x04, 0x4, 1, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_ipmi_device_set_user_password(device, 0x04, "Passw0rd123", &error);
	g_assert_no_error(error);
	g_assert_true(ret);
#else
	g_test_skip("no linux/ipmi.h, so skipping");
#endif
}

static void
fu_redfish_backend_session_key_none_func(void)
{
	g_autofree gchar *session_key = NULL;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuRedfishBackend) backend = fu_redfish_backend_new(ctx);
	g_autoptr(GError) error = NULL;

	/* no session key and no session key file set */
	session_key = fu_redfish_backend_get_session_key(backend, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INTERNAL);
	g_assert_null(session_key);
}

static void
fu_redfish_backend_session_key_missing_func(void)
{
	g_autofree gchar *fn = NULL;
	g_autofree gchar *session_key = NULL;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuRedfishBackend) backend = fu_redfish_backend_new(ctx);
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GError) error = NULL;

	/* session key file that does not exist */
	tmpdir = fu_temporary_directory_new("redfish", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);
	fn = fu_temporary_directory_build(tmpdir, "does-not-exist", NULL);
	fu_redfish_backend_set_session_key_file(backend, fn);
	g_assert_cmpstr(fu_redfish_backend_get_session_key_file(backend), ==, fn);
	session_key = fu_redfish_backend_get_session_key(backend, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE);
	g_assert_null(session_key);
}

static void
fu_redfish_backend_session_key_valid_func(void)
{
	gboolean ret;
	g_autofree gchar *fn = NULL;
	g_autofree gchar *session_key = NULL;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuRedfishBackend) backend = fu_redfish_backend_new(ctx);
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GError) error = NULL;

	/* valid session key file, with leading and trailing whitespace to strip */
	tmpdir = fu_temporary_directory_new("redfish", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);
	fn = fu_temporary_directory_build(tmpdir, "session-key", NULL);
	ret = g_file_set_contents(fn, "  abc123\n", -1, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	fu_redfish_backend_set_session_key_file(backend, fn);
	session_key = fu_redfish_backend_get_session_key(backend, &error);
	g_assert_no_error(error);
	g_assert_cmpstr(session_key, ==, "abc123");
}

static void
fu_redfish_backend_session_key_empty_func(void)
{
	gboolean ret;
	g_autofree gchar *fn = NULL;
	g_autofree gchar *session_key = NULL;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuRedfishBackend) backend = fu_redfish_backend_new(ctx);
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GError) error = NULL;

	/* session key file with only whitespace */
	tmpdir = fu_temporary_directory_new("redfish", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);
	fn = fu_temporary_directory_build(tmpdir, "session-key", NULL);
	ret = g_file_set_contents(fn, "   \n", -1, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	fu_redfish_backend_set_session_key_file(backend, fn);
	session_key = fu_redfish_backend_get_session_key(backend, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INTERNAL);
	g_assert_null(session_key);
}

static void
fu_redfish_backend_device_gtype_unmatched_func(void)
{
	gboolean ret;
	g_autofree gchar *quirk_fn = NULL;
	g_autoptr(FuContext) ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_CACHE);
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(FuRedfishBackend) backend = fu_redfish_backend_new(ctx);
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GError) error = NULL;

	/* write a quirk for a _different_ system */
	tmpdir = fu_temporary_directory_new("redfish-gtype-invalid", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);
	quirk_fn = fu_temporary_directory_build(tmpdir, "redfish.quirk", NULL);
	ret = g_file_set_contents(quirk_fn,
				  "[2d2a4a8b-6a35-5b3a-9a4e-3c2f2c6e2b1a]\n"
				  "RedfishDeviceGType = FuRedfishHpeDevice\n",
				  -1,
				  &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	fu_context_set_tmpdir(ctx, FU_PATH_KIND_DATADIR_QUIRKS, tmpdir);
	fu_context_add_quirk_key(ctx, "RedfishDeviceGType");
	fu_hwids_add_guid(fu_context_get_hwids(ctx), "93f84748-c854-5d6b-b78a-13c2361e0758");
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_HWID_CONFIG, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	ret = fu_redfish_backend_ensure_device_gtype(backend, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpint(fu_redfish_backend_get_device_gtype(backend), ==, FU_TYPE_REDFISH_DEVICE);
}

static void
fu_redfish_backend_device_gtype_hpe_func(void)
{
	gboolean ret;
	g_autofree gchar *quirk_fn = NULL;
	g_autoptr(FuContext) ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_CACHE);
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(FuRedfishBackend) backend = fu_redfish_backend_new(ctx);
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GError) error = NULL;

	/* write a quirk for a HPE system */
	tmpdir = fu_temporary_directory_new("redfish-gtype-hpe", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);
	quirk_fn = fu_temporary_directory_build(tmpdir, "redfish.quirk", NULL);
	ret = g_file_set_contents(quirk_fn,
				  "[93f84748-c854-5d6b-b78a-13c2361e0758]\n"
				  "RedfishDeviceGType = FuRedfishHpeDevice\n",
				  -1,
				  &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	fu_context_set_tmpdir(ctx, FU_PATH_KIND_DATADIR_QUIRKS, tmpdir);
	fu_context_add_quirk_key(ctx, "RedfishDeviceGType");
	fu_hwids_add_guid(fu_context_get_hwids(ctx), "93f84748-c854-5d6b-b78a-13c2361e0758");
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_HWID_CONFIG, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	ret = fu_redfish_backend_ensure_device_gtype(backend, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpint(fu_redfish_backend_get_device_gtype(backend),
			==,
			FU_TYPE_REDFISH_HPE_DEVICE);
}

static void
fu_redfish_backend_device_gtype_invalid_func(void)
{
	gboolean ret;
	g_autofree gchar *quirk_fn = NULL;
	g_autoptr(FuContext) ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_CACHE);
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(FuRedfishBackend) backend = fu_redfish_backend_new(ctx);
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GError) error = NULL;

	/* write a quirk for a HPE system */
	tmpdir = fu_temporary_directory_new("redfish-gtype-invalid", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);
	quirk_fn = fu_temporary_directory_build(tmpdir, "redfish.quirk", NULL);
	ret = g_file_set_contents(quirk_fn,
				  "[93f84748-c854-5d6b-b78a-13c2361e0758]\n"
				  "RedfishDeviceGType = FuDevice\n",
				  -1,
				  &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	fu_context_set_tmpdir(ctx, FU_PATH_KIND_DATADIR_QUIRKS, tmpdir);
	fu_context_add_quirk_key(ctx, "RedfishDeviceGType");
	fu_hwids_add_guid(fu_context_get_hwids(ctx), "93f84748-c854-5d6b-b78a-13c2361e0758");
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_HWID_CONFIG, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	ret = fu_redfish_backend_ensure_device_gtype(backend, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA);
	g_assert_false(ret);
}

static void
fu_redfish_bearer_token_func(void)
{
	gboolean ret;
	g_autofree gchar *testdatadir = NULL;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuPlugin) plugin = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GError) error = NULL;

	/* set up test harness, using an empty sysfs directory so that the bearer token is the
	 * only credential the plugin can find */
	tmpdir = fu_temporary_directory_new("redfish", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);
	testdatadir = g_test_build_filename(G_TEST_DIST, "tests", NULL);
	fu_context_set_path(ctx, FU_PATH_KIND_SYSFSDIR_FW, fu_temporary_directory_get_path(tmpdir));
	fu_context_set_path(ctx, FU_PATH_KIND_SYSCONFDIR_PKG, testdatadir);
	fu_context_add_flag(ctx, FU_CONTEXT_FLAG_NO_CACHE);

	fu_config_set_basename(fu_context_get_config(ctx), "redfish-bearer-fwupd.conf");
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* the bearer token replaces the BMC user account, so this should not fail trying to
	 * verify or create one using IPMI */
	plugin = fu_plugin_new_from_gtype(fu_redfish_plugin_get_type(), ctx);
	ret = fu_plugin_runner_startup(plugin, progress, &error);
	if (g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE)) {
		g_debug("ignoring: %s", error->message);
		g_test_skip("no redfish.py running");
		return;
	}
	g_assert_no_error(error);
	g_assert_true(ret);

	/* a rotated token is used by new requests */
	fu_config_set_value_internal(fu_context_get_config(ctx),
				     "redfish",
				     "BearerToken",
				     "invalid-token");
	ret = fu_redfish_plugin_reload(plugin, progress, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_AUTH_FAILED);
	g_assert_false(ret);
	g_clear_error(&error);

	/* removing the token restores basic authentication */
	fu_config_set_value_internal(fu_context_get_config(ctx), "redfish", "BearerToken", NULL);
	ret = fu_redfish_plugin_reload(plugin, progress, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
}

static void
fu_redfish_session_key_func(void)
{
	gboolean ret;
	g_autofree gchar *conf = NULL;
	g_autofree gchar *conf_fn = NULL;
	g_autofree gchar *key_fn = NULL;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuPlugin) plugin = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GError) error = NULL;

	/* set up test harness, using an empty sysfs directory so that the session key is the
	 * only credential the plugin can find */
	tmpdir = fu_temporary_directory_new("redfish", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);
	key_fn = fu_temporary_directory_build(tmpdir, "session-key", NULL);
	ret = g_file_set_contents(key_fn, "1234eabcdeabcdeabcdeabcdeabc1234\n", -1, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	conf_fn = fu_temporary_directory_build(tmpdir, "redfish-session-key-fwupd.conf", NULL);
	conf = g_strdup_printf("[redfish]\nUri=http://localhost:4661\nSessionKeyFile=%s\n", key_fn);
	ret = g_file_set_contents(conf_fn, conf, -1, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	fu_context_set_path(ctx, FU_PATH_KIND_SYSFSDIR_FW, fu_temporary_directory_get_path(tmpdir));
	fu_context_set_path(ctx,
			    FU_PATH_KIND_SYSCONFDIR_PKG,
			    fu_temporary_directory_get_path(tmpdir));
	fu_context_add_flag(ctx, FU_CONTEXT_FLAG_NO_CACHE);

	fu_config_set_basename(fu_context_get_config(ctx), "redfish-session-key-fwupd.conf");
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* the session replaces the BMC user account, so this should not fail trying to
	 * verify or create one using IPMI */
	plugin = fu_plugin_new_from_gtype(fu_redfish_plugin_get_type(), ctx);
	ret = fu_plugin_runner_startup(plugin, progress, &error);
	if (g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE)) {
		g_debug("ignoring: %s", error->message);
		g_test_skip("no redfish.py running");
		return;
	}
	g_assert_no_error(error);
	g_assert_true(ret);

	/* every request uses the key */
	ret = fu_plugin_runner_coldplug(plugin, progress, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpint(fu_plugin_get_devices(plugin)->len, ==, 2);

	/* a rotated key is used by new requests */
	ret = g_file_set_contents(key_fn, "invalid-key\n", -1, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_redfish_plugin_reload(plugin, progress, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_AUTH_FAILED);
	g_assert_false(ret);
	g_clear_error(&error);
	ret = g_file_set_contents(key_fn, "1234eabcdeabcdeabcdeabcdeabc1234\n", -1, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_redfish_plugin_reload(plugin, progress, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* a key that cannot be read fails the request rather than using other credentials */
	fu_redfish_plugin_set_credentials(plugin, "username2", "password2");
	ret = g_file_set_contents(key_fn, "", -1, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_redfish_plugin_reload(plugin, progress, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INTERNAL);
	g_assert_false(ret);
}

static void
fu_redfish_set_composite_ids(FuPlugin *plugin)
{
	GPtrArray *devices = fu_plugin_get_devices(plugin);
	FuDevice *device_parent;

	g_assert_cmpint(devices->len, ==, 3);
	device_parent = g_ptr_array_index(devices, 0);
	for (guint i = 1; i < 3; i++) {
		FuDevice *device = g_ptr_array_index(devices, i);
		fu_device_set_composite_id(device, fu_device_get_id(device_parent));
	}
}

static FuPlugin *
fu_redfish_nvidia_plugin_new(FuTemporaryDirectory *tmpdir, GError **error)
{
	gboolean ret;
	g_autofree gchar *quirk_fn = NULL;
	g_autofree gchar *testdatadir = NULL;
	g_autoptr(FuContext) ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_CACHE);
	g_autoptr(FuPlugin) plugin = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GError) error_local = NULL;

	/* write a quirk for a NVIDIA system */
	quirk_fn = fu_temporary_directory_build(tmpdir, "redfish.quirk", NULL);
	ret = g_file_set_contents(quirk_fn,
				  "[93f84748-c854-5d6b-b78a-13c2361e0758]\n"
				  "RedfishDeviceGType = FuRedfishNvidiaDevice\n"
				  "Flags = bmc-boot-time\n",
				  -1,
				  &error_local);
	g_assert_no_error(error_local);
	g_assert_true(ret);
	testdatadir = g_test_build_filename(G_TEST_DIST, "tests", NULL);
	fu_context_set_path(ctx, FU_PATH_KIND_SYSFSDIR_FW, testdatadir);
	fu_context_set_path(ctx, FU_PATH_KIND_SYSCONFDIR_PKG, testdatadir);
	fu_context_set_tmpdir(ctx, FU_PATH_KIND_DATADIR_QUIRKS, tmpdir);
	fu_context_add_quirk_key(ctx, "RedfishDeviceGType");
	fu_hwids_add_guid(fu_context_get_hwids(ctx), "93f84748-c854-5d6b-b78a-13c2361e0758");
	fu_hwids_add_value(fu_context_get_hwids(ctx), FU_HWIDS_KEY_MANUFACTURER, "ACME");
	fu_config_set_basename(fu_context_get_config(ctx), "redfish-fwupd.conf");
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_HWID_CONFIG, &error_local);
	g_assert_no_error(error_local);
	g_assert_true(ret);

	/* only a failed startup means that redfish.py is not running */
	plugin = fu_plugin_new_from_gtype(fu_redfish_plugin_get_type(), ctx);
	if (!fu_plugin_runner_startup(plugin, progress, error))
		return NULL;
	fu_redfish_plugin_set_credentials(plugin, "nvidia_username", "password2");
	ret = fu_redfish_plugin_reload(plugin, progress, &error_local);
	g_assert_no_error(error_local);
	g_assert_true(ret);
	ret = fu_plugin_runner_coldplug(plugin, progress, &error_local);
	g_assert_no_error(error_local);
	g_assert_true(ret);
	fu_redfish_set_composite_ids(plugin); /* normally done by the engine */
	return g_steal_pointer(&plugin);
}

static gboolean
fu_redfish_nvidia_write_payload(FuPlugin *plugin, const gchar *payload, GError **error)
{
	FuDevice *dev;
	GPtrArray *devices = fu_plugin_get_devices(plugin);
	g_autoptr(FuFirmware) firmware = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GBytes) blob = g_bytes_new_static(payload, strlen(payload));

	if (devices->len < 2) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "not enough devices: %u",
			    devices->len);
		return FALSE;
	}

	fu_progress_add_flag(progress, FU_PROGRESS_FLAG_NO_PROFILE);
	firmware = fu_firmware_new_from_bytes(blob);
	dev = g_ptr_array_index(devices, 1);
	return fu_plugin_runner_write_firmware(plugin,
					       dev,
					       firmware,
					       progress,
					       FWUPD_INSTALL_FLAG_NONE,
					       error);
}

static void
fu_redfish_nvidia_devices_func(void)
{
	FuDevice *dev;
	GPtrArray *devices;
	g_autoptr(FuPlugin) plugin = NULL;
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GError) error = NULL;

	tmpdir = fu_temporary_directory_new("redfish-nvidia", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);
	plugin = fu_redfish_nvidia_plugin_new(tmpdir, &error);
	if (g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE)) {
		g_debug("ignoring: %s", error->message);
		g_test_skip("no redfish.py running");
		return;
	}
	g_assert_no_error(error);
	g_assert_nonnull(plugin);
	devices = fu_plugin_get_devices(plugin);
	g_assert_cmpint(devices->len, ==, 3);

	/* the BMC */
	dev = g_ptr_array_index(devices, 0);
	g_assert_true(FU_IS_REDFISH_NVIDIA_DEVICE(dev));
	g_assert_cmpstr(fu_device_get_name(dev), ==, "FW BMC 0");
	g_assert_true(fu_device_has_guid(dev, "REDFISH\\VENDOR_NVIDIA&ID_FW_BMC_0"));
	g_assert_true(fu_device_has_flag(dev, FWUPD_DEVICE_FLAG_UPDATABLE));
	g_assert_true(fu_device_has_flag(dev, FWUPD_DEVICE_FLAG_COMPOSITE_SINGLE_PAYLOAD));
	g_assert_true(fu_device_has_private_flag(dev, FU_DEVICE_PRIVATE_FLAG_CAN_REBOOT));
	g_assert_true(fu_device_has_private_flag(dev, FU_DEVICE_PRIVATE_FLAG_AUTO_PARENT_CHILDREN));
	g_assert_cmpint(fu_device_get_install_duration(dev), ==, 3708);

	/* the brand of the system, not the manufacturer the BMC reports */
	g_assert_true(fu_device_has_vendor_id(dev, "DMI:ACME"));
	g_assert_false(fu_device_has_vendor_id(dev, "REDFISH:NVIDIA"));
	g_assert_true(fu_device_has_private_flag(dev, FU_DEVICE_PRIVATE_FLAG_ENFORCE_REQUIRES));

	/* a component behind the BMC */
	dev = g_ptr_array_index(devices, 1);
	g_assert_true(FU_IS_REDFISH_NVIDIA_DEVICE(dev));
	g_assert_cmpstr(fu_device_get_name(dev), ==, "FW CPU 0");
	g_assert_true(fu_device_has_guid(dev, "REDFISH\\VENDOR_NVIDIA&ID_FW_CPU_0"));
	g_assert_true(fu_device_has_parent_backend_id(dev, "FW_BMC_0"));

	/* a numeric version is still a plain string */
	g_assert_cmpint(fu_device_get_version_format(dev), ==, FWUPD_VERSION_FORMAT_PLAIN);

	/* a component that comes in board variants */
	dev = g_ptr_array_index(devices, 2);
	g_assert_cmpstr(fu_device_get_name(dev), ==, "FW GPU 0");
	g_assert_true(fu_device_has_guid(
	    dev,
	    "REDFISH\\VENDOR_NVIDIA&ID_FW_GPU_0&VEN_10DE&DEV_1234&SUBSYS_10DE5678"));
	g_assert_false(fu_device_has_guid(
	    dev,
	    "REDFISH\\VENDOR_NVIDIA&ID_FW_GPU_0&VEN_10DE&DEV_2345&SUBSYS_10DE5678"));
	g_assert_true(fu_device_has_parent_backend_id(dev, "FW_BMC_0"));
	g_assert_true(fu_device_has_vendor_id(dev, "DMI:ACME"));
	g_assert_false(fu_device_has_vendor_id(dev, "PCI:0x10DE"));
}

static void
fu_redfish_nvidia_boot_time_func(void)
{
	GPtrArray *devices;
	gboolean ret;
	guint64 boot_time = 0;
	g_autoptr(FuPlugin) plugin = NULL;
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GError) error = NULL;

	tmpdir = fu_temporary_directory_new("redfish-nvidia", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);
	plugin = fu_redfish_nvidia_plugin_new(tmpdir, &error);
	if (g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE)) {
		g_debug("ignoring: %s", error->message);
		g_test_skip("no redfish.py running");
		return;
	}
	g_assert_no_error(error);
	g_assert_nonnull(plugin);

	/* LastResetTime of the BMC manager, as seconds since the epoch */
	devices = fu_plugin_get_devices(plugin);
	g_assert_cmpint(devices->len, >, 0);
	ret = fu_device_get_boot_time(g_ptr_array_index(devices, 0), &boot_time, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpint(boot_time, ==, 1796119200);
}

static void
fu_redfish_nvidia_update_func(void)
{
	GPtrArray *devices;
	gboolean ret;
	g_autoptr(FuPlugin) plugin = NULL;
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GError) error = NULL;

	tmpdir = fu_temporary_directory_new("redfish-nvidia", &error);
	g_assert_no_error(error);
	plugin = fu_redfish_nvidia_plugin_new(tmpdir, &error);
	if (g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE)) {
		g_test_skip("no redfish.py running");
		return;
	}
	g_assert_no_error(error);
	g_assert_nonnull(plugin);

	/* no Location header, so the task is taken from the response */
	ret = fu_redfish_nvidia_write_payload(plugin, "completed", &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* the BMC reports nothing staged, so the written device waits for the reboot */
	devices = fu_plugin_get_devices(plugin);
	g_assert_cmpint(devices->len, ==, 3);
	for (guint i = 0; i < 3; i++) {
		FuDevice *dev = g_ptr_array_index(devices, i);
		g_assert_true(fu_device_has_problem(dev, FWUPD_DEVICE_PROBLEM_UPDATE_PENDING));
	}
}

static void
fu_redfish_nvidia_update_reaped_func(void)
{
	gboolean ret;
	g_autoptr(FuPlugin) plugin = NULL;
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GError) error = NULL;

	tmpdir = fu_temporary_directory_new("redfish-nvidia", &error);
	g_assert_no_error(error);
	plugin = fu_redfish_nvidia_plugin_new(tmpdir, &error);
	if (g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE)) {
		g_test_skip("no redfish.py running");
		return;
	}
	g_assert_no_error(error);
	g_assert_nonnull(plugin);

	/* the task is removed once done, and the monitor then answers with an empty body */
	ret = fu_redfish_nvidia_write_payload(plugin, "reaped", &error);
	g_assert_no_error(error);
	g_assert_true(ret);
}

static void
fu_redfish_nvidia_update_failed_func(void)
{
	gboolean ret;
	g_autoptr(FuPlugin) plugin = NULL;
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GError) error = NULL;

	tmpdir = fu_temporary_directory_new("redfish-nvidia", &error);
	g_assert_no_error(error);
	plugin = fu_redfish_nvidia_plugin_new(tmpdir, &error);
	if (g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE)) {
		g_test_skip("no redfish.py running");
		return;
	}
	g_assert_no_error(error);
	g_assert_nonnull(plugin);

	ret = fu_redfish_nvidia_write_payload(plugin, "failed", &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_WRITE);
	g_assert_false(ret);
}

static void
fu_redfish_nvidia_update_monitor_failed_func(void)
{
	gboolean ret;
	g_autoptr(FuPlugin) plugin = NULL;
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GError) error = NULL;

	tmpdir = fu_temporary_directory_new("redfish-nvidia", &error);
	g_assert_no_error(error);
	plugin = fu_redfish_nvidia_plugin_new(tmpdir, &error);
	if (g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE)) {
		g_test_skip("no redfish.py running");
		return;
	}
	g_assert_no_error(error);
	g_assert_nonnull(plugin);

	/* the task is removed, but its monitor still reports a failure */
	ret = fu_redfish_nvidia_write_payload(plugin, "monitor-failed", &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_WRITE);
	g_assert_false(ret);
}

static void
fu_redfish_nvidia_update_no_task_func(void)
{
	gboolean ret;
	g_autoptr(FuPlugin) plugin = NULL;
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GError) error = NULL;

	tmpdir = fu_temporary_directory_new("redfish-nvidia", &error);
	g_assert_no_error(error);
	plugin = fu_redfish_nvidia_plugin_new(tmpdir, &error);
	if (g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE)) {
		g_test_skip("no redfish.py running");
		return;
	}
	g_assert_no_error(error);
	g_assert_nonnull(plugin);

	/* the response names no task to poll */
	ret = fu_redfish_nvidia_write_payload(plugin, "no-task", &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
	g_assert_false(ret);
}

static void
fu_redfish_nvidia_update_transient_func(void)
{
	gboolean ret;
	g_autoptr(FuPlugin) plugin = NULL;
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GError) error = NULL;

	tmpdir = fu_temporary_directory_new("redfish-nvidia", &error);
	g_assert_no_error(error);
	plugin = fu_redfish_nvidia_plugin_new(tmpdir, &error);
	if (g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE)) {
		g_test_skip("no redfish.py running");
		return;
	}
	g_assert_no_error(error);
	g_assert_nonnull(plugin);

	/* the first poll fails with a busy BMC, and the next one finds the task completed */
	ret = fu_redfish_nvidia_write_payload(plugin, "transient", &error);
	g_assert_no_error(error);
	g_assert_true(ret);
}

static void
fu_redfish_nvidia_activate_func(void)
{
	GPtrArray *devices;
	gboolean ret;
	g_autoptr(FuPlugin) plugin = NULL;
	g_autoptr(FuPlugin) plugin_rebooted = NULL;
	g_autoptr(FuPlugin) plugin_restarted = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GError) error = NULL;

	tmpdir = fu_temporary_directory_new("redfish-nvidia", &error);
	g_assert_no_error(error);
	plugin = fu_redfish_nvidia_plugin_new(tmpdir, &error);
	if (g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE)) {
		g_test_skip("no redfish.py running");
		return;
	}
	g_assert_no_error(error);
	g_assert_nonnull(plugin);

	/* nothing is staged, so the written CPU waits for the activation */
	ret = fu_redfish_nvidia_write_payload(plugin, "completed", &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* the BMC stages the GPU, and leaves the slot of the written CPU empty */
	ret = fu_redfish_nvidia_write_payload(plugin, "staged", &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	devices = fu_plugin_get_devices(plugin);
	g_assert_cmpint(devices->len, ==, 3);
	for (guint i = 0; i < 3; i++) {
		FuDevice *dev = g_ptr_array_index(devices, i);
		g_assert_true(fu_device_has_problem(dev, FWUPD_DEVICE_PROBLEM_UPDATE_PENDING));
	}

	/* the BMC still reports it after a restart */
	plugin_restarted = fu_redfish_nvidia_plugin_new(tmpdir, &error);
	g_assert_no_error(error);
	g_assert_nonnull(plugin_restarted);
	devices = fu_plugin_get_devices(plugin_restarted);
	g_assert_cmpint(devices->len, ==, 3);
	for (guint i = 0; i < 3; i++) {
		FuDevice *dev = g_ptr_array_index(devices, i);
		g_assert_true(fu_device_has_problem(dev, FWUPD_DEVICE_PROBLEM_UPDATE_PENDING));
	}

	/* the staged GPU needs the BMC to power cycle the system */
	g_assert_cmpint(fu_device_get_update_state(g_ptr_array_index(devices, 2)),
			==,
			FWUPD_UPDATE_STATE_NEEDS_REBOOT);

	/* the BMC power cycles the system, which activates the staged firmware */
	ret = fu_device_reboot(g_ptr_array_index(devices, 0), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	plugin_rebooted = fu_redfish_nvidia_plugin_new(tmpdir, &error);
	g_assert_no_error(error);
	g_assert_nonnull(plugin_rebooted);
	devices = fu_plugin_get_devices(plugin_rebooted);
	g_assert_cmpint(devices->len, ==, 3);
	for (guint i = 0; i < 3; i++) {
		FuDevice *dev = g_ptr_array_index(devices, i);
		g_assert_false(fu_device_has_problem(dev, FWUPD_DEVICE_PROBLEM_UPDATE_PENDING));
		g_assert_cmpint(fu_device_get_update_state(dev),
				!=,
				FWUPD_UPDATE_STATE_NEEDS_REBOOT);
	}

	/* clear for the next test */
	ret = fu_redfish_nvidia_write_payload(plugin, "completed", &error);
	g_assert_no_error(error);
	g_assert_true(ret);
}

static void
fu_redfish_common_func(void)
{
	const guint8 buf[16] = {0x00,
				0x01,
				0x02,
				0x03,
				0x04,
				0x05,
				0x06,
				0x07,
				0x08,
				0x09,
				0x0a,
				0x0b,
				0x0c,
				0x0d,
				0x0e,
				0x0f};
	g_autofree gchar *ipv4 = NULL;
	g_autofree gchar *ipv6 = NULL;
	g_autofree gchar *maca = NULL;

	ipv4 = fu_redfish_common_buffer_to_ipv4(buf);
	g_assert_cmpstr(ipv4, ==, "0.1.2.3");
	ipv6 = fu_redfish_common_buffer_to_ipv6(buf);
	g_assert_cmpstr(ipv6, ==, "0001:0203:0405:0607:0809:0a0b:0c0d:0e0f");
	maca = fu_redfish_common_buffer_to_mac(buf);
	g_assert_cmpstr(maca, ==, "00:01:02:03:04:05");
}

static void
fu_redfish_common_version_func(void)
{
	struct {
		const gchar *in;
		const gchar *op;
	} strs[] = {
	    {"1.2.3", "1.2.3"},
	    {"P50 v1.2.3 PROD", "1.2.3"},
	    {"P50 1.2.3 DEV", "1.2.3"},
	};
	for (guint i = 0; i < G_N_ELEMENTS(strs); i++) {
		g_autofree gchar *tmp = fu_redfish_common_fix_version(strs[i].in);
		g_assert_cmpstr(tmp, ==, strs[i].op);
	}
}

static void
fu_redfish_common_lenovo_func(void)
{
	struct {
		const gchar *in;
		gboolean ret;
		const gchar *build;
		const gchar *version;
	} values[] = {
	    {"11A-1.02", TRUE, "11A", "1.02"},
	    {"11A-0.00", TRUE, "11A", "0.00"},
	    {"99Z-9.99", TRUE, "99Z", "9.99"},
	    {"9-9-9.99", FALSE, NULL, NULL},
	    {"999-9.99", FALSE, NULL, NULL},
	    {"ACB-9.99", FALSE, NULL, NULL},
	};
	for (guint i = 0; i < G_N_ELEMENTS(values); i++) {
		gboolean ret;
		g_autofree gchar *build = NULL;
		g_autofree gchar *version = NULL;
		ret = fu_redfish_common_parse_version_lenovo(values[i].in, &build, &version, NULL);
		g_assert_cmpint(ret, ==, values[i].ret);
		g_assert_cmpstr(build, ==, values[i].build);
		g_assert_cmpstr(version, ==, values[i].version);
	}
}

static void
fu_redfish_network_mac_addr_func(void)
{
	FuRedfishNetworkDeviceState state = FU_REDFISH_NETWORK_DEVICE_STATE_UNKNOWN;
	gboolean ret;
	g_autofree gchar *ip_addr = NULL;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuRedfishNetworkDevice) device = NULL;
	g_autoptr(GError) error = NULL;

	device = fu_redfish_network_device_for_mac_addr(ctx, "00:13:F7:29:C2:D8", &error);
	if (device == NULL && g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_NOT_FOUND)) {
		g_test_skip("no hardware");
		return;
	}
	if (device == NULL && g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED)) {
		g_autofree gchar *str = g_strdup_printf("not supported: %s", error->message);
		g_test_skip(str);
		return;
	}
	g_assert_no_error(error);
	g_assert_nonnull(device);
	ret = fu_redfish_network_device_get_state(device, &state, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	if (state == FU_REDFISH_NETWORK_DEVICE_STATE_DISCONNECTED) {
		ret = fu_redfish_network_device_connect(device, &error);
		g_assert_no_error(error);
		g_assert_true(ret);
	}
	ip_addr = fu_redfish_network_device_get_address(device, &error);
	g_assert_no_error(error);
	g_assert_nonnull(ip_addr);
}

static void
fu_redfish_network_vid_pid_func(void)
{
	g_autofree gchar *ip_addr = NULL;
	g_autoptr(FuContext) ctx = fu_context_new();
	g_autoptr(FuRedfishNetworkDevice) device = NULL;
	g_autoptr(GError) error = NULL;

	device = fu_redfish_network_device_for_vid_pid(ctx, 0x0707, 0x0201, &error);
	if (device == NULL && g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_NOT_FOUND)) {
		g_test_skip("no hardware");
		return;
	}
	if (device == NULL && g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED)) {
		g_autofree gchar *str = g_strdup_printf("not supported: %s", error->message);
		g_test_skip(str);
		return;
	}
	g_assert_no_error(error);
	g_assert_nonnull(device);
	ip_addr = fu_redfish_network_device_get_address(device, &error);
	g_assert_no_error(error);
	g_assert_nonnull(ip_addr);
}

static void
fu_redfish_boot_time_unsupported_func(gconstpointer user_data)
{
	FuTest *self = (FuTest *)user_data;
	gboolean ret;
	guint64 boot_time = 0;
	g_autoptr(GError) error = NULL;

	if (fu_plugin_get_devices(self->plugin)->len == 0) {
		g_test_skip("no redfish support");
		return;
	}

	/* no bmc-boot-time quirk */
	ret = fu_device_get_boot_time(g_ptr_array_index(fu_plugin_get_devices(self->plugin), 0),
				      &boot_time,
				      &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
	g_assert_false(ret);
	g_assert_cmpint(boot_time, ==, 0);
}

static void
fu_redfish_devices_func(gconstpointer user_data)
{
	FuDevice *dev;
	FuTest *self = (FuTest *)user_data;
	GPtrArray *devices;
	g_autofree gchar *devstr0 = NULL;
	g_autofree gchar *devstr1 = NULL;

	devices = fu_plugin_get_devices(self->plugin);
	g_assert_nonnull(devices);
	if (devices->len == 0) {
		g_test_skip("no redfish support");
		return;
	}
	g_assert_cmpint(devices->len, ==, 2);

	/* BMC */
	dev = g_ptr_array_index(devices, 1);
	devstr0 = fu_device_to_string(dev);
	g_debug("%s", devstr0);
	g_assert_cmpstr(fu_device_get_id(dev), ==, "62c1cd95692c5225826cf8568a460427ea3b1827");
	g_assert_cmpstr(fu_device_get_name(dev), ==, "BMC Firmware");
	g_assert_cmpstr(fu_device_get_vendor(dev), ==, "Lenovo");
	g_assert_cmpstr(fu_device_get_version(dev), ==, "1.02");
	g_assert_cmpstr(fu_device_get_version_lowest(dev), ==, "0.12");
	g_assert_cmpint(fu_device_get_version_format(dev), ==, FWUPD_VERSION_FORMAT_PAIR);
	g_assert_cmpint(fu_device_get_version_build_date(dev), ==, 1552608000);
	g_assert_true(fu_device_has_flag(dev, FWUPD_DEVICE_FLAG_UPDATABLE));
	g_assert_true(fu_device_has_protocol(dev, "org.dmtf.redfish"));
	g_assert_true(
	    fu_device_has_guid(dev, "REDFISH\\VENDOR_Lenovo&SOFTWAREID_UEFI-AFE1-6&TYPE_UNSIGNED"));
	g_assert_true(fu_device_has_vendor_id(dev, "REDFISH:LENOVO"));
	g_assert_true(fu_device_has_guid(dev, "aa148d2e-6e09-453e-bc6f-63baa5f5ccc4"));
	g_assert_true(fu_device_has_guid(dev, "00000000-0000-0000-0000-000000000229"));
	g_assert_true(fu_device_has_guid(dev, "00000000-0000-0000-0000-000001413436"));

	/* BIOS */
	dev = g_ptr_array_index(devices, 0);
	devstr1 = fu_device_to_string(dev);
	g_debug("%s", devstr1);
	g_assert_cmpstr(fu_device_get_id(dev), ==, "562313e34c756a05a2e878861377765582bbf971");
	g_assert_cmpstr(fu_device_get_name(dev), ==, "BIOS Firmware");
	g_assert_cmpstr(fu_device_get_vendor(dev), ==, "Contoso");
	g_assert_cmpstr(fu_device_get_version(dev), ==, "1.45");
	g_assert_cmpstr(fu_device_get_serial(dev), ==, "12345");
	g_assert_cmpstr(fu_device_get_version_lowest(dev), ==, "1.10");
	g_assert_cmpint(fu_device_get_version_format(dev), ==, FWUPD_VERSION_FORMAT_PAIR);
	g_assert_cmpint(fu_device_get_version_build_date(dev), ==, 1552608000);
	g_assert_true(fu_device_has_flag(dev, FWUPD_DEVICE_FLAG_UPDATABLE));
	g_assert_true(fu_device_has_icon(dev, FU_DEVICE_ICON_NETWORK_WIRED));
	g_assert_true(fu_device_has_protocol(dev, "org.dmtf.redfish"));
	g_assert_true(fu_device_has_guid(dev, "fee82a67-6ce2-4625-9f44-237ad2402c28"));
	g_assert_true(fu_device_has_guid(dev, "a6d3294e-37e5-50aa-ae2f-c0c457af16f3"));
	g_assert_true(fu_device_has_vendor_id(dev, "REDFISH:CONTOSO"));
}

static void
fu_redfish_unlicensed_devices_func(gconstpointer user_data)
{
	FuDevice *dev;
	FuTest *self = (FuTest *)user_data;
	GPtrArray *devices;

	devices = fu_plugin_get_devices(self->unlicensed_plugin);
	g_assert_nonnull(devices);
	if (devices->len == 0) {
		g_test_skip("no redfish support");
		return;
	}
	g_assert_cmpint(devices->len, ==, 2);

	dev = g_ptr_array_index(devices, 0);
	g_assert_true(FU_IS_REDFISH_SMC_DEVICE(dev));
	g_assert_true(fu_device_has_inhibit(
	    dev,
	    fwupd_device_problem_to_string(FWUPD_DEVICE_PROBLEM_MISSING_LICENSE)));

	dev = g_ptr_array_index(devices, 1);
	g_assert_true(FU_IS_REDFISH_SMC_DEVICE(dev));
	g_assert_true(fu_device_has_inhibit(
	    dev,
	    fwupd_device_problem_to_string(FWUPD_DEVICE_PROBLEM_MISSING_LICENSE)));
}

static void
fu_redfish_smc_devices_func(gconstpointer user_data)
{
	FuDevice *dev;
	FuTest *self = (FuTest *)user_data;
	GPtrArray *devices;

	devices = fu_plugin_get_devices(self->smc_plugin);
	g_assert_nonnull(devices);
	if (devices->len == 0) {
		g_test_skip("no redfish support");
		return;
	}
	g_assert_cmpint(devices->len, ==, 2);

	dev = g_ptr_array_index(devices, 0);
	g_assert_true(FU_IS_REDFISH_SMC_DEVICE(dev));

	dev = g_ptr_array_index(devices, 1);
	g_assert_true(FU_IS_REDFISH_SMC_DEVICE(dev));
}

static void
fu_redfish_dell_devices_func(gconstpointer user_data)
{
	FuDevice *dev;
	FuTest *self = (FuTest *)user_data;
	GPtrArray *devices;

	devices = fu_plugin_get_devices(self->dell_plugin);
	g_assert_nonnull(devices);
	if (devices->len == 0) {
		g_test_skip("no redfish support");
		return;
	}
	g_assert_cmpint(devices->len, ==, 3);

	dev = g_ptr_array_index(devices, 1);
	g_assert_true(FU_IS_REDFISH_DEVICE(dev));
	g_assert_true(
	    fu_device_has_guid(dev, "REDFISH\\VENDOR_Lenovo&SYSTEMID_0C60&SOFTWAREID_UEFI-AFE1-6"));

	/* a disk that reports a SoftwareId of "0" is identified by its PCI IDs, as the Dell
	 * catalog gives them in PCIInfo, and not by a SOFTWAREID shared by every disk */
	dev = g_ptr_array_index(devices, 2);
	g_assert_true(FU_IS_REDFISH_DEVICE(dev));
	g_assert_true(fu_device_has_guid(
	    dev,
	    "REDFISH\\VENDOR_Dell&SYSTEMID_0C60&VEN_1344&DEV_51C3&SUBSYS_10282278"));
	g_assert_false(fu_device_has_guid(dev, "REDFISH\\VENDOR_Dell&SYSTEMID_0C60&SOFTWAREID_0"));
}

static void
fu_redfish_dell_no_oem_func(void)
{
	gboolean ret;
	GPtrArray *devices;
	g_autofree gchar *testdatadir = NULL;
	g_autoptr(FuContext) ctx = fu_context_new_full(FU_CONTEXT_FLAG_NO_CACHE);
	g_autoptr(FuPlugin) plugin = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GError) error = NULL;

	testdatadir = g_test_build_filename(G_TEST_DIST, "tests", NULL);
	fu_context_set_path(ctx, FU_PATH_KIND_SYSFSDIR_FW, testdatadir);
	fu_context_set_path(ctx, FU_PATH_KIND_SYSCONFDIR_PKG, testdatadir);
	fu_config_set_basename(fu_context_get_config(ctx), "redfish-fwupd.conf");
	ret = fu_context_load(ctx, progress, FU_CONTEXT_LOAD_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	plugin = fu_plugin_new_from_gtype(fu_redfish_plugin_get_type(), ctx);
	ret = fu_plugin_runner_startup(plugin, progress, &error);
	if (g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE)) {
		g_debug("ignoring: %s", error->message);
		g_test_skip("no redfish.py running");
		return;
	}
	g_assert_no_error(error);
	g_assert_true(ret);

	/* a BMC that reports the Dell vendor without the Dell system ID */
	fu_redfish_plugin_set_credentials(plugin, "dell_no_oem_username", "password2");
	ret = fu_redfish_plugin_reload(plugin, progress, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	ret = fu_plugin_runner_coldplug(plugin, progress, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	devices = fu_plugin_get_devices(plugin);
	g_assert_cmpint(devices->len, ==, 2);
}

static void
fu_redfish_hpe_devices_func(gconstpointer user_data)
{
	FuDevice *dev;
	FuTest *self = (FuTest *)user_data;
	GPtrArray *devices;

	devices = fu_plugin_get_devices(self->hpe_plugin);
	g_assert_nonnull(devices);
	if (devices->len == 0) {
		g_test_skip("no redfish support");
		return;
	}
	g_assert_cmpint(devices->len, ==, 2);

	/* the class and each target on their own, and every pair of the two */
	dev = g_ptr_array_index(devices, 1);
	g_assert_true(fu_device_has_guid(dev, "aa148d2e-6e09-453e-bc6f-63baa5f5ccc4"));
	g_assert_true(fu_device_has_guid(dev, "00000000-0000-0000-0000-000000000229"));
	g_assert_true(fu_device_has_guid(dev, "00000000-0000-0000-0000-000001413436"));
	g_assert_true(
	    fu_device_has_guid(dev,
			       "REDFISH\\VENDOR_HPE&CLASS_aa148d2e-6e09-453e-bc6f-63baa5f5ccc4"
			       "&TARGET_00000000-0000-0000-0000-000000000229"));
	g_assert_true(
	    fu_device_has_guid(dev,
			       "REDFISH\\VENDOR_HPE&CLASS_aa148d2e-6e09-453e-bc6f-63baa5f5ccc4"
			       "&TARGET_00000000-0000-0000-0000-000001413436"));

	/* what a firmware provides to match the pair, as computed by the metadata generators */
	g_assert_true(fu_device_has_guid(dev, "1de03887-13fd-5d0a-9c3f-eb4fc4453857"));
}

static void
fu_redfish_hpe_update_func(gconstpointer user_data)
{
	FuDevice *dev;
	FuTest *self = (FuTest *)user_data;
	GPtrArray *devices;
	gboolean ret;
	g_autoptr(GBytes) blob_fw = NULL;
	g_autoptr(GBytes) blob_fw_reboot = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(FuFirmware) stream_fw = NULL;
	g_autoptr(FuFirmware) stream_fw_reboot = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);

	/* progress */
	fu_progress_add_flag(progress, FU_PROGRESS_FLAG_NO_PROFILE);
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 50, NULL);
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 50, NULL);

	devices = fu_plugin_get_devices(self->hpe_plugin);
	g_assert_nonnull(devices);
	if (devices->len == 0) {
		g_test_skip("no redfish support");
		return;
	}
	g_assert_cmpint(devices->len, ==, 2);

	/* BMC */
	dev = g_ptr_array_index(devices, 0);
	blob_fw = g_bytes_new_static("hello", 5);
	stream_fw = fu_firmware_new_from_bytes(blob_fw);
	fu_firmware_set_filename(stream_fw, "test.fwpkg");
	ret = fu_plugin_runner_write_firmware(self->hpe_plugin,
					      dev,
					      stream_fw,
					      fu_progress_get_child(progress),
					      FWUPD_INSTALL_FLAG_NONE,
					      &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_false(fu_device_has_flag(dev, FWUPD_DEVICE_FLAG_NEEDS_REBOOT));
	fu_progress_step_done(progress);

	/* BIOS */
	dev = g_ptr_array_index(devices, 1);
	blob_fw_reboot = g_bytes_new_static("reboot", 6);
	stream_fw_reboot = fu_firmware_new_from_bytes(blob_fw_reboot);
	fu_firmware_set_filename(stream_fw_reboot, "test.fwpkg");
	ret = fu_plugin_runner_write_firmware(self->hpe_plugin,
					      dev,
					      stream_fw_reboot,
					      fu_progress_get_child(progress),
					      FWUPD_INSTALL_FLAG_NONE,
					      &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_true(fu_device_has_flag(dev, FWUPD_DEVICE_FLAG_NEEDS_REBOOT));
}

static void
fu_redfish_update_func(gconstpointer user_data)
{
	FuDevice *dev;
	FuTest *self = (FuTest *)user_data;
	GPtrArray *devices;
	gboolean ret;
	g_autoptr(GError) error = NULL;
	g_autoptr(GBytes) blob_fw = NULL;
	g_autoptr(FuFirmware) firmware = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);

	/* progress */
	fu_progress_add_flag(progress, FU_PROGRESS_FLAG_NO_PROFILE);
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 50, NULL);
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 50, NULL);

	devices = fu_plugin_get_devices(self->plugin);
	g_assert_nonnull(devices);
	if (devices->len == 0) {
		g_test_skip("no redfish support");
		return;
	}
	g_assert_cmpint(devices->len, ==, 2);

	/* BMC */
	dev = g_ptr_array_index(devices, 1);
	blob_fw = g_bytes_new_static("hello", 5);
	firmware = fu_firmware_new_from_bytes(blob_fw);
	fu_firmware_set_filename(firmware, "firmware.exe");
	ret = fu_plugin_runner_write_firmware(self->plugin,
					      dev,
					      firmware,
					      fu_progress_get_child(progress),
					      FWUPD_INSTALL_FLAG_NONE,
					      &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_true(fu_device_has_flag(dev, FWUPD_DEVICE_FLAG_NEEDS_REBOOT));
	fu_progress_step_done(progress);

	/* try again */
	ret = fu_plugin_runner_write_firmware(self->plugin,
					      dev,
					      firmware,
					      fu_progress_get_child(progress),
					      FWUPD_INSTALL_FLAG_NONE,
					      &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_WRITE);
	g_assert_false(ret);
}

static void
fu_redfish_smc_update_func(gconstpointer user_data)
{
	FuDevice *dev;
	FuTest *self = (FuTest *)user_data;
	GPtrArray *devices;
	gboolean ret;
	g_autoptr(GBytes) blob_fw1 = NULL;
	g_autoptr(GBytes) blob_fw2 = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(FuFirmware) firmware1 = NULL;
	g_autoptr(FuFirmware) firmware2 = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);

	/* progress */
	fu_progress_add_flag(progress, FU_PROGRESS_FLAG_NO_PROFILE);
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 50, NULL);
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 50, NULL);

	devices = fu_plugin_get_devices(self->smc_plugin);
	g_assert_nonnull(devices);
	if (devices->len == 0) {
		g_test_skip("no redfish support");
		return;
	}
	g_assert_cmpint(devices->len, ==, 2);

	/* BMC */
	dev = g_ptr_array_index(devices, 1);
	blob_fw1 = g_bytes_new_static("hello", 5);
	firmware1 = fu_firmware_new_from_bytes(blob_fw1);
	fu_firmware_set_filename(firmware1, "firmware.bin");
	ret = fu_plugin_runner_write_firmware(self->plugin,
					      dev,
					      firmware1,
					      fu_progress_get_child(progress),
					      FWUPD_INSTALL_FLAG_NONE,
					      &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	fu_progress_step_done(progress);

	/* stuck update */
	blob_fw2 = g_bytes_new_static("stuck", 5);
	firmware2 = fu_firmware_new_from_bytes(blob_fw2);
	ret = fu_plugin_runner_write_firmware(self->plugin,
					      dev,
					      firmware2,
					      fu_progress_get_child(progress),
					      FWUPD_INSTALL_FLAG_NONE,
					      &error);
	g_assert_false(ret);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_ALREADY_PENDING);
	g_assert_true(fu_device_has_inhibit(
	    dev,
	    fwupd_device_problem_to_string(FWUPD_DEVICE_PROBLEM_UPDATE_PENDING)));
}

static void
fu_redfish_target_identity_func(gconstpointer user_data)
{
	FuDevice *dev;
	FuTest *self = (FuTest *)user_data;
	GPtrArray *devices;
	gboolean ret;
	g_autoptr(GError) error = NULL;
	g_autoptr(GBytes) blob_fw = NULL;
	g_autoptr(FuFirmware) firmware = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);

	fu_progress_add_flag(progress, FU_PROGRESS_FLAG_NO_PROFILE);

	devices = fu_plugin_get_devices(self->plugin);
	g_assert_nonnull(devices);
	if (devices->len == 0) {
		g_test_skip("no redfish support");
		return;
	}
	g_assert_cmpint(devices->len, ==, 2);

	/* the mock reassigns this member to a different component as the task
	 * completes, so the update must not be credited to the selected device */
	dev = g_ptr_array_index(devices, 1);

	/* an earlier update on this device may have left the reboot flag set, which
	 * would short-circuit polling before the task reaches completion */
	fu_device_remove_flag(dev, FWUPD_DEVICE_FLAG_NEEDS_REBOOT);

	blob_fw = g_bytes_new_static("shift", 5);
	firmware = fu_firmware_new_from_bytes(blob_fw);
	fu_firmware_set_filename(firmware, "firmware.exe");
	ret = fu_plugin_runner_write_firmware(self->plugin,
					      dev,
					      firmware,
					      progress,
					      FWUPD_INSTALL_FLAG_NONE,
					      &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE);
	g_assert_false(ret);
	g_assert_nonnull(g_strstr_len(error->message, -1, "target identity changed"));
}

static void
fu_redfish_target_identity_reset_func(gconstpointer user_data)
{
	FuDevice *dev;
	FuTest *self = (FuTest *)user_data;
	GPtrArray *devices;
	gboolean ret;
	g_autoptr(GError) error = NULL;
	g_autoptr(GBytes) blob_fw = NULL;
	g_autoptr(FuFirmware) firmware = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);

	fu_progress_add_flag(progress, FU_PROGRESS_FLAG_NO_PROFILE);

	devices = fu_plugin_get_devices(self->plugin);
	g_assert_nonnull(devices);
	if (devices->len == 0) {
		g_test_skip("no redfish support");
		return;
	}
	g_assert_cmpint(devices->len, ==, 2);

	dev = g_ptr_array_index(devices, 1);
	fu_device_remove_flag(dev, FWUPD_DEVICE_FLAG_NEEDS_REBOOT);

	/* the task signals a required reset before it completes, so polling stops
	 * early; the member has not settled yet, so identity is not confirmed here
	 * and the update proceeds with the reboot flag set */
	blob_fw = g_bytes_new_static("reset-shift", 11);
	firmware = fu_firmware_new_from_bytes(blob_fw);
	fu_firmware_set_filename(firmware, "firmware.exe");
	ret = fu_plugin_runner_write_firmware(self->plugin,
					      dev,
					      firmware,
					      progress,
					      FWUPD_INSTALL_FLAG_NONE,
					      &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_true(fu_device_has_flag(dev, FWUPD_DEVICE_FLAG_NEEDS_REBOOT));
}

static void
fu_redfish_target_identity_empty_func(gconstpointer user_data)
{
	FuDevice *dev;
	FuTest *self = (FuTest *)user_data;
	GPtrArray *devices;
	gboolean ret;
	g_autoptr(GError) error = NULL;
	g_autoptr(GBytes) blob_fw = NULL;
	g_autoptr(FuFirmware) firmware = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);

	fu_progress_add_flag(progress, FU_PROGRESS_FLAG_NO_PROFILE);

	devices = fu_plugin_get_devices(self->plugin);
	g_assert_nonnull(devices);
	if (devices->len == 0) {
		g_test_skip("no redfish support");
		return;
	}
	g_assert_cmpint(devices->len, ==, 2);

	dev = g_ptr_array_index(devices, 1);
	fu_device_remove_flag(dev, FWUPD_DEVICE_FLAG_NEEDS_REBOOT);

	/* the task completes, but the member readback returns an empty body; this
	 * must fail cleanly rather than dereference a missing JSON object */
	blob_fw = g_bytes_new_static("empty-shift", 11);
	firmware = fu_firmware_new_from_bytes(blob_fw);
	fu_firmware_set_filename(firmware, "firmware.exe");
	ret = fu_plugin_runner_write_firmware(self->plugin,
					      dev,
					      firmware,
					      progress,
					      FWUPD_INSTALL_FLAG_NONE,
					      &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA);
	g_assert_false(ret);
	g_assert_nonnull(g_strstr_len(error->message, -1, "no object"));
}

static void
fu_redfish_target_identity_case_func(gconstpointer user_data)
{
	FuDevice *dev;
	FuTest *self = (FuTest *)user_data;
	GPtrArray *devices;
	gboolean ret;
	g_autoptr(GError) error = NULL;
	g_autoptr(GBytes) blob_fw = NULL;
	g_autoptr(FuFirmware) firmware = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);

	fu_progress_add_flag(progress, FU_PROGRESS_FLAG_NO_PROFILE);

	devices = fu_plugin_get_devices(self->plugin);
	g_assert_nonnull(devices);
	if (devices->len == 0) {
		g_test_skip("no redfish support");
		return;
	}
	g_assert_cmpint(devices->len, ==, 2);

	/* the BMC reports a SoftwareId with capital letters */
	dev = g_ptr_array_index(devices, 1);
	g_assert_true(
	    fu_device_has_guid(dev, "REDFISH\\VENDOR_Lenovo&SOFTWAREID_UEFI-AFE1-6&TYPE_UNSIGNED"));
	fu_device_remove_flag(dev, FWUPD_DEVICE_FLAG_NEEDS_REBOOT);

	/* the task completes without a reset and the readback reports the same
	 * SoftwareId, so the identity must be confirmed without any case folding */
	blob_fw = g_bytes_new_static("same", 4);
	firmware = fu_firmware_new_from_bytes(blob_fw);
	fu_firmware_set_filename(firmware, "firmware.exe");
	ret = fu_plugin_runner_write_firmware(self->plugin,
					      dev,
					      firmware,
					      progress,
					      FWUPD_INSTALL_FLAG_NONE,
					      &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_false(fu_device_has_flag(dev, FWUPD_DEVICE_FLAG_NEEDS_REBOOT));
}

static void
fu_self_free(FuTest *self)
{
	if (self->plugin != NULL)
		g_object_unref(self->plugin);
	if (self->smc_plugin != NULL)
		g_object_unref(self->smc_plugin);
	if (self->unlicensed_plugin != NULL)
		g_object_unref(self->unlicensed_plugin);
	if (self->hpe_plugin != NULL)
		g_object_unref(self->hpe_plugin);
	if (self->dell_plugin != NULL)
		g_object_unref(self->dell_plugin);
	g_free(self);
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
G_DEFINE_AUTOPTR_CLEANUP_FUNC(FuTest, fu_self_free)
#pragma clang diagnostic pop

int
main(int argc, char **argv)
{
	g_autoptr(FuTest) self = g_new0(FuTest, 1);
	g_autofree gchar *smbios_data_fn = NULL;

	(void)g_setenv("G_TEST_SRCDIR", SRCDIR, FALSE);
	g_test_init(&argc, &argv, NULL);
	g_type_ensure(FU_TYPE_REDFISH_HPE_DEVICE);

	smbios_data_fn =
	    g_test_build_filename(G_TEST_DIST, "tests", "redfish-smbios.builder.json", NULL);
	(void)g_setenv("FWUPD_REDFISH_SMBIOS_DATA", smbios_data_fn, TRUE);

	fu_self_init(self);
	g_test_add_func("/redfish/ipmi", fu_redfish_ipmi_func);
	g_test_add_func("/redfish/ipmi/probe", fu_redfish_ipmi_probe_func);
	g_test_add_func("/redfish/ipmi/probe-missing", fu_redfish_ipmi_probe_missing_func);
	g_test_add_func("/redfish/backend/session-key/none",
			fu_redfish_backend_session_key_none_func);
	g_test_add_func("/redfish/backend/session-key/missing",
			fu_redfish_backend_session_key_missing_func);
	g_test_add_func("/redfish/backend/session-key/valid",
			fu_redfish_backend_session_key_valid_func);
	g_test_add_func("/redfish/backend/session-key/empty",
			fu_redfish_backend_session_key_empty_func);
	g_test_add_func("/redfish/backend/device-gtype/unmatched",
			fu_redfish_backend_device_gtype_unmatched_func);
	g_test_add_func("/redfish/backend/device-gtype/hpe",
			fu_redfish_backend_device_gtype_hpe_func);
	g_test_add_func("/redfish/backend/device-gtype/invalid",
			fu_redfish_backend_device_gtype_invalid_func);
	g_test_add_func("/redfish/bearer-token", fu_redfish_bearer_token_func);
	g_test_add_func("/redfish/session-key", fu_redfish_session_key_func);
	g_test_add_func("/redfish/nvidia/devices", fu_redfish_nvidia_devices_func);
	g_test_add_func("/redfish/nvidia/boot-time", fu_redfish_nvidia_boot_time_func);
	g_test_add_func("/redfish/nvidia/update", fu_redfish_nvidia_update_func);
	g_test_add_func("/redfish/nvidia/update-reaped", fu_redfish_nvidia_update_reaped_func);
	g_test_add_func("/redfish/nvidia/update-failed", fu_redfish_nvidia_update_failed_func);
	g_test_add_func("/redfish/nvidia/update-monitor-failed",
			fu_redfish_nvidia_update_monitor_failed_func);
	g_test_add_func("/redfish/nvidia/update-no-task", fu_redfish_nvidia_update_no_task_func);
	g_test_add_func("/redfish/nvidia/update-transient",
			fu_redfish_nvidia_update_transient_func);
	g_test_add_func("/redfish/nvidia/activate", fu_redfish_nvidia_activate_func);
	g_test_add_func("/redfish/common", fu_redfish_common_func);
	g_test_add_func("/redfish/firmware", fu_redfish_firmware_func);
	g_test_add_func("/redfish/common/version", fu_redfish_common_version_func);
	g_test_add_func("/redfish/common/lenovo", fu_redfish_common_lenovo_func);
	g_test_add_func("/redfish/network/mac_addr", fu_redfish_network_mac_addr_func);
	g_test_add_func("/redfish/network/vid_pid", fu_redfish_network_vid_pid_func);
	g_test_add_data_func("/redfish/unlicensed-plugin/devices",
			     self,
			     fu_redfish_unlicensed_devices_func);
	g_test_add_data_func("/redfish/smc_plugin/devices", self, fu_redfish_smc_devices_func);
	g_test_add_data_func("/redfish/smc-plugin/update", self, fu_redfish_smc_update_func);
	g_test_add_data_func("/redfish/hpe-plugin/devices", self, fu_redfish_hpe_devices_func);
	g_test_add_data_func("/redfish/hpe-plugin/update", self, fu_redfish_hpe_update_func);
	g_test_add_data_func("/redfish/plugin/devices", self, fu_redfish_devices_func);
	g_test_add_data_func("/redfish/plugin/boot-time-unsupported",
			     self,
			     fu_redfish_boot_time_unsupported_func);
	g_test_add_data_func("/redfish/dell/devices", self, fu_redfish_dell_devices_func);
	g_test_add_func("/redfish/dell/no-oem", fu_redfish_dell_no_oem_func);
	g_test_add_data_func("/redfish/plugin/update", self, fu_redfish_update_func);
	g_test_add_data_func("/redfish/plugin/target-identity",
			     self,
			     fu_redfish_target_identity_func);
	g_test_add_data_func("/redfish/plugin/target-identity-reset",
			     self,
			     fu_redfish_target_identity_reset_func);
	g_test_add_data_func("/redfish/plugin/target-identity-empty",
			     self,
			     fu_redfish_target_identity_empty_func);
	g_test_add_data_func("/redfish/plugin/target-identity-case",
			     self,
			     fu_redfish_target_identity_case_func);
	return g_test_run();
}
