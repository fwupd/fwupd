/*
 * Copyright 2021 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-redfish-network-device.h"
#include "fu-redfish-network.h"

struct _FuRedfishNetworkDevice {
	GObject parent_instance;
	gchar *object_path;
};

G_DEFINE_TYPE(FuRedfishNetworkDevice, fu_redfish_network_device, G_TYPE_OBJECT)

gboolean
fu_redfish_network_device_get_state(FuRedfishNetworkDevice *self,
				    FuRedfishNetworkDeviceState *state,
				    GError **error)
{
	g_autoptr(GVariant) retval = NULL;
	g_autoptr(GDBusProxy) proxy = NULL;

	g_return_val_if_fail(FU_IS_REDFISH_NETWORK_DEVICE(self), FALSE);
	g_return_val_if_fail(error == NULL || *error == NULL, FALSE);

	/* connect to device */
	proxy = g_dbus_proxy_new_for_bus_sync(G_BUS_TYPE_SYSTEM,
					      G_DBUS_PROXY_FLAGS_DO_NOT_CONNECT_SIGNALS,
					      NULL,
					      NETWORK_MANAGER_SERVICE_NAME,
					      self->object_path,
					      NETWORK_MANAGER_INTERFACE_DEVICE,
					      NULL,
					      error);
	if (proxy == NULL)
		return FALSE;
	retval = g_dbus_proxy_get_cached_property(proxy, "State");
	if (retval == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_FOUND,
				    "could not find State");
		return FALSE;
	}
	if (state != NULL)
		*state = fwupd_variant_get_uint32(retval);
	return TRUE;
}

gboolean
fu_redfish_network_device_connect(FuRedfishNetworkDevice *self, GError **error)
{
	g_autoptr(GDBusProxy) proxy = NULL;
	g_autoptr(GTimer) timer = g_timer_new();
	g_autoptr(GVariant) success = NULL;

	g_return_val_if_fail(FU_IS_REDFISH_NETWORK_DEVICE(self), FALSE);
	g_return_val_if_fail(error == NULL || *error == NULL, FALSE);

	/* connect to manager */
	proxy = g_dbus_proxy_new_for_bus_sync(G_BUS_TYPE_SYSTEM,
					      G_DBUS_PROXY_FLAGS_DO_NOT_CONNECT_SIGNALS,
					      NULL,
					      NETWORK_MANAGER_SERVICE_NAME,
					      NETWORK_MANAGER_PATH,
					      NETWORK_MANAGER_INTERFACE,
					      NULL,
					      error);
	if (proxy == NULL)
		return FALSE;

	/* activate with some good defaults */
	success = g_dbus_proxy_call_sync(proxy,
					 "ActivateConnection",
					 g_variant_new("(ooo)", "/", self->object_path, "/"),
					 G_DBUS_CALL_FLAGS_NONE,
					 -1,
					 NULL,
					 error);
	if (success == NULL)
		return FALSE;

	/* wait until the network interface comes up */
	do {
		FuRedfishNetworkDeviceState state = FU_REDFISH_NETWORK_DEVICE_STATE_UNKNOWN;
		if (!fu_redfish_network_device_get_state(self, &state, error))
			return FALSE;
		g_debug("%s device state is now %s [%u]",
			self->object_path,
			fu_redfish_network_device_state_to_string(state),
			state);
		if (state == FU_REDFISH_NETWORK_DEVICE_STATE_ACTIVATED)
			return TRUE;
		g_usleep(50 * 1000);
	} while (g_timer_elapsed(timer, NULL) < 5.f);

	/* timed out */
	g_set_error_literal(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_TIMED_OUT,
			    "could not activate connection");
	return FALSE;
}

static void
fu_redfish_network_device_add_connection_section(GVariantBuilder *conn)
{
	GVariantBuilder section;

	g_variant_builder_init(&section, G_VARIANT_TYPE("a{sv}"));
	g_variant_builder_add(&section,
			      "{sv}",
			      "id",
			      g_variant_new_string("Redfish Host Interface"));
	g_variant_builder_add(&section, "{sv}", "type", g_variant_new_string("802-3-ethernet"));
	g_variant_builder_add(&section, "{sv}", "autoconnect", g_variant_new_boolean(FALSE));
	g_variant_builder_add(conn, "{sa{sv}}", "connection", &section);
}

