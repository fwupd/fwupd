/*
 * Copyright 2015 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#define G_LOG_DOMAIN "FuMain"

#include "config.h"

#include <fwupdplugin.h>

#include <errno.h>
#include <glib/gi18n.h>
#include <locale.h>
#include <stdlib.h>
#include <unistd.h>

#include "fu-cli-common.h"
#include "fu-dbus-cli.h"
#include "fu-debug.h"
#include "fu-polkit-agent.h"

struct _FuDbusCli {
	FuCli parent_instance;
};

G_DEFINE_TYPE(FuDbusCli, fu_dbus_cli, FU_TYPE_CLI)

static gboolean
fu_dbus_cli_check_polkit_actions(GError **error)
{
#ifdef POLKIT_ACTIONDIR
	g_autofree gchar *filename = NULL;

	if (g_getenv("FWUPD_POLKIT_NOCHECK") != NULL)
		return TRUE;

	filename = g_build_filename(POLKIT_ACTIONDIR, "org.freedesktop.fwupd.policy", NULL);
	if (!g_file_test(filename, G_FILE_TEST_IS_REGULAR)) {
		g_set_error_literal(
		    error,
		    FWUPD_ERROR,
		    FWUPD_ERROR_AUTH_FAILED,
		    "PolicyKit files are missing, see "
		    "https://github.com/fwupd/fwupd/wiki/PolicyKit-files-are-missing");
		return FALSE;
	}
#endif

	return TRUE;
}

static void
fu_dbus_cli_init(FuDbusCli *self)
{
	fu_cli_add_arg_flag(FU_CLI(self), FU_CLI_ARG_FLAG_USES_DAEMON);
}

static void
fu_dbus_cli_class_init(FuDbusCliClass *klass)
{
}

static gboolean
fu_dbus_cli_launch_tui(const gchar *argv0, GError **error)
{
#ifdef _WIN32
	g_set_error_literal(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "fwupdtui is not supported on Windows");
	return FALSE;
#else
	g_autofree gchar *argv0_path = NULL;
	g_autofree gchar *tui_path = NULL;
	g_autoptr(FuPathStore) pstore = fu_path_store_new();
	gchar *tui_argv[] = {NULL, NULL};

	/* only launch the interactive TUI when attached to a terminal */
	if (isatty(STDIN_FILENO) == 0 || isatty(STDOUT_FILENO) == 0) {
		g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED, "not a TTY");
		return FALSE;
	}

	fu_path_store_load_from_env(pstore);

	/* prefer fwupdtui installed alongside this fwupdmgr binary (e.g. snap or venv) */
	if (argv0 != NULL && argv0[0] != '\0') {
		if (strchr(argv0, G_DIR_SEPARATOR) != NULL)
			argv0_path = g_strdup(argv0);
		else
			argv0_path = fu_path_store_find_program(pstore, argv0, NULL);
	}
	if (argv0_path != NULL) {
		g_autofree gchar *dirname = g_path_get_dirname(argv0_path);
		g_autofree gchar *candidate = g_build_filename(dirname, "fwupdtui", NULL);
		if (g_file_test(candidate, G_FILE_TEST_IS_REGULAR) &&
		    g_file_test(candidate, G_FILE_TEST_IS_EXECUTABLE))
			tui_path = g_steal_pointer(&candidate);
	}

	/* try the configured bindir */
	if (tui_path == NULL) {
		g_autofree gchar *candidate = g_build_filename(FWUPD_BINDIR, "fwupdtui", NULL);
		if (g_file_test(candidate, G_FILE_TEST_IS_REGULAR) &&
		    g_file_test(candidate, G_FILE_TEST_IS_EXECUTABLE))
			tui_path = g_steal_pointer(&candidate);
	}

	/* fall back to PATH */
	if (tui_path == NULL) {
		tui_path = fu_path_store_find_program(pstore, "fwupdtui", error);
		if (tui_path == NULL)
			return FALSE;
	}

	tui_argv[0] = tui_path;
	if (execv(tui_path, tui_argv) != 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "failed to exec %s: %s",
			    tui_path,
			    fwupd_strerror(errno));
		return FALSE;
	}

	return TRUE;
#endif
}

int
main(int argc, char *argv[])
{
	g_autoptr(FuDbusCli) self = NULL;
	g_autoptr(GOptionContext) option_context = NULL;
	g_autofree gchar *cmd_descriptions = NULL;
	g_autoptr(GError) error = NULL;
#ifdef HAVE_POLKIT
	g_autoptr(FuPolkitAgent) polkit_agent = NULL;
#endif

	/* launch the interactive TUI when invoked with no arguments */
	if (argc == 1) {
		g_autoptr(GError) error_tui = NULL;
		if (!fu_dbus_cli_launch_tui(argv[0], &error_tui))
			g_debug("not launching fwupdtui: %s", error_tui->message);
	}

	self = g_object_new(FU_TYPE_DBUS_CLI, NULL);
	option_context = g_option_context_new(NULL);
#ifdef HAVE_POLKIT
	polkit_agent = fu_polkit_agent_new();
#endif

#ifdef _WIN32
	/* workaround Windows setting the codepage to 1252 */
	(void)g_setenv("LANG", "C.UTF-8", FALSE);
#endif

	setlocale(LC_ALL, "");
	bindtextdomain(GETTEXT_PACKAGE, FWUPD_LOCALEDIR);
	bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
	textdomain(GETTEXT_PACKAGE);
	g_set_prgname(fu_cli_get_prgname(argv[0]));

	/* ensure D-Bus errors are registered */
	(void)fwupd_error_quark();

	/* add commands */
	fu_cli_cmd_array_add_common(FU_CLI(self));

	/* get a list of the commands */
	cmd_descriptions = fu_cli_cmd_array_to_string(FU_CLI(self));
	g_option_context_set_summary(option_context, cmd_descriptions);
	g_option_context_set_description(
	    option_context,
	    /* TRANSLATORS: CLI description */
	    _("This tool allows an administrator to query and control the "
	      "fwupd daemon, allowing them to perform actions such as "
	      "installing or downgrading firmware."));

	/* TRANSLATORS: program name */
	g_set_application_name(_("Firmware Utility"));
	g_option_context_add_group(option_context, fu_cli_get_option_group(FU_CLI(self)));
	g_option_context_add_group(option_context, fu_debug_get_option_group());
	if (!g_option_context_parse(option_context, &argc, &argv, &error)) {
		fu_console_print(fu_cli_get_console(FU_CLI(self)),
				 "%s: %s",
				 /* TRANSLATORS: the user didn't read the man page */
				 _("Failed to parse arguments"),
				 error->message);
		return EXIT_FAILURE;
	}

	/* make sure polkit actions were installed */
	if (!fu_dbus_cli_check_polkit_actions(&error)) {
		fu_cli_print_error(FU_CLI(self), error);
		return EXIT_FAILURE;
	}

#ifdef HAVE_POLKIT
	/* start polkit tty agent to listen for password requests */
	if (fu_cli_has_arg_flag(FU_CLI(self), FU_CLI_ARG_FLAG_IS_INTERACTIVE)) {
		g_autoptr(GError) error_polkit = NULL;
		g_autoptr(FuPathStore) pstore = fu_path_store_new();
		fu_path_store_load_from_env(pstore);
		if (!fu_polkit_agent_open(polkit_agent, pstore, &error_polkit)) {
			fu_console_print(fu_cli_get_console(FU_CLI(self)),
					 "Failed to open polkit agent: %s",
					 error_polkit->message);
		}
	}
#endif

	/* process command line arguments */
	return fu_cli_main(FU_CLI(self), argc, argv);
}
