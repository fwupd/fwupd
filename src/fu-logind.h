/*
 * Copyright 2026 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

gboolean
fu_logind_check_sessions(guint caller_uid, guint caller_pid, GError **error);
gboolean
fu_logind_check_inhibitors(GError **error);
gboolean
fu_logind_shutdown(GError **error);
gboolean
fu_logind_reboot(GError **error);
