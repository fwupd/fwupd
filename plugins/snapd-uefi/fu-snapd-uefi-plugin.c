/*
 * Copyright 2024 Maciej Borzecki <maciej.borzecki@canonical.com>
 * Copyright 2025 Simon Johnsson <simon.johnsson@canonical.com>
 * Copyright 2025 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include <curl/curl.h>
#include <curl/easy.h>

#include "fu-snapd-uefi-plugin.h"

G_DEFINE_AUTOPTR_CLEANUP_FUNC(CURL, curl_easy_cleanup);

typedef enum {
	FU_SNAPD_API_UNAVAILABLE, /* not available at all */
	FU_SNAPD_API_FAILED,	  /* available but non-functional */
	FU_SNAPD_API_OK,	  /* all working - i.e. startup succeeded */
} FuSnapdIntegrationStatusEnum;

struct _FuSnapPlugin {
	FuPlugin parent_instance;
	FuSnapdIntegrationStatusEnum integration_status;
	CURL *curl_template;
	struct curl_slist *req_hdrs;
	gchar *db_override;
};

G_DEFINE_TYPE(FuSnapPlugin, fu_snapd_uefi_plugin, FU_TYPE_PLUGIN)

static const gchar *
fu_snapd_uefi_plugin_device_to_key_database(FuSnapPlugin *self, FuDevice *device)
{
	FuEfiSecureBootSiglistKind kind = FU_EFI_SECURE_BOOT_SIGLIST_KIND_UNKNOWN;

	/* children are written using the parent key database device; the dbx certificate and SVN
	 * children are private to another plugin and so are matched using the proxy GType */
	if (FU_IS_EFI_X509_DEVICE(device) ||
	    g_type_is_a(fu_device_get_proxy_gtype(device), FU_TYPE_UEFI_DEVICE)) {
		FuDevice *proxy = fu_device_get_proxy(device, NULL);
		if (proxy != NULL)
			device = proxy;
	}
	if (FU_IS_UEFI_DEVICE(device))
		kind = fu_uefi_device_get_kind(FU_UEFI_DEVICE(device));
	if (kind == FU_EFI_SECURE_BOOT_SIGLIST_KIND_DBX)
		return "DBX";
	if (kind == FU_EFI_SECURE_BOOT_SIGLIST_KIND_DB)
		return "DB";
	if (kind == FU_EFI_SECURE_BOOT_SIGLIST_KIND_KEK)
		return "KEK";
	if (kind == FU_EFI_SECURE_BOOT_SIGLIST_KIND_PK)
		return "PK";
	if (self->db_override != NULL) {
		g_debug("test key DB override: %s", self->db_override);
		return self->db_override;
	}

	return NULL;
}

static void
fu_snapd_uefi_plugin_device_registered(FuPlugin *plugin, FuDevice *device)
{
	FuSnapPlugin *self = FU_SNAPD_UEFI_PLUGIN(plugin);

	/* is not UEFI update */
	if (fu_snapd_uefi_plugin_device_to_key_database(self, device) == NULL)
		return;

	/* the plugin is only added if snapd FDE is used or when fwupd is running in
       a snap */
	if (self->integration_status == FU_SNAPD_API_FAILED) {
		/* APIs are present, but failing */
		fu_device_inhibit(FU_DEVICE(device),
				  "no-snapd",
				  "snapd integration for UEFI update is not available");
	}
}

/* see CURLOPT_WRITEFUNCTION(3) */
static size_t
fu_snapd_uefi_plugin_rsp_cb(char *ptr, size_t size, size_t nmemb, void *userdata)
{
	GByteArray *bufarr = (GByteArray *)userdata;
	gsize sz = size * nmemb;
	g_byte_array_append(bufarr, (const guint8 *)ptr, sz);
	return sz;
}

/*
 * Extract the error message from the snapd JSON error response.
 * The response format is:
 *   {"type": "error", "status-code": <N>, "result": {"message": "<error description>"}}
 *
 * Returns: (transfer full) (nullable): the error message string, or NULL
 */
