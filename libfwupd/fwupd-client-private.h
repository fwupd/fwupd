/*
 * Copyright 2016 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include "fwupd-client.h"
#include "fwupd-input-stream-private.h"
#include "fwupd-unix-input-stream.h"

G_BEGIN_DECLS

/* allow overrides for synchronous clients that are not using DBus */
struct FwupdClientSyncImpl {
	gboolean (*activate)(FwupdClient *self,
			     const gchar *device_id,
			     gpointer user_data,
			     GCancellable *cancellable,
			     GError **error);
	gboolean (*clean_remote)(FwupdClient *self,
				 const gchar *remote_id,
				 gpointer user_data,
				 GCancellable *cancellable,
				 GError **error);
	gboolean (*clear_results)(FwupdClient *self,
				  const gchar *device_id,
				  gpointer user_data,
				  GCancellable *cancellable,
				  GError **error);
	gboolean (*connect)(FwupdClient *self,
			    gpointer user_data,
			    GCancellable *cancellable,
			    GError **error);
	gboolean (*emulation_load)(FwupdClient *self,
				   const gchar *filename,
				   gpointer user_data,
				   GCancellable *cancellable,
				   GError **error);
	gboolean (*emulation_save)(FwupdClient *self,
				   const gchar *filename,
				   gpointer user_data,
				   GCancellable *cancellable,
				   GError **error);
	GPtrArray *(*get_bios_settings)(FwupdClient *self,
					gpointer user_data,
					GCancellable *cancellable,
					GError **error);
	GPtrArray *(*get_details)(FwupdClient *self,
				  FwupdInputStream *stream,
				  gpointer user_data,
				  GCancellable *cancellable,
				  GError **error);
	GPtrArray *(*get_devices)(FwupdClient *self,
				  gpointer user_data,
				  GCancellable *cancellable,
				  GError **error);
	GPtrArray *(*get_devices_by_guid)(FwupdClient *self,
					  const gchar *guid,
					  gpointer user_data,
					  GCancellable *cancellable,
					  GError **error);
	FwupdDevice *(*get_device_by_id)(FwupdClient *self,
					 const gchar *device_id,
					 gpointer user_data,
					 GCancellable *cancellable,
					 GError **error);
	GPtrArray *(*get_downgrades)(FwupdClient *self,
				     const gchar *device_id,
				     gpointer user_data,
				     GCancellable *cancellable,
				     GError **error);
	GPtrArray *(*get_history)(FwupdClient *self,
				  gpointer user_data,
				  GCancellable *cancellable,
				  GError **error);
	GPtrArray *(*get_host_security_attrs)(FwupdClient *self,
					      gpointer user_data,
					      GCancellable *cancellable,
					      GError **error);
	GVariant *(*get_host_security_report)(FwupdClient *self,
					      guint schema,
					      gpointer user_data,
					      GCancellable *cancellable,
					      GError **error);
	GPtrArray *(*get_host_security_events)(FwupdClient *self,
					       guint limit,
					       gpointer user_data,
					       GCancellable *cancellable,
					       GError **error);
	GPtrArray *(*get_releases)(FwupdClient *self,
				   const gchar *device_id,
				   gpointer user_data,
				   GCancellable *cancellable,
				   GError **error);
	FwupdDevice *(*get_results)(FwupdClient *self,
				    const gchar *device_id,
				    gpointer user_data,
				    GCancellable *cancellable,
				    GError **error);
	GPtrArray *(*get_upgrades)(FwupdClient *self,
				   const gchar *device_id,
				   gpointer user_data,
				   GCancellable *cancellable,
				   GError **error);
	GPtrArray *(*get_plugins)(FwupdClient *self,
				  gpointer user_data,
				  GCancellable *cancellable,
				  GError **error);
	GPtrArray *(*get_protocols)(FwupdClient *self,
				    gpointer user_data,
				    GCancellable *cancellable,
				    GError **error);
	GPtrArray *(*get_remotes)(FwupdClient *self,
				  gpointer user_data,
				  GCancellable *cancellable,
				  GError **error);
	GHashTable *(*get_report_metadata)(FwupdClient *self,
					   gpointer user_data,
					   GCancellable *cancellable,
					   GError **error);
	FwupdRemote *(*get_remote_by_id)(FwupdClient *self,
					 const gchar *remote_id,
					 gpointer user_data,
					 GCancellable *cancellable,
					 GError **error);
	gchar *(*inhibit)(FwupdClient *self,
			  const gchar *reason,
			  gpointer user_data,
			  GCancellable *cancellable,
			  GError **error);
	gboolean (*install)(FwupdClient *self,
			    const gchar *device_id,
			    FwupdInputStream *stream,
			    const gchar *filename_hint,
			    FwupdInstallFlags install_flags,
			    gpointer user_data,
			    GCancellable *cancellable,
			    GError **error);
	gboolean (*write_blob)(FwupdClient *self,
			       const gchar *device_id,
			       FwupdInputStream *stream,
			       const gchar *filename_hint,
			       const gchar *version,
			       gpointer user_data,
			       GCancellable *cancellable,
			       GError **error);
	gboolean (*install_release)(FwupdClient *self,
				    FwupdDevice *device,
				    FwupdRelease *release,
				    FwupdInstallFlags install_flags,
				    FwupdClientDownloadFlags download_flags,
				    gpointer user_data,
				    GCancellable *cancellable,
				    GError **error);
	gboolean (*modify_bios_setting)(FwupdClient *self,
					GHashTable *settings,
					gpointer user_data,
					GCancellable *cancellable,
					GError **error);
	gboolean (*modify_config)(FwupdClient *self,
				  const gchar *section,
				  const gchar *key,
				  const gchar *value,
				  gpointer user_data,
				  GCancellable *cancellable,
				  GError **error);
	gboolean (*modify_device)(FwupdClient *self,
				  const gchar *device_id,
				  const gchar *key,
				  const gchar *value,
				  gpointer user_data,
				  GCancellable *cancellable,
				  GError **error);
	gboolean (*modify_remote)(FwupdClient *self,
				  const gchar *remote_id,
				  const gchar *key,
				  const gchar *value,
				  gpointer user_data,
				  GCancellable *cancellable,
				  GError **error);
	gboolean (*quit)(FwupdClient *self,
			 gpointer user_data,
			 GCancellable *cancellable,
			 GError **error);
	gboolean (*reboot)(FwupdClient *self,
			   gpointer user_data,
			   GCancellable *cancellable,
			   GError **error);
	gboolean (*reset_config)(FwupdClient *self,
				 const gchar *section,
				 gpointer user_data,
				 GCancellable *cancellable,
				 GError **error);
	GPtrArray *(*search)(FwupdClient *self,
			     const gchar *token,
			     gpointer user_data,
			     GCancellable *cancellable,
			     GError **error);
	gchar *(*self_sign)(FwupdClient *self,
			    const gchar *value,
			    FwupdSelfSignFlags flags,
			    gpointer user_data,
			    GCancellable *cancellable,
			    GError **error);
	gboolean (*set_feature_flags)(FwupdClient *self,
				      FwupdFeatureFlags feature_flags,
				      gpointer user_data,
				      GCancellable *cancellable,
				      GError **error);
	gboolean (*uninhibit)(FwupdClient *self,
			      const gchar *inhibit_id,
			      gpointer user_data,
			      GCancellable *cancellable,
			      GError **error);
	gboolean (*unlock)(FwupdClient *self,
			   const gchar *device_id,
			   gpointer user_data,
			   GCancellable *cancellable,
			   GError **error);
	gboolean (*update_metadata)(FwupdClient *self,
				    const gchar *remote_id,
				    FwupdInputStream *stream,
				    FwupdInputStream *stream_sig,
				    gpointer user_data,
				    GCancellable *cancellable,
				    GError **error);
	gboolean (*verify)(FwupdClient *self,
			   const gchar *device_id,
			   gpointer user_data,
			   GCancellable *cancellable,
			   GError **error);
	gboolean (*verify_update)(FwupdClient *self,
				  const gchar *device_id,
				  gpointer user_data,
				  GCancellable *cancellable,
				  GError **error);
};

