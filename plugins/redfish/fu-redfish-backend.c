/*
 * Copyright 2017 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include <string.h>

#include "fu-redfish-backend.h"
#include "fu-redfish-common.h"
#include "fu-redfish-hpe-device.h"
#include "fu-redfish-legacy-device.h"
#include "fu-redfish-multipart-device.h"
#include "fu-redfish-request.h"
#include "fu-redfish-smbios.h"
#include "fu-redfish-smc-device.h"

struct _FuRedfishBackend {
	FuBackend parent_instance;
	gchar *hostname;
	gchar *username;
	gchar *password;
	gchar *session_key_file;
	gchar *session_key;
	gchar *session_uri;
	guint port;
	gchar *vendor;
	gchar *version;
	gchar *uuid;
	gchar *update_uri_path;
	gchar *push_uri_path;
	gchar *path_prefix;
	gboolean use_https;
	gboolean cacheck;
	gboolean wildcard_targets;
	gint64 max_image_size; /* bytes */
	gchar *system_id;
	GType device_gtype;
	GHashTable *request_cache; /* str:GByteArray */
	CURLSH *curlsh;
};

G_DEFINE_TYPE(FuRedfishBackend, fu_redfish_backend, FU_TYPE_BACKEND)

const gchar *
fu_redfish_backend_get_vendor(FuRedfishBackend *self)
{
	return self->vendor;
}

const gchar *
fu_redfish_backend_get_version(FuRedfishBackend *self)
{
	return self->version;
}

const gchar *
fu_redfish_backend_get_uuid(FuRedfishBackend *self)
{
	return self->uuid;
}

/* read on demand so that a rotated token is used by the next request */
static gchar *
fu_redfish_backend_get_bearer_token(FuRedfishBackend *self)
{
	return fu_backend_get_config_str(FU_BACKEND(self), "BearerToken");
}

FuRedfishRequest *
fu_redfish_backend_request_new(FuRedfishBackend *self, GError **error)
{
	g_autoptr(FuRedfishRequest) request = NULL;
	CURL *curl;
#if CURL_AT_LEAST_VERSION(7, 63, 0)
	CURLU *uri;
	CURLUcode rc;
#else
	g_autofree gchar *uri = NULL;
#endif
	g_autofree gchar *user_agent = NULL;
	g_autofree gchar *port = g_strdup_printf("%u", self->port);
	g_autofree gchar *bearer_token = NULL;

	g_return_val_if_fail(FU_IS_REDFISH_BACKEND(self), NULL);
	g_return_val_if_fail(error == NULL || *error == NULL, NULL);

	/* sanity check */
	if (self->hostname == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "no hostname set");
		return NULL;
	}

	/* set the cache location */
	request = g_object_new(FU_TYPE_REDFISH_REQUEST, NULL);
	fu_redfish_request_set_cache(request, self->request_cache);
	fu_redfish_request_set_curlsh(request, self->curlsh);
	if (self->path_prefix != NULL)
		fu_redfish_request_set_path_prefix(request, self->path_prefix);

	/* set up defaults */
	curl = fu_redfish_request_get_curl(request);
#if CURL_AT_LEAST_VERSION(7, 63, 0)
	uri = fu_redfish_request_get_uri(request);
	rc = curl_url_set(uri, CURLUPART_SCHEME, self->use_https ? "https" : "http", 0);
	if (rc != CURLUE_OK) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "failed to set URI scheme: 0x%x",
			    (guint)rc);
		return NULL;
	}
	rc = curl_url_set(uri, CURLUPART_HOST, self->hostname, 0);
	if (rc != CURLUE_OK) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "failed to set URI host %s: 0x%x",
			    self->hostname,
			    (guint)rc);
		return NULL;
	}
	rc = curl_url_set(uri, CURLUPART_PORT, port, 0);
	if (rc != CURLUE_OK) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "failed to set URI port %s: 0x%x",
			    port,
			    (guint)rc);
		return NULL;
	}
	(void)curl_easy_setopt(curl, CURLOPT_CURLU, uri);
#else
	uri =
	    g_strdup_printf("%s://%s:%s", self->use_https ? "https" : "http", self->hostname, port);
	(void)curl_easy_setopt(curl, CURLOPT_URL, uri);
