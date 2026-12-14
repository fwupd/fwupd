/*
 * Copyright 2025 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include "fu-firmware.h"

G_BEGIN_DECLS

#define FU_TYPE_X509_CERTIFICATE (fu_x509_certificate_get_type())
G_DECLARE_FINAL_TYPE(FuX509Certificate, fu_x509_certificate, FU, X509_CERTIFICATE, FuFirmware)

FuX509Certificate *
fu_x509_certificate_new(void);
const gchar *
fu_x509_certificate_get_issuer(FuX509Certificate *self) G_GNUC_NON_NULL(1) G_GNUC_PURE;
const gchar *
fu_x509_certificate_get_subject(FuX509Certificate *self) G_GNUC_NON_NULL(1) G_GNUC_PURE;
void
fu_x509_certificate_set_issuer(FuX509Certificate *self, const gchar *issuer) G_GNUC_NON_NULL(1);
void
fu_x509_certificate_set_subject(FuX509Certificate *self, const gchar *subject) G_GNUC_NON_NULL(1);
void
fu_x509_certificate_set_activation_time(FuX509Certificate *self, gint64 activation_time)
    G_GNUC_NON_NULL(1);
GDateTime *
fu_x509_certificate_get_activation_time(FuX509Certificate *self) G_GNUC_NON_NULL(1);
void
fu_x509_certificate_set_issuer_certificate(FuX509Certificate *self,
					   FuX509Certificate *issuer_certificate)
    G_GNUC_NON_NULL(1);
gboolean
fu_x509_certificate_verify_issuer(FuX509Certificate *self,
				  FuX509Certificate *issuer,
				  GError **error) G_GNUC_NON_NULL(1, 2);

G_END_DECLS