const FwupdClientSyncImpl *
fwupd_client_get_sync_impl(FwupdClient *self, gpointer *impl_userdata) G_GNUC_NON_NULL(1);

void
fwupd_client_get_details_stream_async(FwupdClient *self,
				      FwupdUnixInputStream *ustream,
				      GCancellable *cancellable,
				      GAsyncReadyCallback callback,
				      gpointer callback_data) G_GNUC_NON_NULL(1, 2);
void
fwupd_client_install_stream_async(FwupdClient *self,
				  const gchar *device_id,
				  FwupdUnixInputStream *ustream,
				  const gchar *filename_hint,
				  FwupdInstallFlags install_flags,
				  GCancellable *cancellable,
				  GAsyncReadyCallback callback,
				  gpointer callback_data) G_GNUC_NON_NULL(1, 2, 3);
void
fwupd_client_write_blob_stream_async(FwupdClient *self,
				     const gchar *device_id,
				     FwupdUnixInputStream *ustream,
				     const gchar *filename_hint,
				     const gchar *version,
				     GCancellable *cancellable,
				     GAsyncReadyCallback callback,
				     gpointer callback_data) G_GNUC_NON_NULL(1, 2, 3);
void
fwupd_client_update_metadata_stream_async(FwupdClient *self,
					  const gchar *remote_id,
					  FwupdUnixInputStream *ustream,
					  FwupdUnixInputStream *ustream_sig,
					  GCancellable *cancellable,
					  GAsyncReadyCallback callback,
					  gpointer callback_data) G_GNUC_NON_NULL(1, 2, 3, 4);

G_END_DECLS
