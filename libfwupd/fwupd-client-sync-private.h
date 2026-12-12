/*
 * Copyright 2026 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include "fwupd-client-sync.h"

G_BEGIN_DECLS

gboolean
fwupd_client_sync_impl_activate(FwupdClient *self,
				const gchar *device_id,
				gpointer user_data,
				GCancellable *cancellable,
				GError **error);
gboolean
fwupd_client_sync_impl_clean_remote(FwupdClient *self,
				    const gchar *remote_id,
				    gpointer user_data,
				    GCancellable *cancellable,
				    GError **error);
gboolean
fwupd_client_sync_impl_clear_results(FwupdClient *self,
				     const gchar *device_id,
				     gpointer user_data,
				     GCancellable *cancellable,
				     GError **error);
gboolean
fwupd_client_sync_impl_connect(FwupdClient *self,
			       gpointer user_data,
			       GCancellable *cancellable,
			       GError **error);
gboolean
fwupd_client_sync_impl_emulation_load(FwupdClient *self,
				      const gchar *filename,
				      gpointer user_data,
				      GCancellable *cancellable,
				      GError **error);
gboolean
fwupd_client_sync_impl_emulation_save(FwupdClient *self,
				      const gchar *filename,
				      gpointer user_data,
				      GCancellable *cancellable,
				      GError **error);
GPtrArray *
fwupd_client_sync_impl_get_bios_settings(FwupdClient *self,
					 gpointer user_data,
					 GCancellable *cancellable,
					 GError **error);
GPtrArray *
fwupd_client_sync_impl_get_details(FwupdClient *self,
				   FwupdInputStream *stream,
				   gpointer user_data,
				   GCancellable *cancellable,
				   GError **error);
GPtrArray *
fwupd_client_sync_impl_get_devices(FwupdClient *self,
				   gpointer user_data,
				   GCancellable *cancellable,
				   GError **error);
FwupdDevice *
fwupd_client_sync_impl_get_device_by_id(FwupdClient *self,
					const gchar *device_id,
					gpointer user_data,
					GCancellable *cancellable,
					GError **error);
GPtrArray *
fwupd_client_sync_impl_get_devices_by_guid(FwupdClient *self,
					   const gchar *guid,
					   gpointer user_data,
					   GCancellable *cancellable,
					   GError **error);
GPtrArray *
fwupd_client_sync_impl_get_downgrades(FwupdClient *self,
				      const gchar *device_id,
				      gpointer user_data,
				      GCancellable *cancellable,
				      GError **error);
GPtrArray *
fwupd_client_sync_impl_get_plugins(FwupdClient *self,
				   gpointer user_data,
				   GCancellable *cancellable,
				   GError **error);
GPtrArray *
fwupd_client_sync_impl_get_protocols(FwupdClient *self,
				     gpointer user_data,
				     GCancellable *cancellable,
				     GError **error);
GPtrArray *
fwupd_client_sync_impl_get_history(FwupdClient *self,
				   gpointer user_data,
				   GCancellable *cancellable,
				   GError **error);
GPtrArray *
fwupd_client_sync_impl_get_host_security_attrs(FwupdClient *self,
					       gpointer user_data,
					       GCancellable *cancellable,
					       GError **error);
GVariant *
fwupd_client_sync_impl_get_host_security_report(FwupdClient *self,
						guint schema,
						gpointer user_data,
						GCancellable *cancellable,
						GError **error);
GPtrArray *
fwupd_client_sync_impl_get_host_security_events(FwupdClient *self,
						guint limit,
						gpointer user_data,
						GCancellable *cancellable,
						GError **error);
GPtrArray *
fwupd_client_sync_impl_get_releases(FwupdClient *self,
				    const gchar *device_id,
				    gpointer user_data,
				    GCancellable *cancellable,
				    GError **error);
FwupdDevice *
fwupd_client_sync_impl_get_results(FwupdClient *self,
				   const gchar *device_id,
				   gpointer user_data,
				   GCancellable *cancellable,
				   GError **error);
GPtrArray *
fwupd_client_sync_impl_get_upgrades(FwupdClient *self,
				    const gchar *device_id,
				    gpointer user_data,
				    GCancellable *cancellable,
				    GError **error);
GPtrArray *
fwupd_client_sync_impl_get_remotes(FwupdClient *self,
				   gpointer user_data,
				   GCancellable *cancellable,
				   GError **error);
FwupdRemote *
fwupd_client_sync_impl_get_remote_by_id(FwupdClient *self,
					const gchar *remote_id,
					gpointer user_data,
					GCancellable *cancellable,
					GError **error);
GHashTable *
fwupd_client_sync_impl_get_report_metadata(FwupdClient *self,
					   gpointer user_data,
					   GCancellable *cancellable,
					   GError **error);
gchar *
fwupd_client_sync_impl_inhibit(FwupdClient *self,
			       const gchar *reason,
			       gpointer user_data,
			       GCancellable *cancellable,
			       GError **error);
gboolean
fwupd_client_sync_impl_install(FwupdClient *self,
			       const gchar *device_id,
			       FwupdInputStream *stream,
			       const gchar *filename_hint,
			       FwupdInstallFlags install_flags,
			       gpointer user_data,
			       GCancellable *cancellable,
			       GError **error);
gboolean
fwupd_client_sync_impl_write_blob(FwupdClient *self,
				  const gchar *device_id,
				  FwupdInputStream *stream,
				  const gchar *filename_hint,
				  const gchar *version,
				  gpointer user_data,
				  GCancellable *cancellable,
				  GError **error);
gboolean
fwupd_client_sync_impl_install_release(FwupdClient *self,
				       FwupdDevice *device,
				       FwupdRelease *release,
				       FwupdInstallFlags install_flags,
				       FwupdClientDownloadFlags download_flags,
				       gpointer user_data,
				       GCancellable *cancellable,
				       GError **error);
gboolean
fwupd_client_sync_impl_modify_bios_setting(FwupdClient *self,
					   GHashTable *settings,
					   gpointer user_data,
					   GCancellable *cancellable,
					   GError **error);
gboolean
fwupd_client_sync_impl_modify_config(FwupdClient *self,
				     const gchar *section,
				     const gchar *key,
				     const gchar *value,
				     gpointer user_data,
				     GCancellable *cancellable,
				     GError **error);
gboolean
fwupd_client_sync_impl_modify_device(FwupdClient *self,
				     const gchar *device_id,
				     const gchar *key,
				     const gchar *value,
				     gpointer user_data,
				     GCancellable *cancellable,
				     GError **error);
gboolean
fwupd_client_sync_impl_modify_remote(FwupdClient *self,
				     const gchar *remote_id,
				     const gchar *key,
				     const gchar *value,
				     gpointer user_data,
				     GCancellable *cancellable,
				     GError **error);
gboolean
fwupd_client_sync_impl_quit(FwupdClient *self,
			    gpointer user_data,
			    GCancellable *cancellable,
			    GError **error);
gboolean
fwupd_client_sync_impl_reboot(FwupdClient *self,
			      gpointer user_data,
			      GCancellable *cancellable,
			      GError **error);
gboolean
fwupd_client_sync_impl_reset_config(FwupdClient *self,
				    const gchar *section,
				    gpointer user_data,
				    GCancellable *cancellable,
				    GError **error);
GPtrArray *
fwupd_client_sync_impl_search(FwupdClient *self,
			      const gchar *token,
			      gpointer user_data,
			      GCancellable *cancellable,
			      GError **error);
gboolean
fwupd_client_sync_impl_set_feature_flags(FwupdClient *self,
					 FwupdFeatureFlags feature_flags,
					 gpointer user_data,
					 GCancellable *cancellable,
					 GError **error);
gboolean
fwupd_client_sync_impl_uninhibit(FwupdClient *self,
				 const gchar *inhibit_id,
				 gpointer user_data,
				 GCancellable *cancellable,
				 GError **error);
gboolean
fwupd_client_sync_impl_unlock(FwupdClient *self,
			      const gchar *device_id,
			      gpointer user_data,
			      GCancellable *cancellable,
			      GError **error);
gboolean
fwupd_client_sync_impl_update_metadata(FwupdClient *self,
				       const gchar *remote_id,
				       FwupdInputStream *stream,
				       FwupdInputStream *stream_sig,
				       gpointer user_data,
				       GCancellable *cancellable,
				       GError **error);
gboolean
fwupd_client_sync_impl_verify(FwupdClient *self,
			      const gchar *device_id,
			      gpointer user_data,
			      GCancellable *cancellable,
			      GError **error);
gboolean
fwupd_client_sync_impl_verify_update(FwupdClient *self,
				     const gchar *device_id,
				     gpointer user_data,
				     GCancellable *cancellable,
				     GError **error);

G_END_DECLS
