/*
 * Copyright 2026 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define G_LOG_DOMAIN "FuLogind"

#include "config.h"

#include "fu-logind.h"

#ifdef HAVE_LOGIND
#include <unistd.h>
#endif

#ifdef HAVE_LOGIND
static GVariant *
fu_logind_call(GDBusConnection *connection,
	       const gchar *object_path,
	       const gchar *interface_name,
	       const gchar *method_name,
	       GVariant *parameters,
	       GError **error)
{
	return g_dbus_connection_call_sync(connection,
					   "org.freedesktop.login1",
					   object_path,
					   interface_name,
					   method_name,
					   parameters,
					   NULL,
					   G_DBUS_CALL_FLAGS_NONE,
					   -1,
					   NULL,
					   error);
}

static gchar *
fu_logind_get_session_property(GDBusConnection *connection,
			       const gchar *object_path,
			       const gchar *property_name,
			       GError **error)
{
	g_autoptr(GVariant) val = NULL;
	g_autoptr(GVariant) val_inner = NULL;

	val = fu_logind_call(connection,
			     object_path,
			     "org.freedesktop.DBus.Properties",
			     "Get",
			     g_variant_new("(ss)", "org.freedesktop.login1.Session", property_name),
			     error);
	if (val == NULL)
		return NULL;
	g_variant_get(val, "(v)", &val_inner);
	if (!g_variant_is_of_type(val_inner, G_VARIANT_TYPE_STRING)) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "session property %s is not a string",
			    property_name);
		return NULL;
	}
	return g_variant_dup_string(val_inner, NULL);
}

/* the caller may be using sudo, so also allow the user that owns the session */
static guint32
fu_logind_get_session_uid(GDBusConnection *connection, guint caller_pid)
{
	const gchar *object_path = NULL;
	guint32 uid = G_MAXUINT32;
	g_autoptr(GError) error_local = NULL;
	g_autoptr(GVariant) val = NULL;
	g_autoptr(GVariant) val_user = NULL;
	g_autoptr(GVariant) val_inner = NULL;

	if (caller_pid == 0)
		return G_MAXUINT32;
	val = fu_logind_call(connection,
			     "/org/freedesktop/login1",
			     "org.freedesktop.login1.Manager",
			     "GetSessionByPID",
			     g_variant_new("(u)", (guint32)caller_pid),
			     &error_local);
	if (val == NULL) {
		g_debug("caller is not in a session: %s", error_local->message);
		return G_MAXUINT32;
	}
	g_variant_get(val, "(&o)", &object_path);
	val_user = fu_logind_call(connection,
				  object_path,
				  "org.freedesktop.DBus.Properties",
				  "Get",
				  g_variant_new("(ss)", "org.freedesktop.login1.Session", "User"),
				  &error_local);
	if (val_user == NULL) {
		g_debug("failed to get session user: %s", error_local->message);
		return G_MAXUINT32;
	}
	g_variant_get(val_user, "(v)", &val_inner);
	if (g_variant_is_of_type(val_inner, G_VARIANT_TYPE("(uo)")))
		g_variant_get(val_inner, "(u&o)", &uid, NULL);
	return uid;
}

static gboolean
fu_logind_check_sessions_impl(GDBusConnection *connection,
			      guint caller_uid,
			      guint caller_pid,
			      GError **error)
{
	GVariantIter iter;
	const gchar *object_path = NULL;
	const gchar *user = NULL;
	guint32 session_uid = fu_logind_get_session_uid(connection, caller_pid);
	guint32 uid = 0;
	g_autoptr(GVariant) val = NULL;
	g_autoptr(GVariant) sessions = NULL;

	val = fu_logind_call(connection,
			     "/org/freedesktop/login1",
			     "org.freedesktop.login1.Manager",
			     "ListSessions",
			     NULL,
			     error);
	if (val == NULL)
		return FALSE;
	sessions = g_variant_get_child_value(val, 0);
	g_variant_iter_init(&iter, sessions);
	while (g_variant_iter_next(&iter, "(&su&s&s&o)", NULL, &uid, &user, NULL, &object_path)) {
		g_autofree gchar *klass = NULL;
		g_autofree gchar *state = NULL;

		/* the caller, or the user that owns the caller session */
		if (uid == caller_uid || uid == session_uid)
			continue;

		/* only sessions with a real user */
		klass = fu_logind_get_session_property(connection, object_path, "Class", error);
		if (klass == NULL)
			return FALSE;
		if (!g_str_has_prefix(klass, "user"))
			continue;
		state = fu_logind_get_session_property(connection, object_path, "State", error);
		if (state == NULL)
			return FALSE;
		if (g_strcmp0(state, "closing") == 0)
			continue;

		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_BUSY,
			    "Another user is logged in: %s",
			    user);
		return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_logind_check_inhibitors_impl(GDBusConnection *connection, GError **error)
{
	GVariantIter iter;
	const gchar *mode = NULL;
	const gchar *what = NULL;
	const gchar *who = NULL;
	const gchar *why = NULL;
	guint32 pid = 0;
	g_autoptr(GVariant) val = NULL;
	g_autoptr(GVariant) inhibitors = NULL;

	val = fu_logind_call(connection,
			     "/org/freedesktop/login1",
			     "org.freedesktop.login1.Manager",
			     "ListInhibitors",
			     NULL,
			     error);
	if (val == NULL)
		return FALSE;
	inhibitors = g_variant_get_child_value(val, 0);
	g_variant_iter_init(&iter, inhibitors);
	while (g_variant_iter_next(&iter, "(&s&s&s&suu)", &what, &who, &why, &mode, NULL, &pid)) {
		g_auto(GStrv) whats = NULL;

		/* only a block, as delay and block-weak are designed to be overridden by root */
		if (g_strcmp0(mode, "block") != 0)
			continue;

		/* our own inhibit */
		if (pid == (guint32)getpid())
			continue;

		whats = g_strsplit(what, ":", -1);
		if (!g_strv_contains((const gchar *const *)whats, "shutdown"))
			continue;
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_BUSY,
			    "Restarting is inhibited by %s: %s",
			    who,
			    why);
		return FALSE;
	}

	/* success */
	return TRUE;
}
#endif