#endif
	(void)curl_easy_setopt(curl, CURLOPT_TIMEOUT, (glong)180);

	bearer_token = fu_redfish_backend_get_bearer_token(self);

	if (self->session_key_file != NULL) {
		g_autofree gchar *session_key = fu_redfish_backend_get_session_key(self, error);
		if (session_key == NULL)
			return NULL;
		fu_redfish_request_set_auth_token(request, session_key);
	} else if (bearer_token != NULL) {
		/* Some custom implementation require special authentication through bearer token.
		 * Let's use that if configured to do so. */
		(void)curl_easy_setopt(curl, CURLOPT_HTTPAUTH, (glong)CURLAUTH_BEARER);
		(void)curl_easy_setopt(curl, CURLOPT_XOAUTH2_BEARER, bearer_token);
	} else {
		/* Here is the common auth scenario, when no specific bearer token is configured.
		 * since DSP0266 makes Basic Authorization a requirement,
		 * it is safe to use Basic Auth for all implementations */
		(void)curl_easy_setopt(curl, CURLOPT_HTTPAUTH, (glong)CURLAUTH_BASIC);
		(void)curl_easy_setopt(curl, CURLOPT_USERNAME, self->username);
		(void)curl_easy_setopt(curl, CURLOPT_PASSWORD, self->password);
	}

	/* setup networking */
	user_agent = g_strdup_printf("%s/%s", PACKAGE_NAME, PACKAGE_VERSION);
	(void)curl_easy_setopt(curl, CURLOPT_USERAGENT, user_agent);
	(void)curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 60L);
	if (!self->cacheck) {
		(void)curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
		(void)curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
	}

	/* success */
	return g_steal_pointer(&request);
}

static gboolean
fu_redfish_backend_coldplug_member(FuRedfishBackend *self,
				   FwupdJsonObject *json_obj,
				   GError **error)
{
	g_autoptr(FuDevice) dev = NULL;
	g_autoptr(FuDeviceLocker) locker = NULL;
	g_autoptr(GError) error_local = NULL;

	/* create of the correct type */
	dev = g_object_new(self->device_gtype,
			   "context",
			   fu_backend_get_context(FU_BACKEND(self)),
			   "backend",
			   self,
			   "member",
			   json_obj,
			   NULL);

	/* Dell specific currently */
	if (self->system_id != NULL) {
		fu_device_add_instance_str(dev, "SYSTEMID", self->system_id);

		/* ensure the reboot is not done immediately after installation */
		if (self->device_gtype == FU_TYPE_REDFISH_MULTIPART_DEVICE &&
		    self->system_id != NULL) {
			fu_redfish_multipart_device_set_apply_time(FU_REDFISH_MULTIPART_DEVICE(dev),
								   "OnReset");
		}
	}

	/* some vendors do not specify the Targets array when updating */
	if (self->wildcard_targets)
		fu_device_add_private_flag(dev, FU_REDFISH_DEVICE_FLAG_WILDCARD_TARGETS);

	/* probe + setup */
	locker = fu_device_locker_new(dev, &error_local);
	if (locker == NULL) {
		if (g_error_matches(error_local, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED)) {
			g_debug("failed to setup: %s", error_local->message);
			return TRUE;
		}
		g_propagate_error(error, g_steal_pointer(&error_local));
		return FALSE;
	}
	if (self->max_image_size != 0)
		fu_device_set_firmware_size_max(dev, (guint64)self->max_image_size);
	fu_backend_device_added(FU_BACKEND(self), dev);
	return TRUE;
}

static gboolean
fu_redfish_backend_coldplug_collection(FuRedfishBackend *self,
				       FwupdJsonObject *json_obj,
				       GError **error)
{
	g_autoptr(FwupdJsonArray) json_arr_members = NULL;

	json_arr_members = fwupd_json_object_get_array(json_obj, "Members", error);
	if (json_arr_members == NULL)
		return FALSE;
	for (guint i = 0; i < fwupd_json_array_get_size(json_arr_members); i++) {
		const gchar *member_uri;
		g_autoptr(FuRedfishRequest) request = NULL;
		g_autoptr(FwupdJsonObject) json_obj_member = NULL;
		g_autoptr(FwupdJsonObject) json_obj_tmp = NULL;

		request = fu_redfish_backend_request_new(self, error);
		if (request == NULL)
			return FALSE;

		json_obj_member = fwupd_json_array_get_object(json_arr_members, i, error);
		if (json_obj_member == NULL)
			return FALSE;
		member_uri = fwupd_json_object_get_string(json_obj_member, "@odata.id", error);
		if (member_uri == NULL)
			return FALSE;

		/* create the device for the member */
		if (!fu_redfish_request_perform(request,
						member_uri,
						FU_REDFISH_REQUEST_PERFORM_FLAG_LOAD_JSON,
						error)) {
			g_prefix_error(error, "failed to coldplug %s: ", member_uri);
			return FALSE;
		}
		json_obj_tmp = fu_redfish_request_get_json_object(request, error);
		if (json_obj_tmp == NULL)
			return FALSE;
		if (!fu_redfish_backend_coldplug_member(self, json_obj_tmp, error))
			return FALSE;
	}
	return TRUE;
}