static gchar *
fu_snapd_uefi_plugin_extract_error_message(const guint8 *data, gsize len)
{
	g_autoptr(FwupdJsonParser) json_parser = fwupd_json_parser_new();
	g_autoptr(FwupdJsonNode) json_node = NULL;
	g_autoptr(FwupdJsonObject) json_rsp = NULL;
	g_autoptr(FwupdJsonObject) json_result = NULL;
	g_autoptr(GBytes) blob = g_bytes_new(data, len);
	GRefString *msg;

	/* set appropriate limits for a small error response */
	fwupd_json_parser_set_max_depth(json_parser, 5);
	fwupd_json_parser_set_max_items(json_parser, 10);
	fwupd_json_parser_set_max_quoted(json_parser, 1000);

	json_node =
	    fwupd_json_parser_load_from_bytes(json_parser, blob, FWUPD_JSON_LOAD_FLAG_NONE, NULL);
	if (json_node == NULL)
		return NULL;
	json_rsp = fwupd_json_node_get_object(json_node, NULL);
	if (json_rsp == NULL)
		return NULL;
	json_result = fwupd_json_object_get_object(json_rsp, "result", NULL);
	if (json_result == NULL)
		return NULL;
	msg = fwupd_json_object_get_string(json_result, "message", NULL);
	if (msg == NULL)
		return NULL;
	return g_strdup(msg);
}

static gboolean
fu_snapd_uefi_plugin_simple_req(FuSnapPlugin *self,
				const gchar *endpoint,
				const gchar *data,
				gsize len,
				GError **error)
{
	CURLcode res = -1;
	glong status_code = 0;
	g_autoptr(CURL) curl = NULL;
	g_autofree gchar *endpoint_str = NULL;
	g_autoptr(GByteArray) rsp_buf = g_byte_array_new();

	/* plugin startup failed */
	if (self->curl_template == NULL) {
		g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_INTERNAL, "no curl template");
		return FALSE;
	}

	/* duplicate a preconfigured curl handle */
	curl = curl_easy_duphandle(self->curl_template);

	endpoint_str = g_strdup_printf("http://localhost%s", endpoint);

	(void)curl_easy_setopt(curl, CURLOPT_URL, endpoint_str);

	(void)curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, len);
	(void)curl_easy_setopt(curl, CURLOPT_POSTFIELDS, data);

	/* collect response for debugging */
	(void)curl_easy_setopt(curl, CURLOPT_WRITEDATA, rsp_buf);
	(void)curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, fu_snapd_uefi_plugin_rsp_cb);

	res = curl_easy_perform(curl);
	if (res != CURLE_OK) {
		/* TODO inspect curl specific error */
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "failed to communicate with snapd: %s",
			    curl_easy_strerror(res));
		return FALSE;
	}

	curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status_code);
	if (status_code == 404) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "snapd notification endpoint not supported by snapd API");
		return FALSE;
	}

	if (status_code != 200) {
		g_autofree gchar *snapd_msg = NULL;
		g_autofree gchar *rsp = NULL;

		if (rsp_buf->len > 0) {
			snapd_msg =
			    fu_snapd_uefi_plugin_extract_error_message(rsp_buf->data, rsp_buf->len);
			/* make sure the response is printable */
			rsp = fu_strsafe((const char *)rsp_buf->data, rsp_buf->len);
		}

		g_info("snapd request failed with status %ld, response: %s",
		       status_code,
		       rsp != NULL ? rsp : "<none>");

		if (snapd_msg != NULL) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INTERNAL,
				    "snapd request failed with status %ld: %s",
				    status_code,
				    snapd_msg);
			return FALSE;
		}
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "snapd request failed with status %ld",
			    status_code);
		return FALSE;
	}

	return TRUE;
}

static gboolean
fu_snapd_uefi_plugin_is_in_snap(void)
{
	return getenv("SNAP") != NULL;
}

