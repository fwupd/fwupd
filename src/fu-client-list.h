/*
 * Copyright 2024 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#include "fu-client.h"

G_BEGIN_DECLS

#define FU_TYPE_CLIENT_LIST (fu_client_list_get_type())
G_DECLARE_FINAL_TYPE(FuClientList, fu_client_list, FU, CLIENT_LIST, GObject)

FuClientList *
fu_client_list_new(GDBusConnection *connection);
GPtrArray *
fu_client_list_get_all(FuClientList *self) G_GNUC_NON_NULL(1);
FuClient *
fu_client_list_register(FuClientList *self, const gchar *sender) G_GNUC_NON_NULL(1);
FuClient *
fu_client_list_get_by_sender(FuClientList *self, const gchar *sender) G_GNUC_NON_NULL(1);
FuClient *
fu_client_list_register_peer(FuClientList *self, GDBusConnection *peer) G_GNUC_NON_NULL(1, 2);
FuClient *
fu_client_list_get_by_peer(FuClientList *self, GDBusConnection *peer) G_GNUC_NON_NULL(1, 2);

G_END_DECLS