static gboolean
fu_redfish_backend_coldplug_inventory(FuRedfishBackend *self,
				      FwupdJsonObject *json_inventory,
				      GError **error)
{
	const gchar *collection_uri;
	g_autoptr(FuRedfishRequest) request = NULL;
	g_autoptr(FwupdJsonObject) json_obj = NULL;

	request = fu_redfish_backend_request_new(self, error);
	if (request == NULL)
		return FALSE;

	collection_uri = fwupd_json_object_get_string(json_inventory, "@odata.id", error);
	if (collection_uri == NULL)
		return FALSE;
	if (!fu_redfish_request_perform(request,
					collection_uri,
					FU_REDFISH_REQUEST_PERFORM_FLAG_LOAD_JSON,
					error)) {
		g_prefix_error(error, "failed to coldplug %s: ", collection_uri);
		return FALSE;
	}
	json_obj = fu_redfish_request_get_json_object(request, error);
	if (json_obj == NULL)
		return FALSE;
	return fu_redfish_backend_coldplug_collection(self, json_obj, error);
}

static void
fu_redfish_backend_check_wildcard_targets(FuRedfishBackend *self)
{
	g_autoptr(GPtrArray) devices = fu_backend_get_devices(FU_BACKEND(self));
	g_autoptr(GHashTable) device_by_id0 = g_hash_table_new(g_str_hash, g_str_equal);

	/* does the SoftwareId exist from a different device */
	for (guint i = 0; i < devices->len; i++) {
		FuDevice *device_old;
		FuDevice *device_tmp = g_ptr_array_index(devices, i);
		GPtrArray *ids = fu_device_get_instance_ids(device_tmp);
		const gchar *id0 = g_ptr_array_index(ids, 0);
		device_old = g_hash_table_lookup(device_by_id0, id0);
		if (device_old == NULL) {
			g_hash_table_insert(device_by_id0, (gpointer)device_tmp, (gpointer)id0);
			continue;
		}
		fu_device_add_flag(device_tmp, FWUPD_DEVICE_FLAG_WILDCARD_INSTALL);
		fu_device_add_flag(device_old, FWUPD_DEVICE_FLAG_WILDCARD_INSTALL);
	}
}

static void
fu_redfish_backend_set_session_key(FuRedfishBackend *self, const gchar *session_key)
{
	g_set_str(&self->session_key, session_key);
}

/**
 * fu_redfish_backend_set_session_uri:
 * @self: a #FuRedfishBackend
 * @session_uri: (nullable): Redfish session URI
 *
 * Sets the Redfish session URI used when deleting the active session.
 **/
static void
fu_redfish_backend_set_session_uri(FuRedfishBackend *self, const gchar *session_uri)
{
	g_set_str(&self->session_uri, session_uri);
}

static size_t
fu_redfish_backend_session_headers_callback(char *ptr, size_t size, size_t nmemb, void *userdata)
{
	FuRedfishBackend *self = FU_REDFISH_BACKEND(userdata);
	if ((size * nmemb) > 16 && g_ascii_strncasecmp(ptr, "X-Auth-Token:", 13) == 0) {
		g_autofree gchar *session_key = NULL;
		/* string also includes \r\n at the end */
		session_key = g_strndup(ptr + 14, (size * nmemb) - 16);
		fu_redfish_backend_set_session_key(self, session_key);
	}
	return size * nmemb;
}

gboolean
fu_redfish_backend_create_session(FuRedfishBackend *self, GError **error)
{
	const gchar *session_uri;
	g_autofree gchar *session_key = NULL;
	g_autoptr(FuRedfishRequest) request = NULL;
	g_autoptr(FwupdJsonObject) json_obj = fwupd_json_object_new();
	g_autoptr(FwupdJsonObject) json_obj_resp = NULL;

	/* not needed */
	if (self->session_key != NULL || self->session_key_file != NULL)
		return TRUE;

	fwupd_json_object_add_string(json_obj, "UserName", self->username);
	fwupd_json_object_add_string(json_obj, "Password", self->password);

	request = fu_redfish_backend_request_new(self, error);
	if (request == NULL)
		return FALSE;
	(void)curl_easy_setopt(fu_redfish_request_get_curl(request), CURLOPT_HEADERDATA, self);
	(void)curl_easy_setopt(fu_redfish_request_get_curl(request),
			       CURLOPT_HEADERFUNCTION,
			       fu_redfish_backend_session_headers_callback);

	/* create URI and poll */
	if (!fu_redfish_request_perform_full(request,
					     "/redfish/v1/SessionService/Sessions",
					     "POST",
					     json_obj,
					     FU_REDFISH_REQUEST_PERFORM_FLAG_LOAD_JSON,
					     error)) {
		g_prefix_error_literal(error, "failed to create session: ");
		return FALSE;
	}

	/* check this was set */
	session_key = fu_redfish_backend_get_session_key(self, error);
	if (session_key == NULL)
		return FALSE;

	/* save the session URI so we can log out later */
	json_obj_resp = fu_redfish_request_get_json_object(request, error);
	if (json_obj_resp == NULL) {
		fu_redfish_backend_set_session_key(self, NULL);
		return FALSE;
	}
	session_uri = fwupd_json_object_get_string(json_obj_resp, "@odata.id", error);
	if (session_uri == NULL) {
		g_prefix_error_literal(error, "failed to get session URI: ");
		fu_redfish_backend_set_session_key(self, NULL);
		return FALSE;
	}
	fu_redfish_backend_set_session_uri(self, session_uri);

	/* success */
	return TRUE;
}

