/*
 * Copyright 2017 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#ifdef HAVE_GIO_UNIX
#include <sys/socket.h>
#endif

#include "fu-client-list.h"

static void
fu_client_list_func(void)
{
	gboolean ret;
	g_autofree gchar *key_long = NULL;
	g_autofree gchar *value_long = NULL;
	g_autoptr(FuClient) client_find = NULL;
	g_autoptr(FuClient) client = NULL;
	g_autoptr(FuClient) client_orig = NULL;
	g_autoptr(FuClientList) client_list = fu_client_list_new(NULL);
	g_autoptr(GPtrArray) clients_empty = NULL;
	g_autoptr(GPtrArray) clients_full = NULL;
	g_autoptr(GError) error = NULL;

	/* ensure empty */
	clients_empty = fu_client_list_get_all(client_list);
	g_assert_cmpint(clients_empty->len, ==, 0);

	/* register a client, then find it */
	client_orig = fu_client_list_register(client_list, ":hello");
	g_assert_nonnull(client_orig);
	client_find = fu_client_list_get_by_sender(client_list, ":hello");
	g_assert_nonnull(client_find);
	g_assert_true(client_orig == client_find);
	clients_full = fu_client_list_get_all(client_list);
	g_assert_cmpint(clients_full->len, ==, 1);

	/* register a duplicate, check properties */
	client = fu_client_list_register(client_list, ":hello");
	g_assert_nonnull(client);
	g_assert_true(client_orig == client);
	g_assert_cmpstr(fu_client_get_sender(client), ==, ":hello");
	g_assert_cmpint(fu_client_get_feature_flags(client), ==, FWUPD_FEATURE_FLAG_NONE);
	g_assert_cmpstr(fu_client_lookup_hint(client, "key"), ==, NULL);
	g_assert_true(fu_client_has_flag(client, FU_CLIENT_FLAG_ACTIVE));
	ret = fu_client_insert_hint(client, "key", "value", &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	fu_client_set_feature_flags(client, FWUPD_FEATURE_FLAG_UPDATE_ACTION);
	g_assert_cmpstr(fu_client_lookup_hint(client, "key"), ==, "value");
	g_assert_cmpint(fu_client_get_feature_flags(client), ==, FWUPD_FEATURE_FLAG_UPDATE_ACTION);

	/* overwriting an existing key is allowed */
	ret = fu_client_insert_hint(client, "key", "value2", &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpstr(fu_client_lookup_hint(client, "key"), ==, "value2");

	/* key and value too long */
	key_long = g_strnfill(65, 'k');
	ret = fu_client_insert_hint(client, key_long, "value", &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA);
	g_assert_false(ret);
	g_clear_error(&error);
	value_long = g_strnfill(1025, 'v');
	ret = fu_client_insert_hint(client, "key", value_long, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA);
	g_assert_false(ret);
	g_clear_error(&error);
	g_assert_cmpstr(fu_client_lookup_hint(client, "key"), ==, "value2");

	/* too many unique keys */
	for (guint i = 1; i < 32; i++) {
		g_autofree gchar *key = g_strdup_printf("key%u", i);
		ret = fu_client_insert_hint(client, key, "value", &error);
		g_assert_no_error(error);
		g_assert_true(ret);
	}
	ret = fu_client_insert_hint(client, "key32", "value", &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
	g_assert_false(ret);
	g_clear_error(&error);

	/* emulate disconnect */
	fu_client_remove_flag(client, FU_CLIENT_FLAG_ACTIVE);
	g_assert_false(fu_client_has_flag(client, FU_CLIENT_FLAG_ACTIVE));
}

#ifdef HAVE_GIO_UNIX
static GDBusConnection *
fu_client_list_test_connection_new(gint fd)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GSocket) socket = g_socket_new_from_fd(fd, &error);
	g_autoptr(GSocketConnection) stream = NULL;
	GDBusConnection *connection;

	g_assert_no_error(error);
	g_assert_nonnull(socket);
	stream = g_socket_connection_factory_create_connection(socket);

	/* no authentication, as both ends are in this process */
	connection = g_dbus_connection_new_sync(G_IO_STREAM(stream),
						NULL,
						G_DBUS_CONNECTION_FLAGS_NONE,
						NULL,
						NULL,
						&error);
	g_assert_no_error(error);
	g_assert_nonnull(connection);
	return connection;
}

