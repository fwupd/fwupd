/*
 * Copyright 2027 Eugene Savelov <6831340+savelov@users.noreply.github.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#define FU_TYPE_GOODIX_TLS_PLUGIN (fu_goodix_tls_plugin_get_type())
G_DECLARE_FINAL_TYPE(FuGoodixTlsPlugin, fu_goodix_tls_plugin, FU, GOODIX_TLS_PLUGIN, FuPlugin)