/**
 * fu_redfish_backend_delete_session:
 * @self: a #FuRedfishBackend
 * @error: (nullable): optional return location for an error
 *
 * Logs out of the Redfish session previously opened with
 * fu_redfish_backend_create_session() by issuing a `DELETE` on the stored
 * session URI. The session key and URI are cleared on success.
 *
 * If no session is currently active this is a no-op and returns successfully.
 *
 * Returns: %TRUE for success
 **/
gboolean
fu_redfish_backend_delete_session(FuRedfishBackend *self, GError **error)
{
	g_autoptr(FuRedfishRequest) request = NULL;
	CURL *curl;

	g_return_val_if_fail(FU_IS_REDFISH_BACKEND(self), FALSE);

	/* nothing to do */
	if (self->session_key == NULL && self->session_uri == NULL)
		return TRUE;

	/* we should never have one without the other */
	if (self->session_key == NULL || self->session_uri == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INTERNAL,
				    "inconsistent session state, cannot delete session");
		return FALSE;
	}

	request = fu_redfish_backend_request_new(self, error);
	if (request == NULL)
		return FALSE;
	fu_redfish_request_set_auth_token(request, self->session_key);
	curl = fu_redfish_request_get_curl(request);
	(void)curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "DELETE");
	if (!fu_redfish_request_perform(request, self->session_uri, 0, error)) {
		g_prefix_error_literal(error, "failed to delete session: ");
		return FALSE;
	}

	/* the session is no longer valid */
	fu_redfish_backend_set_session_key(self, NULL);
	fu_redfish_backend_set_session_uri(self, NULL);

	/* success */
	return TRUE;
}

static void
fu_redfish_backend_set_push_uri_path(FuRedfishBackend *self, const gchar *push_uri_path)
{
	g_set_str(&self->push_uri_path, push_uri_path);
}

void
fu_redfish_backend_set_path_prefix(FuRedfishBackend *self, const gchar *path_prefix)
{
	g_set_str(&self->path_prefix, path_prefix);
}

GType
fu_redfish_backend_get_device_gtype(FuRedfishBackend *self)
{
	g_return_val_if_fail(FU_IS_REDFISH_BACKEND(self), G_TYPE_INVALID);
	return self->device_gtype;
}

/* for tests */
gboolean
fu_redfish_backend_ensure_device_gtype(FuRedfishBackend *self, GError **error)
{
	FuContext *ctx = fu_backend_get_context(FU_BACKEND(self));
	GPtrArray *hwids = fu_context_get_hwid_guids(ctx);

	g_return_val_if_fail(FU_IS_REDFISH_BACKEND(self), FALSE);
	g_return_val_if_fail(error == NULL || *error == NULL, FALSE);

	for (guint i = 0; i < hwids->len; i++) {
		const gchar *hwid = g_ptr_array_index(hwids, i);
		const gchar *tmp;
		GType gtype;

		tmp = fu_context_lookup_quirk_by_id(ctx, hwid, "RedfishDeviceGType");
		if (tmp == NULL)
			continue;
		if (!fu_gtype_from_name(tmp, &gtype, FU_TYPE_REDFISH_DEVICE, error))
			return FALSE;
		if (gtype == FU_TYPE_REDFISH_DEVICE) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "%s is not an updatable Redfish device type",
				    tmp);
			return FALSE;
		}
		self->device_gtype = gtype;
		break;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_redfish_backend_has_smc_update_path(FwupdJsonObject *json_obj)
{
	const gchar *tmp_str;
	g_autoptr(FwupdJsonObject) json_actions = NULL;
	g_autoptr(FwupdJsonObject) json_start = NULL;

	json_actions = fwupd_json_object_get_object(json_obj, "Actions", NULL);
	if (json_actions == NULL)
		return FALSE;
	json_start = fwupd_json_object_get_object(json_actions, "#UpdateService.StartUpdate", NULL);
	if (json_start == NULL)
		return FALSE;
	tmp_str = fwupd_json_object_get_string(json_start, "target", NULL);
	if (tmp_str == NULL)
		return FALSE;
	return g_strcmp0(tmp_str, "/redfish/v1/UpdateService/Actions/UpdateService.StartUpdate") ==
	       0;
}

