/*
 * Copyright 2022 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define G_LOG_DOMAIN "FuMain"

#include "config.h"

#ifdef HAVE_MALLOC_H
#include <malloc.h>
#endif
#ifdef HAVE_MMAN_H
#include <sys/mman.h>
#endif

#include "fu-context-private.h"
#include "fu-daemon.h"

typedef struct {
	FuEngine *engine;
	GMainLoop *loop;
	GSource *housekeeping_source;
	gboolean pending_stop;
	guint process_quit_id;
	FwupdStatus status; /* last emitted */
	guint set_status_id;
	gdouble percentage; /* last emitted */
} FuDaemonPrivate;

enum { PROP_0, PROP_STATUS, PROP_PERCENTAGE, PROP_LAST };

static void
fu_daemon_codec_iface_init(FwupdCodecInterface *iface);

G_DEFINE_TYPE_EXTENDED(FuDaemon,
		       fu_daemon,
		       G_TYPE_OBJECT,
		       0,
		       G_ADD_PRIVATE(FuDaemon)
			   G_IMPLEMENT_INTERFACE(FWUPD_TYPE_CODEC, fu_daemon_codec_iface_init))

#define GET_PRIVATE(o) (fu_daemon_get_instance_private(o))

#define FU_DAEMON_HOUSEKEEPING_DELAY 10 /* seconds */

static void
fu_daemon_set_status_internal(FuDaemon *self, FwupdStatus status)
{
	FuDaemonPrivate *priv = GET_PRIVATE(self);

	/* sanity check */
	if (priv->status == status)
		return;
	priv->status = status;
	g_object_notify(G_OBJECT(self), "status");
}

FwupdStatus
fu_daemon_get_status(FuDaemon *self)
{
	FuDaemonPrivate *priv = GET_PRIVATE(self);
	g_return_val_if_fail(FU_IS_DAEMON(self), FWUPD_STATUS_UNKNOWN);
	return priv->status;
}

typedef struct {
	FuDaemon *self;
	FwupdStatus status;
} FuDaemonSetStatusHelper;

static gboolean
fu_daemon_set_status_cb(gpointer user_data)
{
	FuDaemonSetStatusHelper *helper = (FuDaemonSetStatusHelper *)user_data;
	FuDaemon *self = FU_DAEMON(helper->self);
	FuDaemonPrivate *priv = GET_PRIVATE(self);
	priv->set_status_id = 0;
	fu_daemon_set_status_internal(self, helper->status);
	return G_SOURCE_REMOVE;
}

void
fu_daemon_set_status(FuDaemon *self, FwupdStatus status)
{
	FuDaemonPrivate *priv = GET_PRIVATE(self);
	FuDaemonSetStatusHelper *helper;

	g_return_if_fail(FU_IS_DAEMON(self));

	/* cancel anything pending */
	g_clear_handle_id(&priv->set_status_id, g_source_remove);

	/* sanity check */
	if (priv->status == status)
		return;

	/* only defer auth prompts to avoid a short-lived spinner */
	if (status != FWUPD_STATUS_WAITING_FOR_AUTH) {
		fu_daemon_set_status_internal(self, status);
		return;
	}

	/* defer waiting-for-auth updates to avoid flickering the UI */
	helper = g_new0(FuDaemonSetStatusHelper, 1);
	helper->self = self;
	helper->status = status;
	priv->set_status_id = g_timeout_add_full(G_PRIORITY_DEFAULT,
						 250, /* ms */
						 fu_daemon_set_status_cb,
						 helper,
						 g_free);
}

void
fu_daemon_set_percentage(FuDaemon *self, gdouble percentage)
{
	FuDaemonPrivate *priv = GET_PRIVATE(self);
	gboolean notify;

	g_return_if_fail(FU_IS_DAEMON(self));

	notify = fwupd_percentage_delta_notify(priv->percentage, percentage);
	priv->percentage = percentage;
	if (notify)
		g_object_notify(G_OBJECT(self), "percentage");
}

