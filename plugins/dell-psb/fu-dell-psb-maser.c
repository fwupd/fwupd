/*
 * Copyright 2026 Arno Dubois <a.dubois@criteo.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-dell-psb-maser.h"

/* Dell iDRAC OEM "MASER" commands, as used by the vendor flashing tool */
#define FU_DELL_PSB_MASER_NETFN 0x30
#define FU_DELL_PSB_MASER_CMD	0xA2

#define FU_DELL_PSB_MASER_SUB_END_SESSION    0x01
#define FU_DELL_PSB_MASER_SUB_SET_STATE_FLAG 0x11
#define FU_DELL_PSB_MASER_SUB_BEGIN_EXT	     0x12

/* register a power cycle, so that the next reboot activates the staged firmware */
#define FU_DELL_PSB_MASER_STATE_FLAG_POWER_CYCLE 0x05

#define FU_DELL_PSB_MASER_SESSION_TIMEOUT 60   /* s */
#define FU_DELL_PSB_MASER_IPMI_TIMEOUT	  5000 /* ms */

/* begin session response data: the random session ID (u16le), then zeros */
#define FU_DELL_PSB_MASER_RESP_OFFSET_SESSION 0

static gboolean
fu_dell_psb_maser_request(FuIpmiDevice *ipmi,
			  const guint8 *req,
			  gsize reqsz,
			  guint8 *resp,
			  gsize respsz,
			  gsize *resp_len,
			  GError **error)
{
	g_autoptr(GString) str = g_string_new(NULL);
	for (gsize i = 0; i < reqsz; i++)
		g_string_append_printf(str, "%02x ", req[i]);
	g_info("MASER request %s", str->str);
	if (!fu_ipmi_device_transaction(ipmi,
					FU_DELL_PSB_MASER_NETFN,
					FU_DELL_PSB_MASER_CMD,
					req,
					reqsz,
					resp,
					respsz,
					resp_len,
					FU_DELL_PSB_MASER_IPMI_TIMEOUT,
					error))
		return FALSE;
	g_string_truncate(str, 0);
	for (gsize i = 0; i < respsz && i < *resp_len; i++)
		g_string_append_printf(str, "%02x ", resp[i]);
	g_info("MASER response %s", str->str);
	return TRUE;
}

static gboolean
fu_dell_psb_maser_end_session(FuIpmiDevice *ipmi, guint16 session, GError **error)
{
	guint8 req[] = {FU_DELL_PSB_MASER_SUB_END_SESSION,
			session & 0xFF,
			session >> 8,
			0x00,
			0x00};
	guint8 resp[6] = {0};
	gsize resp_len = 0;
	return fu_dell_psb_maser_request(ipmi,
					 req,
					 sizeof(req),
					 resp,
					 sizeof(resp),
					 &resp_len,
					 error);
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
	guint16 session;
	guint8 resp[6] = {0};
	gsize resp_len = 0;
	g_autoptr(FuIpmiDevice) ipmi = fu_ipmi_device_new(ctx);
	g_autoptr(FuDeviceLocker) locker = NULL;
	g_autoptr(GError) error_local = NULL;
	gboolean ret;
	guint8 req_begin[] = {FU_DELL_PSB_MASER_SUB_BEGIN_EXT,
			      0x02,
			      FU_DELL_PSB_MASER_SESSION_TIMEOUT & 0xFF,
			      FU_DELL_PSB_MASER_SESSION_TIMEOUT >> 8,
			      0x00,
			      0x00};
	guint8 req_flag[5] = {FU_DELL_PSB_MASER_SUB_SET_STATE_FLAG,
			      0x00,
			      0x00,
			      0x00,
			      FU_DELL_PSB_MASER_STATE_FLAG_POWER_CYCLE};

	locker = fu_device_locker_new(FU_DEVICE(ipmi), error);
	if (locker == NULL)
		return FALSE;

	/* begin session */
	if (!fu_dell_psb_maser_request(ipmi,
				       req_begin,
				       sizeof(req_begin),
				       resp,
				       sizeof(resp),
				       &resp_len,
				       error))
		return FALSE;
	fu_dump_raw(G_LOG_DOMAIN, "maser-begin", resp, resp_len);
	if (resp_len < 2) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "begin session response too short: %" G_GSIZE_FORMAT,
			    resp_len);
		return FALSE;
	}
	session = fu_memread_uint16(resp + FU_DELL_PSB_MASER_RESP_OFFSET_SESSION, G_LITTLE_ENDIAN);
	if (session == 0) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "iDRAC returned no session ID");
		return FALSE;
	}

	/* set the flag, and always end the session */
	req_flag[1] = session & 0xFF;
	req_flag[2] = session >> 8;
	memset(resp, 0x0, sizeof(resp));
	ret = fu_dell_psb_maser_request(ipmi,
					req_flag,
					sizeof(req_flag),
					resp,
					sizeof(resp),
					&resp_len,
					&error_local);
	if (ret)
		fu_dump_raw(G_LOG_DOMAIN, "maser-flag", resp, resp_len);
	if (!ret) {
		/* report the original failure, not the cleanup one */
		if (!fu_dell_psb_maser_end_session(ipmi, session, NULL))
			g_debug("failed to end MASER session");
		g_propagate_error(error, g_steal_pointer(&error_local));
		return FALSE;
	}
	return fu_dell_psb_maser_end_session(ipmi, session, error);
}
