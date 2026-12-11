/*
 * Copyright 2026 Arno Dubois <a.dubois@criteo.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-dell-psb-maser.h"
#include "fu-dell-psb-struct.h"

/* Dell iDRAC OEM "MASER" commands, as used by the vendor flashing tool */
#define FU_DELL_PSB_MASER_NETFN 0x30
#define FU_DELL_PSB_MASER_CMD	0xA2

/* register a power cycle, so that the next reboot activates the staged firmware */
#define FU_DELL_PSB_MASER_STATE_FLAG_POWER_CYCLE 0x05

#define FU_DELL_PSB_MASER_SESSION_TIMEOUT 60   /* s */
#define FU_DELL_PSB_MASER_IPMI_TIMEOUT	  5000 /* ms */

static gboolean
fu_dell_psb_maser_request(FuIpmiDevice *ipmi,
			  GByteArray *req,
			  guint8 *resp,
			  gsize respsz,
			  gsize *resp_len,
			  GError **error)
{
	fu_dump_raw(G_LOG_DOMAIN, "maser-request", req->data, req->len);
	if (!fu_ipmi_device_transaction(ipmi,
					FU_DELL_PSB_MASER_NETFN,
					FU_DELL_PSB_MASER_CMD,
					req->data,
					req->len,
					resp,
					respsz,
					resp_len,
					FU_DELL_PSB_MASER_IPMI_TIMEOUT,
					error))
		return FALSE;
	fu_dump_raw(G_LOG_DOMAIN, "maser-response", resp, *resp_len);
	return TRUE;
}

static gboolean
fu_dell_psb_maser_end_session(FuIpmiDevice *ipmi, guint16 session, GError **error)
{
	guint8 resp[6] = {0};
	gsize resp_len = 0;
	g_autoptr(FuStructDellPsbMaserEndSession) st = fu_struct_dell_psb_maser_end_session_new();

	fu_struct_dell_psb_maser_end_session_set_session(st, session);
	return fu_dell_psb_maser_request(ipmi, st->buf, resp, sizeof(resp), &resp_len, error);
}

static gboolean
fu_dell_psb_maser_begin_session(FuIpmiDevice *ipmi, guint16 *session, GError **error)
{
	guint8 resp[6] = {0};
	gsize resp_len = 0;
	g_autoptr(FuStructDellPsbMaserBeginSession) st =
	    fu_struct_dell_psb_maser_begin_session_new();
	g_autoptr(FuStructDellPsbMaserBeginSessionRes) st_res = NULL;

	fu_struct_dell_psb_maser_begin_session_set_timeout(st, FU_DELL_PSB_MASER_SESSION_TIMEOUT);
	if (!fu_dell_psb_maser_request(ipmi, st->buf, resp, sizeof(resp), &resp_len, error))
		return FALSE;
	st_res = fu_struct_dell_psb_maser_begin_session_res_parse(resp, resp_len, 0x0, error);
	if (st_res == NULL)
		return FALSE;
	*session = fu_struct_dell_psb_maser_begin_session_res_get_session(st_res);
	if (*session == 0) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "iDRAC returned no session ID");
		return FALSE;
	}
	return TRUE;
}

static gboolean
fu_dell_psb_maser_set_state_flag(FuIpmiDevice *ipmi, guint16 session, guint8 flag, GError **error)
{
	guint8 resp[6] = {0};
	gsize resp_len = 0;
	g_autoptr(FuStructDellPsbMaserSetStateFlag) st =
	    fu_struct_dell_psb_maser_set_state_flag_new();

	fu_struct_dell_psb_maser_set_state_flag_set_session(st, session);
	fu_struct_dell_psb_maser_set_state_flag_set_flag(st, flag);
	return fu_dell_psb_maser_request(ipmi, st->buf, resp, sizeof(resp), &resp_len, error);
}

/**
 * fu_dell_psb_maser_register_power_cycle:
 * @ctx: a #FuContext
 * @error: (nullable): optional return location for an error
 *
 * Tells the iDRAC that a power cycle is wanted, the same way the vendor DUP does after a
 * successful flash. Without this, the staged image is not activated by a normal reboot.
 *
 * Returns: %TRUE for success
 **/
gboolean
fu_dell_psb_maser_register_power_cycle(FuContext *ctx, GError **error)
{
	guint16 session = 0;
	g_autoptr(FuIpmiDevice) ipmi = fu_ipmi_device_new(ctx);
	g_autoptr(FuDeviceLocker) locker = NULL;
	g_autoptr(GError) error_local = NULL;

	locker = fu_device_locker_new(FU_DEVICE(ipmi), error);
	if (locker == NULL)
		return FALSE;
	if (!fu_dell_psb_maser_begin_session(ipmi, &session, error))
		return FALSE;

	/* always end the session, but report the original failure */
	if (!fu_dell_psb_maser_set_state_flag(ipmi,
					      session,
					      FU_DELL_PSB_MASER_STATE_FLAG_POWER_CYCLE,
					      &error_local)) {
		if (!fu_dell_psb_maser_end_session(ipmi, session, NULL))
			g_debug("failed to end MASER session");
		g_propagate_error(error, g_steal_pointer(&error_local));
		return FALSE;
	}
	return fu_dell_psb_maser_end_session(ipmi, session, error);
}