static void
fu_redfish_network_device_add_ipv4_section(GVariantBuilder *conn,
					   const gchar *address,
					   guint8 prefix)
{
	GVariantBuilder section;
	GVariantBuilder addrs;
	GVariantBuilder addr;

	g_variant_builder_init(&addr, G_VARIANT_TYPE("a{sv}"));
	g_variant_builder_add(&addr, "{sv}", "address", g_variant_new_string(address));
	g_variant_builder_add(&addr, "{sv}", "prefix", g_variant_new_uint32(prefix));
	g_variant_builder_init(&addrs, G_VARIANT_TYPE("aa{sv}"));
	g_variant_builder_add(&addrs, "a{sv}", &addr);
	g_variant_builder_init(&section, G_VARIANT_TYPE("a{sv}"));
	g_variant_builder_add(&section, "{sv}", "method", g_variant_new_string("manual"));
	g_variant_builder_add(&section, "{sv}", "address-data", g_variant_builder_end(&addrs));
	g_variant_builder_add(conn, "{sa{sv}}", "ipv4", &section);
}

static void
fu_redfish_network_device_add_ipv6_section(GVariantBuilder *conn)
{
	GVariantBuilder section;

	g_variant_builder_init(&section, G_VARIANT_TYPE("a{sv}"));
	g_variant_builder_add(&section, "{sv}", "method", g_variant_new_string("ignore"));
	g_variant_builder_add(conn, "{sa{sv}}", "ipv6", &section);
}

gboolean
fu_redfish_network_device_connect_static(FuRedfishNetworkDevice *self,
					 const gchar *address,
					 guint8 prefix,
					 GError **error)
{
	GVariantBuilder conn;
	GVariantBuilder opts;
	g_autoptr(GDBusProxy) proxy = NULL;
	g_autoptr(GTimer) timer = g_timer_new();
	g_autoptr(GVariant) success = NULL;

	g_return_val_if_fail(FU_IS_REDFISH_NETWORK_DEVICE(self), FALSE);
	g_return_val_if_fail(address != NULL, FALSE);
	g_return_val_if_fail(error == NULL || *error == NULL, FALSE);

	proxy = g_dbus_proxy_new_for_bus_sync(G_BUS_TYPE_SYSTEM,
					      G_DBUS_PROXY_FLAGS_DO_NOT_CONNECT_SIGNALS,
					      NULL,
					      NETWORK_MANAGER_SERVICE_NAME,
					      NETWORK_MANAGER_PATH,
					      NETWORK_MANAGER_INTERFACE,
					      NULL,
					      error);
	if (proxy == NULL)
		return FALSE;

	/* a connection that exists only until it is deactivated, with the address the platform
	 * asks for, as no saved connection gives the device one */
	g_variant_builder_init(&conn, G_VARIANT_TYPE("a{sa{sv}}"));
	fu_redfish_network_device_add_connection_section(&conn);
	fu_redfish_network_device_add_ipv4_section(&conn, address, prefix);
	fu_redfish_network_device_add_ipv6_section(&conn);
	g_variant_builder_init(&opts, G_VARIANT_TYPE("a{sv}"));
	g_variant_builder_add(&opts, "{sv}", "persist", g_variant_new_string("volatile"));
	success = g_dbus_proxy_call_sync(
	    proxy,
	    "AddAndActivateConnection2",
	    g_variant_new("(a{sa{sv}}ooa{sv})", &conn, self->object_path, "/", &opts),
	    G_DBUS_CALL_FLAGS_NONE,
	    -1,
	    NULL,
	    error);
	if (success == NULL)
		return FALSE;

	/* wait until the network interface comes up */
	do {
		FuRedfishNetworkDeviceState state = FU_REDFISH_NETWORK_DEVICE_STATE_UNKNOWN;
		if (!fu_redfish_network_device_get_state(self, &state, error))
			return FALSE;
		if (state == FU_REDFISH_NETWORK_DEVICE_STATE_ACTIVATED)
			return TRUE;
		g_usleep(50 * 1000);
	} while (g_timer_elapsed(timer, NULL) < 5.f);

	/* timed out */
	g_set_error(error,
		    FWUPD_ERROR,
		    FWUPD_ERROR_TIMED_OUT,
		    "could not activate a connection with %s/%u",
		    address,
		    (guint)prefix);
	return FALSE;
}