static gboolean
fu_redfish_backend_coldplug(FuBackend *backend, FuProgress *progress, GError **error)
{
	FuRedfishBackend *self = FU_REDFISH_BACKEND(backend);
	gboolean service_enabled = FALSE;
	gint64 max_image_size = 0;
	g_autoptr(FuRedfishRequest) request = NULL;
	g_autoptr(FwupdJsonObject) json_firmware = NULL;
	g_autoptr(FwupdJsonObject) json_obj = NULL;
	g_autoptr(FwupdJsonObject) json_software = NULL;

	/* nothing set */
	if (self->update_uri_path == NULL) {
		g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_INTERNAL, "no update_uri_path");
		return FALSE;
	}

	/* get the update service */
	request = fu_redfish_backend_request_new(self, error);
	if (request == NULL)
		return FALSE;
	if (!fu_redfish_request_perform(request,
					self->update_uri_path,
					FU_REDFISH_REQUEST_PERFORM_FLAG_LOAD_JSON,
					error)) {
		g_prefix_error(error, "failed to coldplug %s: ", self->update_uri_path);
		return FALSE;
	}

	json_obj = fu_redfish_request_get_json_object(request, error);
	if (json_obj == NULL)
		return FALSE;
	if (!fwupd_json_object_get_boolean_with_default(json_obj,
							"ServiceEnabled",
							&service_enabled,
							TRUE,
							error))
		return FALSE;
	if (!service_enabled) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "service is not enabled");
		return FALSE;
	}
	if (self->push_uri_path == NULL) {
		const gchar *tmp =
		    fwupd_json_object_get_string(json_obj, "MultipartHttpPushUri", NULL);
		if (tmp != NULL) {
			if (g_strcmp0(self->vendor, "SMCI") == 0 &&
			    fu_redfish_backend_has_smc_update_path(json_obj)) {
				self->device_gtype = FU_TYPE_REDFISH_SMC_DEVICE;
			} else {
				self->device_gtype = FU_TYPE_REDFISH_MULTIPART_DEVICE;
			}
			fu_redfish_backend_set_push_uri_path(self, tmp);
		}
	}
	if (self->push_uri_path == NULL) {
		const gchar *tmp = fwupd_json_object_get_string(json_obj, "HttpPushUri", NULL);
		if (tmp != NULL) {
			if (self->vendor != NULL && g_str_equal(self->vendor, "HPE"))
				self->device_gtype = FU_TYPE_REDFISH_HPE_DEVICE;
			else
				self->device_gtype = FU_TYPE_REDFISH_LEGACY_DEVICE;
			fu_redfish_backend_set_push_uri_path(self, tmp);
		}
	}
	if (self->push_uri_path == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "HttpPushUri and MultipartHttpPushUri are invalid");
		return FALSE;
	}

	/* a system quirk can override the device type chosen above */
	if (!fu_redfish_backend_ensure_device_gtype(self, error))
		return FALSE;

	if (!fwupd_json_object_get_integer_with_default(json_obj,
							"MaxImageSizeBytes",
							&max_image_size,
							-1,
							error))
		return FALSE;
	if (max_image_size != -1)
		self->max_image_size = max_image_size;

	json_firmware = fwupd_json_object_get_object(json_obj, "FirmwareInventory", NULL);
	if (json_firmware != NULL)
		return fu_redfish_backend_coldplug_inventory(self, json_firmware, error);
	json_software = fwupd_json_object_get_object(json_obj, "SoftwareInventory", NULL);
	if (json_software != NULL)
		return fu_redfish_backend_coldplug_inventory(self, json_software, error);

	/* work out if we have multiple devices with the same SoftwareId */
	if (self->wildcard_targets)
		fu_redfish_backend_check_wildcard_targets(self);

	/* success */
	return TRUE;
}

static void
fu_redfish_backend_set_update_uri_path(FuRedfishBackend *self, const gchar *update_uri_path)
{
	g_set_str(&self->update_uri_path, update_uri_path);
}

