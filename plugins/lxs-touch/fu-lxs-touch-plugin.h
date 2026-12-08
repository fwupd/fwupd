/*
 * Copyright 2026 JS Park <mameforever2@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

G_DECLARE_FINAL_TYPE(FuLxsTouchPlugin, fu_lxs_touch_plugin, FU, LXS_TOUCH_PLUGIN, FuPlugin)

/* matches every PID of a VID */
#define FU_LXS_TOUCH_PID_ANY (-1)

/* the most device classes that can be tried for one VID or PID */
#define FU_LXS_TOUCH_IC_GTYPES_MAX 3

typedef GType (*FuLxsTouchGTypeFunc)(void);

typedef struct {
	guint16 vid;
	gint32 pid; /* a PID, or FU_LXS_TOUCH_PID_ANY */
	FuLxsTouchGTypeFunc get_gtypes[FU_LXS_TOUCH_IC_GTYPES_MAX]; /* tried in order */
} FuLxsTouchIcEntry;

const FuLxsTouchIcEntry *
fu_lxs_touch_plugin_get_entry(guint16 vid, guint16 pid);
guint
fu_lxs_touch_plugin_get_entry_gtypes(const FuLxsTouchIcEntry *entry, GType *gtypes);