gdouble
fu_daemon_get_percentage(FuDaemon *self)
{
	FuDaemonPrivate *priv = GET_PRIVATE(self);
	g_return_val_if_fail(FU_IS_DAEMON(self), -1.f);
	return priv->percentage;
}

FuEngine *
fu_daemon_get_engine(FuDaemon *self)
{
	FuDaemonPrivate *priv = GET_PRIVATE(self);
	g_return_val_if_fail(FU_IS_DAEMON(self), NULL);
	return priv->engine;
}

gboolean
fu_daemon_get_pending_stop(FuDaemon *self)
{
	FuDaemonPrivate *priv = GET_PRIVATE(self);
	g_return_val_if_fail(FU_IS_DAEMON(self), FALSE);
	return priv->pending_stop;
}

static gboolean
fu_daemon_schedule_housekeeping_cb(gpointer user_data)
{
	FuDaemon *self = FU_DAEMON(user_data);
	FuDaemonPrivate *priv = GET_PRIVATE(self);
	FuContext *ctx = fu_engine_get_context(priv->engine);

#ifdef HAVE_MALLOC_TRIM
	/* drop heap except one page */
	malloc_trim(0);
#endif

	/* anything that listens to the context can perform actions now */
	fu_context_housekeeping(ctx);

	/* success */
	g_clear_pointer(&priv->housekeeping_source, g_source_unref);
	return G_SOURCE_REMOVE;
}

void
fu_daemon_schedule_housekeeping(FuDaemon *self)
{
	FuDaemonPrivate *priv = GET_PRIVATE(self);
	FuEngine *engine = fu_daemon_get_engine(self);
	FuContext *ctx = fu_engine_get_context(engine);
	guint delay = FU_DAEMON_HOUSEKEEPING_DELAY;
	if (fu_context_has_flag(ctx, FU_CONTEXT_FLAG_UPDATE_IN_PROGRESS))
		return;
	if (priv->housekeeping_source != NULL) {
		g_source_destroy(priv->housekeeping_source);
		g_source_unref(priv->housekeeping_source);
	}
	if (g_getenv("CI") != NULL)
		delay = 1;
	priv->housekeeping_source =
	    fu_context_add_timeout_seconds(ctx, delay, fu_daemon_schedule_housekeeping_cb, self);
}

static void
fu_daemon_schedule_process_quit_cb(gpointer user_data)
{
	FuDaemon *self = FU_DAEMON(user_data);
	FuDaemonPrivate *priv = GET_PRIVATE(self);
	g_autoptr(GError) error = NULL;

	g_info("daemon asked to quit, shutting down");
	priv->process_quit_id = 0;

	if (!fu_daemon_stop(self, &error))
		g_warning("failed to stop daemon, will wait: %s\n", error->message);
}

gboolean
fu_daemon_schedule_process_quit(FuDaemon *self, GError **error)
{
	FuDaemonPrivate *priv = GET_PRIVATE(self);
	FuContext *ctx = fu_engine_get_context(priv->engine);

	/* busy? */
	if (fu_context_has_flag(ctx, FU_CONTEXT_FLAG_UPDATE_IN_PROGRESS)) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_BUSY,
				    "asked to quit during a firmware update, ignoring");
		return FALSE;
	}

	/* allow the daemon to respond to the request, then quit */
	if (priv->process_quit_id != 0)
		g_source_remove(priv->process_quit_id);
	priv->process_quit_id = g_idle_add_once(fu_daemon_schedule_process_quit_cb, self);
	return TRUE;
}

static gboolean
fu_daemon_check_syscall_filtering(GError **error)
{
#ifdef HAVE_MMAN_H
	if (g_getenv("FWUPD_SYSCALL_FILTER") != NULL) {
		const gsize bufsz = 10;
		g_autofree guint8 *buf = g_malloc0(bufsz);
		if (mlock(buf, bufsz) == 0) {
			g_set_error_literal(error,
					    FWUPD_ERROR,
					    FWUPD_ERROR_BROKEN_SYSTEM,
					    "syscall filtering is configured but not working");
			munlock(buf, bufsz);
			return FALSE;
		}
		g_debug("syscall filtering is working");
	}
#endif
	/* success */
	return TRUE;
}