static gboolean
fu_redfish_backend_setup_dell_member(FuRedfishBackend *self,
				     const gchar *member_uri,
				     GError **error)
{
	gint64 system_id = 0;
	g_autoptr(FuRedfishRequest) request = NULL;
	g_autoptr(FwupdJsonObject) json_obj = NULL;
	g_autoptr(FwupdJsonObject) json_oem_dell = NULL;
	g_autoptr(FwupdJsonObject) json_oem_dell_system = NULL;
	g_autoptr(FwupdJsonObject) json_oem = NULL;

	request = fu_redfish_backend_request_new(self, error);
	if (request == NULL)
		return FALSE;

	if (!fu_redfish_request_perform(request,
					member_uri,
					FU_REDFISH_REQUEST_PERFORM_FLAG_LOAD_JSON,
					error)) {
		g_prefix_error(error, "failed to setup dell member %s: ", member_uri);
		return FALSE;
	}
	json_obj = fu_redfish_request_get_json_object(request, error);
	if (json_obj == NULL)
		return FALSE;
	if (!fwupd_json_object_has_node(json_obj, "Oem")) {
		g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_NOT_FOUND, "no Oem in Member");
		return FALSE;
	}
	json_oem = fwupd_json_object_get_object(json_obj, "Oem", error);
	if (json_oem == NULL)
		return FALSE;
	json_oem_dell = fwupd_json_object_get_object(json_oem, "Dell", error);
	if (json_oem_dell == NULL) {
		g_prefix_error_literal(error, "no OEM/Dell: ");
		return FALSE;
	}
	json_oem_dell_system = fwupd_json_object_get_object(json_oem_dell, "DellSystem", error);
	if (json_oem_dell_system == NULL) {
		g_prefix_error_literal(error, "no OEM/Dell/DellSystem: ");
		return FALSE;
	}
	if (!fwupd_json_object_get_integer(json_oem_dell_system, "SystemID", &system_id, error)) {
		g_prefix_error_literal(error, "no OEM/Dell/DellSystem/SystemID: ");
		return FALSE;
	}

	/* success */
	self->system_id = g_strdup_printf("%04X", (guint16)system_id);
	return TRUE;
}

static gboolean
fu_redfish_backend_setup_dell(FuRedfishBackend *self, GError **error)
{
	const gchar *member_uri;
	g_autoptr(FuRedfishRequest) request = NULL;
	g_autoptr(FwupdJsonArray) json_arr_members = NULL;
	g_autoptr(FwupdJsonObject) json_obj_member = NULL;
	g_autoptr(FwupdJsonObject) json_obj = NULL;

	request = fu_redfish_backend_request_new(self, error);
	if (request == NULL)
		return FALSE;

	if (!fu_redfish_request_perform(request,
					"/redfish/v1/Systems",
					FU_REDFISH_REQUEST_PERFORM_FLAG_LOAD_JSON,
					error)) {
		g_prefix_error_literal(error, "failed to setup dell: ");
		return FALSE;
	}
	json_obj = fu_redfish_request_get_json_object(request, error);
	if (json_obj == NULL)
		return FALSE;
	json_arr_members = fwupd_json_object_get_array(json_obj, "Members", error);
	if (json_arr_members == NULL)
		return FALSE;
	if (fwupd_json_array_get_size(json_arr_members) == 0) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_FOUND,
				    "empty Members array");
		return FALSE;
	}
	json_obj_member = fwupd_json_array_get_object(json_arr_members, 0, error);
	if (json_obj_member == NULL)
		return FALSE;
	member_uri = fwupd_json_object_get_string(json_obj_member, "@odata.id", error);
	if (member_uri == NULL)
		return FALSE;
	return fu_redfish_backend_setup_dell_member(self, member_uri, error);
}

static gboolean
fu_redfish_backend_setup(FuBackend *backend,
			 FuBackendSetupFlags flags,
			 FuProgress *progress,
			 GError **error)
{
	FuRedfishBackend *self = FU_REDFISH_BACKEND(backend);
	g_autoptr(FwupdJsonObject) json_obj = NULL;
	g_autoptr(FwupdJsonObject) json_update_service = NULL;
	const gchar *data_id;
	const gchar *version = NULL;
	g_autoptr(FuRedfishRequest) request = NULL;

	/* sanity check */
	if (self->port == 0 || self->port > G_MAXUINT16) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "invalid port specified: 0x%x",
			    self->port);
		return FALSE;
	}

	/* try to connect */
	request = fu_redfish_backend_request_new(self, error);
	if (request == NULL)
		return FALSE;
	if (!fu_redfish_request_perform(request,
					"/redfish/v1/",
					FU_REDFISH_REQUEST_PERFORM_FLAG_LOAD_JSON,
					error)) {
		g_prefix_error_literal(error, "failed to connect: ");
		return FALSE;
	}
	json_obj = fu_redfish_request_get_json_object(request, error);
	if (json_obj == NULL)
		return FALSE;
	if (fwupd_json_object_has_node(json_obj, "ServiceVersion")) {
		version = fwupd_json_object_get_string(json_obj, "ServiceVersion", NULL);
	} else if (fwupd_json_object_has_node(json_obj, "RedfishVersion")) {
		version = fwupd_json_object_get_string(json_obj, "RedfishVersion", NULL);
	}
	if (version != NULL)
		g_set_str(&self->version, version);
	if (fwupd_json_object_has_node(json_obj, "UUID"))
		g_set_str(&self->uuid, fwupd_json_object_get_string(json_obj, "UUID", NULL));
	if (fwupd_json_object_has_node(json_obj, "Vendor"))
		g_set_str(&self->vendor, fwupd_json_object_get_string(json_obj, "Vendor", NULL));
	if (g_strcmp0(self->vendor, "Dell") == 0) {
		g_autoptr(GError) error_local = NULL;
		if (!fu_redfish_backend_setup_dell(self, &error_local))
			g_debug("no Dell system ID: %s", error_local->message);
	}
	json_update_service = fwupd_json_object_get_object(json_obj, "UpdateService", error);
	if (json_update_service == NULL)
		return FALSE;
	data_id = fwupd_json_object_get_string(json_update_service, "@odata.id", error);
	if (data_id == NULL)
		return FALSE;
	fu_redfish_backend_set_update_uri_path(self, data_id);
	return TRUE;
}