static gboolean
fu_snapd_uefi_plugin_startup(FuPlugin *plugin, FuProgress *progress, GError **error)
{
	FuSnapPlugin *self = FU_SNAPD_UEFI_PLUGIN(plugin);
	FuContext *ctx = fu_plugin_get_context(plugin);
	g_autofree gchar *snapd_snap_socket_override =
	    fu_plugin_get_config_value(plugin, "SnapdSocketPathOverride");
	g_autoptr(FwupdJsonObject) json_obj = fwupd_json_object_new();
	g_autoptr(GError) error_local = NULL;
	g_autoptr(GString) msg = NULL;

	/* used in the self test */
	self->db_override = fu_plugin_get_config_value(plugin, "KeyDBOverride");

	/* only enable snapd integration if either running inside a snap or we detect that this is a
	snapd FDE setup. either of these cases makes snapd integration mandatory */
	if (!fu_snapd_uefi_plugin_is_in_snap() &&
	    !fu_context_has_flag(ctx, FU_CONTEXT_FLAG_FDE_SNAPD)) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "not run as a snap and no snap FDE");
		return FALSE;
	}

	/* default path is different inside the snap sandbox vs out */
	self->curl_template = curl_easy_init();
	if (snapd_snap_socket_override != NULL) {
		(void)curl_easy_setopt(self->curl_template,
				       CURLOPT_UNIX_SOCKET_PATH,
				       snapd_snap_socket_override);
	} else {
		const gchar *snapd_snap_socket = fu_snapd_uefi_plugin_is_in_snap()
						     ? "/run/snapd-snap.socket"
						     : "/run/snapd.socket";
		/* use snap dedicated socket when running inside a snap */
		(void)curl_easy_setopt(self->curl_template,
				       CURLOPT_UNIX_SOCKET_PATH,
				       snapd_snap_socket);
	}

	/* set up curl */
	self->req_hdrs = curl_slist_append(self->req_hdrs, "Content-Type: application/json");
	(void)curl_easy_setopt(self->curl_template, CURLOPT_HTTPHEADER, self->req_hdrs);

	/* notify snapd of that the DBX manager has started */
	fwupd_json_object_add_string(json_obj, "action", "efi-secureboot-update-startup");
	msg = fwupd_json_object_to_string(json_obj, FWUPD_JSON_EXPORT_FLAG_NONE);
	if (!fu_snapd_uefi_plugin_simple_req(self,
					     "/v2/system-secureboot",
					     msg->str,
					     msg->len,
					     &error_local)) {
		/* unless we got specific error indicating lack of relevant APIs, snapd integration
		 * is considered to be supported, even if snapd itself cannot be reached */
		if (g_error_matches(error_local, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED))
			/* relevant API is not supported */
			self->integration_status = FU_SNAPD_API_UNAVAILABLE;
		else
			/* API present, but requests fail */
			self->integration_status = FU_SNAPD_API_FAILED;

		g_info("snapd integration non-functional: %s", error_local->message);
	} else {
		g_info("snapd integration enabled");
		self->integration_status = FU_SNAPD_API_OK;
	}
	return TRUE;
}

