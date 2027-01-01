/*
 * Copyright 2027 Eugene Savelov <6831340+savelov@users.noreply.github.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#define FU_TYPE_GOODIX_TLS_FIRMWARE (fu_goodix_tls_firmware_get_type())
G_DECLARE_FINAL_TYPE(FuGoodixTlsFirmware,
		     fu_goodix_tls_firmware,
		     FU,
		     GOODIX_TLS_FIRMWARE,
		     FuFirmware)

gboolean
fu_goodix_tls_firmware_has_name(FuGoodixTlsFirmware *self, const gchar *name) G_GNUC_NON_NULL(1, 2);