gboolean
fu_daemon_setup(FuDaemon *self, GError **error)
{
	FuDaemonClass *klass = FU_DAEMON_GET_CLASS(self);
	FuEngine *engine = fu_daemon_get_engine(self);
	FuContext *ctx = fu_engine_get_context(engine);
	guint timer_max_ms;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GTimer) timer = g_timer_new();

	g_return_val_if_fail(FU_IS_DAEMON(self), FALSE);
	g_return_val_if_fail(FU_IS_ENGINE(engine), FALSE);
	g_return_val_if_fail(error == NULL || *error == NULL, FALSE);

	/* check that the process manager is preventing access to dangerous system calls */
	if (!fu_daemon_check_syscall_filtering(error))
		return FALSE;

	/* proxy on */
	if (!klass->setup(self, progress, error))
		return FALSE;

	/* how did we do */
	timer_max_ms = fu_context_get_config_u64(ctx, "IdleInhibitStartupThreshold");
	if (timer_max_ms > 0) {
		guint timer_ms = g_timer_elapsed(timer, NULL) * 1000.f;
		if (timer_ms > timer_max_ms) {
			g_autofree gchar *reason =
			    g_strdup_printf("daemon-startup-%ums-max-%ums", timer_ms, timer_max_ms);
			fu_engine_idle_inhibit(engine, FU_IDLE_INHIBIT_TIMEOUT, reason);
		}
	}

	/* a good place to do the traceback */
	if (fu_progress_get_profile(progress)) {
		g_autofree gchar *str = fu_progress_traceback(progress);
		if (str != NULL)
			g_print("\n%s\n", str);
	}

	/* success */
	return TRUE;
}

gboolean
fu_daemon_start(FuDaemon *self, GError **error)
{
	FuDaemonClass *klass = FU_DAEMON_GET_CLASS(self);
	FuDaemonPrivate *priv = GET_PRIVATE(self);

	g_return_val_if_fail(FU_IS_DAEMON(self), FALSE);
	g_return_val_if_fail(error == NULL || *error == NULL, FALSE);

	/* super useful for debugging */
	if (g_log_get_debug_enabled()) {
		g_autofree gchar *str =
		    fwupd_codec_to_json_string(FWUPD_CODEC(self), FWUPD_CODEC_FLAG_NONE, NULL);
		if (str != NULL)
			g_debug("%s", str);
	}

	/* optional */
	if (klass->start != NULL && !klass->start(self, error))
		return FALSE;

	fu_daemon_schedule_housekeeping(self);
	g_main_loop_run(priv->loop);
	return TRUE;
}

gboolean
fu_daemon_stop(FuDaemon *self, GError **error)
{
	FuDaemonClass *klass = FU_DAEMON_GET_CLASS(self);
	FuDaemonPrivate *priv = GET_PRIVATE(self);

	g_return_val_if_fail(FU_IS_DAEMON(self), FALSE);
	g_return_val_if_fail(error == NULL || *error == NULL, FALSE);

	if (fu_context_has_flag(fu_engine_get_context(priv->engine),
				FU_CONTEXT_FLAG_UPDATE_IN_PROGRESS)) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INTERNAL,
				    "in a firmware update, ignoring");
		priv->pending_stop = TRUE;
		return FALSE;
	}

	/* optional */
	if (klass->stop != NULL && !klass->stop(self, error))
		return FALSE;
	g_main_loop_quit(priv->loop);
	return TRUE;
}

