/*
 * Copyright 2027 Eugene Savelov <savelov@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

#define FU_TYPE_GOODIX_TLS_DEVICE (fu_goodix_tls_device_get_type())
G_DECLARE_FINAL_TYPE(FuGoodixTlsDevice, fu_goodix_tls_device, FU, GOODIX_TLS_DEVICE, FuUsbDevice)

GByteArray *
fu_goodix_tls_device_build_wrapped_psk(GError **error);