static void
fu_redfish_backend_invalidate(FuBackend *backend)
{
	FuRedfishBackend *self = FU_REDFISH_BACKEND(backend);
	g_hash_table_remove_all(self->request_cache);
}

void
fu_redfish_backend_set_hostname(FuRedfishBackend *self, const gchar *hostname)
{
	g_return_if_fail(FU_IS_REDFISH_BACKEND(self));
	g_set_str(&self->hostname, hostname);
}

void
fu_redfish_backend_set_port(FuRedfishBackend *self, guint port)
{
	g_return_if_fail(FU_IS_REDFISH_BACKEND(self));
	self->port = port;
}

void
fu_redfish_backend_set_https(FuRedfishBackend *self, gboolean use_https)
{
	g_return_if_fail(FU_IS_REDFISH_BACKEND(self));
	self->use_https = use_https;
}

void
fu_redfish_backend_set_cacheck(FuRedfishBackend *self, gboolean cacheck)
{
	g_return_if_fail(FU_IS_REDFISH_BACKEND(self));
	self->cacheck = cacheck;
}

void
fu_redfish_backend_set_wildcard_targets(FuRedfishBackend *self, gboolean wildcard_targets)
{
	g_return_if_fail(FU_IS_REDFISH_BACKEND(self));
	self->wildcard_targets = wildcard_targets;
}

void
fu_redfish_backend_set_username(FuRedfishBackend *self, const gchar *username)
{
	g_return_if_fail(FU_IS_REDFISH_BACKEND(self));
	g_set_str(&self->username, username);
}

const gchar *
fu_redfish_backend_get_username(FuRedfishBackend *self)
{
	g_return_val_if_fail(FU_IS_REDFISH_BACKEND(self), NULL);
	return self->username;
}

const gchar *
fu_redfish_backend_get_password(FuRedfishBackend *self)
{
	g_return_val_if_fail(FU_IS_REDFISH_BACKEND(self), NULL);
	return self->password;
}

void
fu_redfish_backend_set_password(FuRedfishBackend *self, const gchar *password)
{
	g_return_if_fail(FU_IS_REDFISH_BACKEND(self));
	g_set_str(&self->password, password);
}

/**
 * fu_redfish_backend_has_bearer_token:
 * @self: a #FuRedfishBackend
 *
 * Gets if a bearer token is configured, in which case it is used for
 * authentication instead of the username and password.
 *
 * Returns: %TRUE if a bearer token is set
 **/
gboolean
fu_redfish_backend_has_bearer_token(FuRedfishBackend *self)
{
	g_autofree gchar *bearer_token = NULL;

	g_return_val_if_fail(FU_IS_REDFISH_BACKEND(self), FALSE);
	bearer_token = fu_redfish_backend_get_bearer_token(self);
	return bearer_token != NULL;
}

void
fu_redfish_backend_set_session_key_file(FuRedfishBackend *self, const gchar *session_key_file)
{
	g_return_if_fail(FU_IS_REDFISH_BACKEND(self));
	g_set_str(&self->session_key_file, session_key_file);
}

const gchar *
fu_redfish_backend_get_session_key_file(FuRedfishBackend *self)
{
	g_return_val_if_fail(FU_IS_REDFISH_BACKEND(self), NULL);
	return self->session_key_file;
}

const gchar *
fu_redfish_backend_get_push_uri_path(FuRedfishBackend *self)
{
	g_return_val_if_fail(FU_IS_REDFISH_BACKEND(self), NULL);
	return self->push_uri_path;
}