FuInputStream *
fu_daemon_input_stream_from_filename_hint(FuDaemon *self, const gchar *filename, GError **error)
{
	FuDaemonPrivate *priv = GET_PRIVATE(self);
	g_autofree gchar *filename_abs = NULL;
	g_autoptr(GFile) file = NULL;
	g_autoptr(GPtrArray) remotes = NULL;

	g_return_val_if_fail(FU_IS_DAEMON(self), NULL);
	g_return_val_if_fail(filename != NULL, NULL);
	g_return_val_if_fail(error == NULL || *error == NULL, NULL);

	/* sanity check -- GFile canonicalizes the path for free */
	file = g_file_new_for_path(filename);
	filename_abs = g_file_get_path(file);
	if (g_file_test(filename_abs, G_FILE_TEST_IS_SYMLINK)) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "cannot lazy read from symlink");
		return NULL;
	}

	/* find the local remote where the filename matches load the file prefix */
	remotes = fu_engine_get_remotes(priv->engine, error);
	if (remotes == NULL)
		return NULL;
	for (guint i = 0; i < remotes->len; i++) {
		FwupdRemote *remote = g_ptr_array_index(remotes, i);
		g_autoptr(GFile) file_cache = NULL;

		if (!fwupd_remote_has_flag(remote, FWUPD_REMOTE_FLAG_ENABLED))
			continue;
		if (fwupd_remote_get_kind(remote) != FWUPD_REMOTE_KIND_DIRECTORY)
			continue;
		g_debug("checking filename hint against %s",
			fwupd_remote_get_filename_cache(remote));
		file_cache = g_file_new_for_path(fwupd_remote_get_filename_cache(remote));
		if (!g_file_has_prefix(file, file_cache))
			continue;
		g_debug("load from %s as AllowFilenameHintForLocal enabled", filename_abs);
		return FWUPD_INPUT_STREAM(fwupd_file_input_stream_new(filename_abs, error));
	}

	/* not found */
	g_set_error(error,
		    FWUPD_ERROR,
		    FWUPD_ERROR_NOT_FOUND,
		    "did not find %s in any enabled local remote",
		    filename);
	return NULL;
}

#ifdef HAVE_GIO_UNIX
/**
 * fu_daemon_input_stream_from_unix_fd: (skip)
 * @self: a #FuDaemon
 * @fd: a UNIX file descriptor sent by the client, which is always closed
 * @error: (nullable): optional return location for an error
 *
 * Creates a stream that the client cannot modify. A file descriptor that is not sealed is copied,
 * up to the value of `ArchiveSizeMax`.
 *
 * Returns: (transfer full): a #FuInputStream, or %NULL on error
 **/
FuInputStream *
fu_daemon_input_stream_from_unix_fd(FuDaemon *self, gint fd, GError **error)
{
	FuDaemonPrivate *priv = GET_PRIVATE(self);
	FuContext *ctx = fu_engine_get_context(priv->engine);
	gsize size_max;
	g_autofree gchar *size_max_str = NULL;
	g_autoptr(FwupdUnixInputStream) stream = NULL;
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GError) error_local = NULL;

	g_return_val_if_fail(FU_IS_DAEMON(self), NULL);
	g_return_val_if_fail(error == NULL || *error == NULL, NULL);

	/* get details about the file (will close the fd when done) */
	stream = fwupd_unix_input_stream_new(fd, TRUE, error);
	if (stream == NULL)
		return NULL;
	if (fwupd_unix_input_stream_require_seal(stream, &error_local))
		return FWUPD_INPUT_STREAM(g_steal_pointer(&stream));
	g_debug("fd not sealed, falling back to copy: %s", error_local->message);

	/* the client might not be authenticated yet, and can still append to the file */
	size_max = MIN(fu_context_get_config_u64(ctx, "ArchiveSizeMax"), G_MAXUINT32 - 1);
	if (size_max == 0)
		size_max = G_MAXUINT32 - 1;
	blob = fu_input_stream_read_bytes(FWUPD_INPUT_STREAM(stream), 0, size_max + 1, NULL, error);
	if (blob == NULL)
		return NULL;
	if (g_bytes_get_size(blob) > size_max) {
		size_max_str = g_format_size(size_max);
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_FILE,
			    "file is too large (limit %s)",
			    size_max_str);
		return NULL;
	}

	/* success */
	return FWUPD_INPUT_STREAM(fwupd_memory_input_stream_new_from_bytes(blob));
}
#endif