static gboolean
fu_snapd_uefi_plugin_cleanup(FuSnapPlugin *self, FuDevice *device, GError **error)
{
	g_autoptr(FwupdJsonObject) json_obj = fwupd_json_object_new();
	g_autoptr(GString) msg = NULL;

	/* notify of an completed update to one of secureboot key databases --
	 * a successful call shall result in completion of a corresponding change on the
	 * snapd side */
	fwupd_json_object_add_string(json_obj, "action", "efi-secureboot-update-db-cleanup");
	msg = fwupd_json_object_to_string(json_obj, FWUPD_JSON_EXPORT_FLAG_NONE);
	if (!fu_snapd_uefi_plugin_simple_req(self,
					     "/v2/system-secureboot",
					     msg->str,
					     msg->len,
					     error)) {
		g_prefix_error_literal(error, "failed to notify snapd of cleanup: ");
		return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_snapd_uefi_plugin_composite_cleanup(FuPlugin *plugin,
				       GPtrArray *devices,
				       FwupdUpdateState update_state,
				       GError **error)
{
	FuSnapPlugin *self = FU_SNAPD_UEFI_PLUGIN(plugin);

	if (self->integration_status == FU_SNAPD_API_UNAVAILABLE)
		return TRUE;

	/* only for UEFI updates */
	for (guint i = 0; i < devices->len; i++) {
		FuDevice *device = g_ptr_array_index(devices, i);
		if (fu_snapd_uefi_plugin_device_to_key_database(self, device) == NULL)
			continue;
		if (!fu_snapd_uefi_plugin_cleanup(self, device, error))
			return FALSE;
	}
	return TRUE;
}

static gboolean
fu_snapd_uefi_plugin_composite_peek_firmware(FuPlugin *plugin,
					     FuDevice *device,
					     FuFirmware *firmware,
					     FuProgress *progress,
					     FwupdInstallFlags flags,
					     GError **error)
{
	FuSnapPlugin *self = FU_SNAPD_UEFI_PLUGIN(plugin);
	const gchar *key_database;
	g_autoptr(FwupdJsonObject) json_obj = fwupd_json_object_new();
	g_autoptr(GString) msg = NULL;

	if (self->integration_status == FU_SNAPD_API_UNAVAILABLE)
		return TRUE;

	/* not interesting */
	key_database = fu_snapd_uefi_plugin_device_to_key_database(self, device);
	if (key_database == NULL)
		return TRUE;

	/* either an EFI variable-authentication, a zipfile or unsupported */
	if (FU_IS_EFI_VARIABLE_AUTHENTICATION2(firmware)) {
		g_autoptr(GBytes) fw = fu_firmware_get_bytes(firmware, error);
		if (fw == NULL)
			return FALSE;
		fwupd_json_object_add_bytes(json_obj, "payload", fw);
	} else if (FU_IS_ZIP_FIRMWARE(firmware)) {
		g_autoptr(FwupdJsonArray) json_arr = fwupd_json_array_new();
		g_autoptr(GPtrArray) images = fu_firmware_get_images(firmware);
		for (guint i = 0; i < images->len; i++) {
			FuFirmware *image = g_ptr_array_index(images, i);
			g_autoptr(GBytes) fw = fu_firmware_get_bytes(image, error);
			if (fw == NULL)
				return FALSE;
			fwupd_json_array_add_bytes(json_arr, fw);
		}
		fwupd_json_object_add_array(json_obj, "payloads", json_arr);
	} else {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "failed to send %s firmware to snapd",
			    G_OBJECT_TYPE_NAME(firmware));
		return FALSE;
	}

	/* Notify of an upcoming update to the DBX. A successful call shall initiate a
	 * change tracking an update to the DBX on the snapd side */
	fwupd_json_object_add_string(json_obj, "action", "efi-secureboot-update-db-prepare");
	fwupd_json_object_add_string(json_obj, "key-database", key_database);

	msg = fwupd_json_object_to_string(json_obj, FWUPD_JSON_EXPORT_FLAG_NONE);
	if (!fu_snapd_uefi_plugin_simple_req(self,
					     "/v2/system-secureboot",
					     msg->str,
					     msg->len,
					     error)) {
		g_prefix_error_literal(error, "failed to notify snapd of prepare: ");
		return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_snapd_uefi_plugin_modify_config(FuPlugin *plugin,
				   const gchar *key,
				   const gchar *value,
				   GError **error)
{
	const gchar *keys[] = {
	    "SnapdSocketPathOverride", /* override for snapd socket path, used in tests */
	    "KeyDBOverride",	       /* override for the DB path, used in tests */
	    NULL,
	};
	if (!g_strv_contains(keys, key)) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "config key %s not supported",
			    key);
		return FALSE;
	}
	return fu_plugin_set_config_value(plugin, key, value, error);
}

static void
fu_snapd_uefi_plugin_init(FuSnapPlugin *self)
{
}

static void
fu_snapd_uefi_plugin_finalize(GObject *object)
{
	FuSnapPlugin *self = FU_SNAPD_UEFI_PLUGIN(object);

	g_free(self->db_override);
	if (self->req_hdrs != NULL)
		curl_slist_free_all(self->req_hdrs);
	if (self->curl_template != NULL)
		curl_easy_cleanup(self->curl_template);

	G_OBJECT_CLASS(fu_snapd_uefi_plugin_parent_class)->finalize(object);
}

static void
fu_snapd_uefi_plugin_class_init(FuSnapPluginClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS(klass);
	FuPluginClass *plugin_class = FU_PLUGIN_CLASS(klass);

	plugin_class->startup = fu_snapd_uefi_plugin_startup;
	plugin_class->device_registered = fu_snapd_uefi_plugin_device_registered;
	plugin_class->composite_cleanup = fu_snapd_uefi_plugin_composite_cleanup;
	plugin_class->composite_peek_firmware = fu_snapd_uefi_plugin_composite_peek_firmware;
	plugin_class->modify_config = fu_snapd_uefi_plugin_modify_config;

	object_class->finalize = fu_snapd_uefi_plugin_finalize;
}