static void
fu_client_list_test_peer_pair(GDBusConnection **server, GDBusConnection **client)
{
	gint fds[2] = {-1};
	g_assert_cmpint(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), ==, 0);
	*server = fu_client_list_test_connection_new(fds[0]);
	*client = fu_client_list_test_connection_new(fds[1]);
}

static void
fu_client_list_peer_func(void)
{
	gboolean ret;
	g_autoptr(FuClient) client1 = NULL;
	g_autoptr(FuClient) client1_again = NULL;
	g_autoptr(FuClient) client2 = NULL;
	g_autoptr(FuClient) client_closed = NULL;
	g_autoptr(FuClientList) client_list = fu_client_list_new(NULL);
	g_autoptr(GDBusConnection) peer1_client = NULL;
	g_autoptr(GDBusConnection) peer1_server = NULL;
	g_autoptr(GDBusConnection) peer2_client = NULL;
	g_autoptr(GDBusConnection) peer2_server = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) clients = NULL;
	g_autoptr(GTimer) timer = g_timer_new();

	fu_client_list_test_peer_pair(&peer1_server, &peer1_client);
	fu_client_list_test_peer_pair(&peer2_server, &peer2_client);

	/* each connection gets its own client */
	client1 = fu_client_list_register_peer(client_list, peer1_server);
	client2 = fu_client_list_register_peer(client_list, peer2_server);
	g_assert_true(client1 != client2);
	client1_again = fu_client_list_register_peer(client_list, peer1_server);
	g_assert_true(client1 == client1_again);
	g_assert_null(fu_client_get_sender(client1));
	g_assert_null(fu_client_list_get_by_sender(client_list, NULL));
	clients = fu_client_list_get_all(client_list);
	g_assert_cmpint(clients->len, ==, 2);
	g_clear_pointer(&clients, g_ptr_array_unref);

	/* hints are not shared between connections */
	ret = fu_client_insert_hint(client1, "locale", "en_GB", &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpstr(fu_client_lookup_hint(client1, "locale"), ==, "en_GB");
	g_assert_null(fu_client_lookup_hint(client2, "locale"));

	/* remote end goes away, so the client is removed */
	g_dbus_connection_close_sync(peer1_client, NULL, &error);
	g_assert_no_error(error);
	while (fu_client_has_flag(client1, FU_CLIENT_FLAG_ACTIVE)) {
		g_main_context_iteration(NULL, FALSE);
		g_assert_cmpfloat(g_timer_elapsed(timer, NULL), <, 5.f);
	}
	g_assert_true(fu_client_has_flag(client2, FU_CLIENT_FLAG_ACTIVE));
	clients = fu_client_list_get_all(client_list);
	g_assert_cmpint(clients->len, ==, 1);
	g_assert_true(g_ptr_array_index(clients, 0) == client2);

	/* registering an already-closed connection does not store a client */
	client_closed = fu_client_list_register_peer(client_list, peer1_server);
	g_assert_nonnull(client_closed);
	g_assert_false(fu_client_has_flag(client_closed, FU_CLIENT_FLAG_ACTIVE));
	g_clear_pointer(&clients, g_ptr_array_unref);
	clients = fu_client_list_get_all(client_list);
	g_assert_cmpint(clients->len, ==, 1);
}
#endif

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/fwupd/client-list", fu_client_list_func);
#ifdef HAVE_GIO_UNIX
	g_test_add_func("/fwupd/client-list/peer", fu_client_list_peer_func);
#endif
	return g_test_run();
}
