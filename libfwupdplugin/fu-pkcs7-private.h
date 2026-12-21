/*
 * Copyright 2025 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include "fu-pkcs7.h"

G_BEGIN_DECLS

/* tag, length octet and up to four length bytes */
#define FU_PKCS7_SEQUENCE_HEADER_SIZE_MAX (2 + sizeof(guint32))

gboolean
fu_pkcs7_get_sequence_size(GByteArray *buf, gsize *header_size, gsize *size, GError **error)
    G_GNUC_WARN_UNUSED_RESULT G_GNUC_NON_NULL(1, 3);

G_END_DECLS