/**
 * fu_logind_check_sessions:
 * @caller_uid: the UID of the user requesting the action
 * @caller_pid: the PID of the process requesting the action, or 0 if unknown
 * @error: (nullable): optional return location for an error
 *
 * Checks that restarting or shutting down the system does not end the session of another user.
 *
 * logind only checks this using polkit, which is not consulted for a privileged caller such as
 * the daemon.
 *
 * Returns: %TRUE if no other user is logged in
 **/
gboolean
fu_logind_check_sessions(guint caller_uid, guint caller_pid, GError **error)
{
#ifdef HAVE_LOGIND
	g_autoptr(GDBusConnection) connection = NULL;

	g_return_val_if_fail(error == NULL || *error == NULL, FALSE);

	connection = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, error);
	if (connection == NULL)
		return FALSE;
	return fu_logind_check_sessions_impl(connection, caller_uid, caller_pid, error);
#else
	g_debug("no logind support, so not checking sessions");
	return TRUE;
#endif
}

/**
 * fu_logind_check_inhibitors:
 * @error: (nullable): optional return location for an error
 *
 * Checks that nothing has asked logind to block a shutdown.
 *
 * logind does not enforce this for a privileged caller such as the daemon, and
 * fu_logind_shutdown() and fu_logind_reboot() already check this, so this is only required when
 * something other than logind is going to restart the system, e.g. a BMC.
 *
 * Returns: %TRUE if the shutdown is not inhibited
 **/
gboolean
fu_logind_check_inhibitors(GError **error)
{
#ifdef HAVE_LOGIND
	g_autoptr(GDBusConnection) connection = NULL;

	g_return_val_if_fail(error == NULL || *error == NULL, FALSE);

	connection = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, error);
	if (connection == NULL)
		return FALSE;
	return fu_logind_check_inhibitors_impl(connection, error);
#else
	g_debug("no logind support, so not checking inhibitors");
	return TRUE;
#endif
}

static gboolean
fu_logind_call_manager(const gchar *method_name, GError **error)
{
#ifdef HAVE_LOGIND
	g_autoptr(GDBusConnection) connection = NULL;
	g_autoptr(GVariant) val = NULL;

	connection = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, error);
	if (connection == NULL)
		return FALSE;

	/* root is allowed to ignore the inhibitors, so check them ourselves */
	if (!fu_logind_check_inhibitors_impl(connection, error))
		return FALSE;
	g_info("asking logind to %s", method_name);
	val = fu_logind_call(connection,
			     "/org/freedesktop/login1",
			     "org.freedesktop.login1.Manager",
			     method_name,
			     g_variant_new("(b)", FALSE),
			     error);
	return val != NULL;
#else
	g_set_error_literal(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "No way to perform the operation");
	return FALSE;
#endif
}

/**
 * fu_logind_shutdown:
 * @error: (nullable): optional return location for an error
 *
 * Asks logind to power off the system, unless something has asked logind to block a shutdown.
 *
 * Returns: %TRUE for success
 **/
gboolean
fu_logind_shutdown(GError **error)
{
	g_return_val_if_fail(error == NULL || *error == NULL, FALSE);
	return fu_logind_call_manager("PowerOff", error);
}

/**
 * fu_logind_reboot:
 * @error: (nullable): optional return location for an error
 *
 * Asks logind to restart the system, unless something has asked logind to block a shutdown.
 *
 * Returns: %TRUE for success
 **/
gboolean
fu_logind_reboot(GError **error)
{
	g_return_val_if_fail(error == NULL || *error == NULL, FALSE);
	return fu_logind_call_manager("Reboot", error);
}