gchar *
fu_redfish_backend_get_session_key(FuRedfishBackend *self, GError **error)
{
	g_autofree gchar *session_key = NULL;

	/* pre-cooked or indirect */
	if (self->session_key != NULL) {
		session_key = g_strdup(self->session_key);
	} else if (self->session_key_file != NULL) {
		if (!g_file_get_contents(self->session_key_file, &session_key, NULL, error)) {
			fwupd_error_convert(error);
			return NULL;
		}
		g_strstrip(session_key);
	}

	/* sanity check */
	if (session_key == NULL || session_key[0] == '\0') {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INTERNAL,
				    "failed to get session key");
		return NULL;
	}

	/* success */
	return g_steal_pointer(&session_key);
}

static void
fu_redfish_backend_to_string(FuBackend *backend, guint idt, GString *str)
{
	FuRedfishBackend *self = FU_REDFISH_BACKEND(backend);
	g_autofree gchar *bearer_token = fu_redfish_backend_get_bearer_token(self);
	fwupd_codec_string_append(str, idt, "Hostname", self->hostname);
	fwupd_codec_string_append(str, idt, "Username", self->username);
	fwupd_codec_string_append_bool(str, idt, "Password", self->password != NULL);
	fwupd_codec_string_append_bool(str, idt, "BearerToken", bearer_token != NULL);
	fwupd_codec_string_append(str, idt, "SessionKeyFile", self->session_key_file);
	fwupd_codec_string_append_bool(str, idt, "SessionKey", self->session_key != NULL);
	fwupd_codec_string_append_int(str, idt, "Port", self->port);
	fwupd_codec_string_append(str, idt, "UpdateUriPath", self->update_uri_path);
	fwupd_codec_string_append(str, idt, "PushUriPath", self->push_uri_path);
	if (self->path_prefix != NULL)
		fwupd_codec_string_append(str, idt, "PathPrefix", self->path_prefix);
	fwupd_codec_string_append_bool(str, idt, "UseHttps", self->use_https);
	fwupd_codec_string_append_bool(str, idt, "Cacheck", self->cacheck);
	fwupd_codec_string_append_bool(str, idt, "WildcardTargets", self->wildcard_targets);
	fwupd_codec_string_append_hex(str, idt, "MaxImageSize", self->max_image_size);
	fwupd_codec_string_append(str, idt, "SystemId", self->system_id);
	fwupd_codec_string_append(str, idt, "DeviceGType", g_type_name(self->device_gtype));
}

static void
fu_redfish_backend_finalize(GObject *object)
{
	FuRedfishBackend *self = FU_REDFISH_BACKEND(object);
	g_hash_table_unref(self->request_cache);
	curl_share_cleanup(self->curlsh);
	g_free(self->update_uri_path);
	g_free(self->push_uri_path);
	g_free(self->path_prefix);
	g_free(self->hostname);
	g_free(self->username);
	g_free(self->password);
	g_free(self->session_key_file);
	g_free(self->session_key);
	g_free(self->session_uri);
	g_free(self->vendor);
	g_free(self->version);
	g_free(self->uuid);
	g_free(self->system_id);
	G_OBJECT_CLASS(fu_redfish_backend_parent_class)->finalize(object);
}

static void
fu_redfish_backend_class_init(FuRedfishBackendClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS(klass);
	FuBackendClass *backend_class = FU_BACKEND_CLASS(klass);
	backend_class->coldplug = fu_redfish_backend_coldplug;
	backend_class->setup = fu_redfish_backend_setup;
	backend_class->invalidate = fu_redfish_backend_invalidate;
	backend_class->to_string = fu_redfish_backend_to_string;
	object_class->finalize = fu_redfish_backend_finalize;
}

static void
fu_redfish_backend_init(FuRedfishBackend *self)
{
	fu_backend_add_flag(FU_BACKEND(self), FU_BACKEND_FLAG_CAN_INVALIDATE);
	self->use_https = TRUE;
	self->device_gtype = FU_TYPE_REDFISH_DEVICE;
	self->request_cache = g_hash_table_new_full(g_str_hash,
						    g_str_equal,
						    g_free,
						    (GDestroyNotify)g_byte_array_unref);
	self->curlsh = curl_share_init();
	curl_share_setopt(self->curlsh, CURLSHOPT_SHARE, CURL_LOCK_DATA_COOKIE);
	curl_share_setopt(self->curlsh, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS);
	curl_share_setopt(self->curlsh, CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION);
}

FuRedfishBackend *
fu_redfish_backend_new(FuContext *ctx)
{
	return FU_REDFISH_BACKEND(
	    g_object_new(FU_REDFISH_TYPE_BACKEND, "name", "redfish", "context", ctx, NULL));
}