static void
fu_daemon_add_json(FwupdCodec *codec, FwupdJsonObject *json_obj, FwupdCodecFlags flags)
{
	FuDaemon *self = FU_DAEMON(codec);
	FuDaemonPrivate *priv = GET_PRIVATE(self);
	FuContext *ctx = fu_engine_get_context(priv->engine);
	fwupd_json_object_add_string(json_obj, "Version", PACKAGE_VERSION);
	fwupd_json_object_add_string(json_obj, "Status", fwupd_status_to_string(priv->status));
	fwupd_json_object_add_integer(json_obj, "Percentage", (gint64)priv->percentage);
	fwupd_json_object_add_boolean(json_obj,
				      "UpdateInProgress",
				      fu_context_has_flag(ctx, FU_CONTEXT_FLAG_UPDATE_IN_PROGRESS));
	fwupd_json_object_add_boolean(json_obj, "PendingStop", priv->pending_stop);
	fwupd_codec_to_json(FWUPD_CODEC(priv->engine), json_obj, flags);
}

static void
fu_daemon_codec_iface_init(FwupdCodecInterface *iface)
{
	iface->add_json = fu_daemon_add_json;
}

static void
fu_daemon_get_property(GObject *object, guint prop_id, GValue *value, GParamSpec *pspec)
{
	FuDaemon *self = FU_DAEMON(object);
	FuDaemonPrivate *priv = GET_PRIVATE(self);
	switch (prop_id) {
	case PROP_STATUS:
		g_value_set_uint(value, priv->status);
		break;
	case PROP_PERCENTAGE:
		g_value_set_double(value, priv->percentage);
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID(object, prop_id, pspec);
		break;
	}
}

static void
fu_daemon_set_property(GObject *object, guint prop_id, const GValue *value, GParamSpec *pspec)
{
	switch (prop_id) {
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID(object, prop_id, pspec);
		break;
	}
}

static void
fu_daemon_init(FuDaemon *self)
{
	FuDaemonPrivate *priv = GET_PRIVATE(self);
	g_autoptr(FuContext) ctx = fu_context_new();
	priv->engine = fu_engine_new(ctx);
	priv->loop = g_main_loop_new(fu_context_get_main_context(ctx), FALSE);
	priv->status = FWUPD_STATUS_IDLE;
}

static void
fu_daemon_finalize(GObject *obj)
{
	FuDaemon *self = FU_DAEMON(obj);
	FuDaemonPrivate *priv = GET_PRIVATE(self);

	if (priv->loop != NULL)
		g_main_loop_unref(priv->loop);
	if (priv->housekeeping_source != NULL) {
		g_source_destroy(priv->housekeeping_source);
		g_source_unref(priv->housekeeping_source);
	}
	if (priv->process_quit_id != 0)
		g_source_remove(priv->process_quit_id);
	if (priv->set_status_id != 0)
		g_source_remove(priv->set_status_id);
	if (priv->engine != NULL)
		g_object_unref(priv->engine);

	G_OBJECT_CLASS(fu_daemon_parent_class)->finalize(obj);
}

static void
fu_daemon_class_init(FuDaemonClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS(klass);
	GParamSpec *pspec;

	object_class->finalize = fu_daemon_finalize;
	object_class->get_property = fu_daemon_get_property;
	object_class->set_property = fu_daemon_set_property;

	pspec = g_param_spec_uint("status",
				  NULL,
				  NULL,
				  FWUPD_STATUS_UNKNOWN,
				  FWUPD_STATUS_LAST,
				  FWUPD_STATUS_UNKNOWN,
				  G_PARAM_READABLE | G_PARAM_STATIC_NAME);
	g_object_class_install_property(object_class, PROP_STATUS, pspec);

	pspec = g_param_spec_double("percentage",
				    NULL,
				    NULL,
				    0.0,
				    100.0,
				    0.0,
				    G_PARAM_READABLE | G_PARAM_STATIC_NAME);
	g_object_class_install_property(object_class, PROP_PERCENTAGE, pspec);
}