static GPtrArray *
fu_redfish_network_device_get_addresses(FuRedfishNetworkDevice *self, GError **error)
{
	g_autoptr(GDBusProxy) proxy = NULL;
	g_autoptr(GDBusProxy) proxy2 = NULL;
	g_autoptr(GPtrArray) addresses = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GVariant) addr_data = NULL;
	g_autoptr(GVariant) ip4_config = NULL;

	/* connect to device */
	proxy = g_dbus_proxy_new_for_bus_sync(G_BUS_TYPE_SYSTEM,
					      G_DBUS_PROXY_FLAGS_DO_NOT_CONNECT_SIGNALS,
					      NULL,
					      NETWORK_MANAGER_SERVICE_NAME,
					      self->object_path,
					      NETWORK_MANAGER_INTERFACE_DEVICE,
					      NULL,
					      error);
	if (proxy == NULL)
		return NULL;
	ip4_config = g_dbus_proxy_get_cached_property(proxy, "Ip4Config");
	if (ip4_config == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_FOUND,
				    "could not find IPv4 config");
		return NULL;
	}
	proxy2 = g_dbus_proxy_new_for_bus_sync(G_BUS_TYPE_SYSTEM,
					       G_DBUS_PROXY_FLAGS_DO_NOT_CONNECT_SIGNALS,
					       NULL,
					       NETWORK_MANAGER_SERVICE_NAME,
					       fwupd_variant_get_string(ip4_config),
					       NETWORK_MANAGER_INTERFACE_IP4_CONFIG,
					       NULL,
					       error);
	if (proxy2 == NULL)
		return NULL;

	addr_data = g_dbus_proxy_get_cached_property(proxy2, "AddressData");
	if (addr_data != NULL) {
		for (gsize i = 0; i < g_variant_n_children(addr_data); i++) {
			g_autofree gchar *address = NULL;
			g_autoptr(GVariant) addr_datan = g_variant_get_child_value(addr_data, i);
			g_autoptr(GVariantDict) dict = g_variant_dict_new(addr_datan);
			if (g_variant_dict_lookup(dict, "address", "s", &address))
				g_ptr_array_add(addresses, g_steal_pointer(&address));
		}
	}
	if (addresses->len == 0) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_FOUND,
				    "could not find IP address for device");
		return NULL;
	}

	/* success */
	return g_steal_pointer(&addresses);
}

gchar *
fu_redfish_network_device_get_address(FuRedfishNetworkDevice *self, GError **error)
{
	g_autoptr(GPtrArray) addresses = NULL;

	g_return_val_if_fail(FU_IS_REDFISH_NETWORK_DEVICE(self), NULL);
	g_return_val_if_fail(error == NULL || *error == NULL, NULL);

	addresses = fu_redfish_network_device_get_addresses(self, error);
	if (addresses == NULL)
		return NULL;

	/* success */
	return g_strdup(g_ptr_array_index(addresses, 0));
}

gboolean
fu_redfish_network_device_has_address(FuRedfishNetworkDevice *self, const gchar *address)
{
	g_autoptr(GPtrArray) addresses = NULL;

	g_return_val_if_fail(FU_IS_REDFISH_NETWORK_DEVICE(self), FALSE);
	g_return_val_if_fail(address != NULL, FALSE);

	addresses = fu_redfish_network_device_get_addresses(self, NULL);
	if (addresses == NULL)
		return FALSE;
	for (guint i = 0; i < addresses->len; i++) {
		if (g_strcmp0(g_ptr_array_index(addresses, i), address) == 0)
			return TRUE;
	}

	/* not assigned */
	return FALSE;
}

FuRedfishNetworkDevice *
fu_redfish_network_device_new(const gchar *object_path)
{
	FuRedfishNetworkDevice *self = g_object_new(FU_TYPE_REDFISH_NETWORK_DEVICE, NULL);
	self->object_path = g_strdup(object_path);
	return self;
}

static void
fu_redfish_network_device_init(FuRedfishNetworkDevice *self)
{
}

static void
fu_redfish_network_device_finalize(GObject *object)
{
	FuRedfishNetworkDevice *self = FU_REDFISH_NETWORK_DEVICE(object);
	g_free(self->object_path);
	G_OBJECT_CLASS(fu_redfish_network_device_parent_class)->finalize(object);
}

static void
fu_redfish_network_device_class_init(FuRedfishNetworkDeviceClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS(klass);
	object_class->finalize = fu_redfish_network_device_finalize;
}
