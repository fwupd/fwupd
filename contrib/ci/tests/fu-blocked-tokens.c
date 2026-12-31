/*
 * Copyright 2026 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * nocheck:expect: contains blocked token G_GINT64_FORMAT
 * nocheck:expect: contains blocked token G_GINT64_MODIFIER
 * nocheck:expect: contains blocked token G_GUINT64_FORMAT
 */

static void
fu_blocked_tokens_test(void)
{
	g_debug("signed %" G_GINT64_FORMAT, (gint64)1);
	g_debug("hex 0x%" G_GINT64_MODIFIER "x", (guint64)1);
	g_debug("unsigned %" G_GUINT64_FORMAT, (guint64)1);
}
