/*
 * Copyright 2025 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#ifdef HAVE_GNUTLS
#include <gnutls/abstract.h>
#include <gnutls/crypto.h>
#include <gnutls/x509.h>
#endif

#include "fu-common.h"
#include "fu-input-stream.h"
#include "fu-string.h"
#include "fu-x509-certificate.h"

#ifdef HAVE_GNUTLS
static void
fu_x509_certificate_gnutls_datum_deinit(gnutls_datum_t *d)
{
	gnutls_free(d->data);
	gnutls_free(d);
}

static void
fu_x509_certificate_gnutls_datum_clear(gnutls_datum_t *d)
{
	gnutls_free(d->data);
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
G_DEFINE_AUTOPTR_CLEANUP_FUNC(gnutls_datum_t, fu_x509_certificate_gnutls_datum_deinit)
G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(gnutls_datum_t, fu_x509_certificate_gnutls_datum_clear)
G_DEFINE_AUTO_CLEANUP_FREE_FUNC(gnutls_x509_crt_t, gnutls_x509_crt_deinit, NULL)
G_DEFINE_AUTO_CLEANUP_FREE_FUNC(gnutls_x509_privkey_t, gnutls_x509_privkey_deinit, NULL)
#pragma clang diagnostic pop
#endif

/**
 * FuX509Certificate:
 *
 * An X.509 certificate.
 *
 * See also: [class@FuFirmware]
 */

struct _FuX509Certificate {
	FuFirmware parent_instance;
	gchar *issuer;
	gchar *subject;
	GDateTime *activation_time;
	FuX509Certificate *issuer_certificate; /* nullable */
#ifdef HAVE_GNUTLS
	gnutls_x509_privkey_t privkey; /* nullable */
#endif
};

G_DEFINE_TYPE(FuX509Certificate, fu_x509_certificate, FU_TYPE_FIRMWARE)

static void
fu_x509_certificate_export(FuFirmware *firmware,
			   FuFirmwareExportFlags flags,
			   FwupdJsonObject *json_object)
{
	FuX509Certificate *self = FU_X509_CERTIFICATE(firmware);
	if (self->issuer != NULL)
		fwupd_json_object_add_string(json_object, "issuer", self->issuer);
	if (self->subject != NULL)
		fwupd_json_object_add_string(json_object, "subject", self->subject);
}

/**
 * fu_x509_certificate_get_issuer:
 * @self: A #FuX509Certificate
 *
 * Returns the certificate issuer.
 *
 * Returns: string, or %NULL for unset
 **/
const gchar *
fu_x509_certificate_get_issuer(FuX509Certificate *self)
{
	g_return_val_if_fail(FU_IS_X509_CERTIFICATE(self), NULL);
	return self->issuer;
}

/**
 * fu_x509_certificate_set_issuer:
 * @self: A #FuX509Certificate
 * @issuer: the certificate issuer
 *
 * Sets the certificate issuer.
 **/
void
fu_x509_certificate_set_issuer(FuX509Certificate *self, const gchar *issuer)
{
	g_return_if_fail(FU_IS_X509_CERTIFICATE(self));
	g_set_str(&self->issuer, issuer);
}

/**
 * fu_x509_certificate_set_subject:
 * @self: A #FuX509Certificate
 * @subject: the certificate subject
 *
 * Sets the certificate subject.
 **/
void
fu_x509_certificate_set_subject(FuX509Certificate *self, const gchar *subject)
{
	g_return_if_fail(FU_IS_X509_CERTIFICATE(self));
	g_set_str(&self->subject, subject);
}

/**
 * fu_x509_certificate_set_activation_time:
 * @self: A #FuX509Certificate
 * @activation_time: the activation time as a UNIX epoch
 *
 * Sets the certificate activation time.
 **/
void
fu_x509_certificate_set_activation_time(FuX509Certificate *self, gint64 activation_time)
{
	g_return_if_fail(FU_IS_X509_CERTIFICATE(self));
	if (self->activation_time != NULL)
		g_date_time_unref(self->activation_time);
	self->activation_time = g_date_time_new_from_unix_utc(activation_time);
}

/**
 * fu_x509_certificate_get_subject:
 * @self: A #FuX509Certificate
 *
 * Returns the certificate subject.
 *
 * Returns: string, or %NULL for unset
 **/
const gchar *
fu_x509_certificate_get_subject(FuX509Certificate *self)
{
	g_return_val_if_fail(FU_IS_X509_CERTIFICATE(self), NULL);
	return self->subject;
}

/**
 * fu_x509_certificate_get_activation_time:
 * @self: A #FuX509Certificate
 *
 * Returns the certificate activation time.
 *
 * Returns: (transfer full): a #GDateTime, or %NULL for unset
 **/
GDateTime *
fu_x509_certificate_get_activation_time(FuX509Certificate *self)
{
	g_return_val_if_fail(FU_IS_X509_CERTIFICATE(self), NULL);
	if (self->activation_time == NULL)
		return NULL;
	return g_date_time_ref(self->activation_time);
}

static gboolean
fu_x509_certificate_parse(FuFirmware *firmware,
			  FuInputStream *stream,
			  FuFirmwareParseFlags flags,
			  GError **error)
{
#ifdef HAVE_GNUTLS
	FuX509Certificate *self = FU_X509_CERTIFICATE(firmware);
	gchar buf[1024] = {'\0'};
	guchar key_id[32] = {'\0'};
	gsize key_idsz = sizeof(key_id);
	gnutls_datum_t d = {0};
	gnutls_x509_dn_t dn = {0x0};
	gint64 ts;
	gsize bufsz = sizeof(buf);
	int rc;
	g_auto(gnutls_x509_crt_t) crt = NULL;
	g_autoptr(gnutls_datum_t) subject = NULL;
	g_autoptr(GBytes) blob = NULL;
	g_autoptr(GString) key_idstr = g_string_new(NULL);

	/* parse certificate */
	blob = fu_input_stream_read_bytes(stream, 0x0, G_MAXSIZE, NULL, error);
	if (blob == NULL)
		return FALSE;
	d.size = g_bytes_get_size(blob);
	d.data = (unsigned char *)g_bytes_get_data(blob, NULL);

	rc = gnutls_x509_crt_init(&crt);
	if (rc < 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "crt_init: %s [%i]",
			    gnutls_strerror(rc),
			    rc);
		return FALSE;
	}
	rc = gnutls_x509_crt_import(crt, &d, GNUTLS_X509_FMT_DER);
	if (rc < 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "crt_import: %s [%i]",
			    gnutls_strerror(rc),
			    rc);
		return FALSE;
	}

	/* issuer */
	if (gnutls_x509_crt_get_issuer_dn(crt, buf, &bufsz) == GNUTLS_E_SUCCESS) {
		g_autofree gchar *str = fu_strsafe((const gchar *)buf, bufsz);
		fu_x509_certificate_set_issuer(self, str);
	}

	/* subject */
	subject = (gnutls_datum_t *)gnutls_calloc(1, sizeof(gnutls_datum_t));
	if (gnutls_x509_crt_get_subject(crt, &dn) == GNUTLS_E_SUCCESS) {
		g_autofree gchar *str = NULL;
		if (gnutls_x509_dn_get_str(dn, subject) != GNUTLS_E_SUCCESS) {
			g_set_error_literal(error,
					    FWUPD_ERROR,
					    FWUPD_ERROR_INVALID_DATA,
					    "failed to get subject string");
			return FALSE;
		}
		str = fu_strsafe((const gchar *)subject->data, subject->size);
		fu_x509_certificate_set_subject(self, str);
	}

	/* activation_time */
	ts = (gint64)gnutls_x509_crt_get_activation_time(crt);
	if (ts == -1) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "failed to get activation time");
		return FALSE;
	}
	fu_x509_certificate_set_activation_time(self, ts);

	/* key ID */
	rc = gnutls_x509_crt_get_key_id(crt, 0, key_id, &key_idsz);
	if (rc < 0) {
		/* GnuTLS does not yet implement composite ML-DSA (e.g. MLDSA87-ECDSA-P384-SHA512)
		 * as used for PQC Secure Boot, and older GnuTLS releases will not recognize newer
		 * key types; fall back to the SHA-1 fingerprint of the whole certificate rather
		 * than refusing to load the signature list */
		g_debug("failed to get key ID, using certificate fingerprint: %s [%i]",
			gnutls_strerror(rc),
			rc);
		key_idsz = sizeof(key_id);
		rc = gnutls_fingerprint(GNUTLS_DIG_SHA1, &d, key_id, &key_idsz);
		if (rc < 0) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "failed to get key ID: %s [%i]",
				    gnutls_strerror(rc),
				    rc);
			return FALSE;
		}
	}
	for (guint i = 0; i < MIN(sizeof(key_id), key_idsz); i++)
		g_string_append_printf(key_idstr, "%02x", key_id[i]);
	fu_firmware_set_id(firmware, key_idstr->str);

	/* used to verify the signature */
	fu_firmware_set_bytes(firmware, blob);

	/* success */
	return TRUE;
#else
	g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED, "no GnuTLS support");
	return FALSE;
#endif
}

#ifdef HAVE_GNUTLS
static gnutls_x509_crt_t
fu_x509_certificate_import(FuX509Certificate *self, GError **error)
{
	gnutls_datum_t d = {0};
	int rc;
	g_auto(gnutls_x509_crt_t) crt = NULL;
	g_autoptr(GBytes) blob = NULL;

	blob = fu_firmware_get_bytes(FU_FIRMWARE(self), error);
	if (blob == NULL)
		return NULL;
	rc = gnutls_x509_crt_init(&crt);
	if (rc < 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "crt_init: %s [%i]",
			    gnutls_strerror(rc),
			    rc);
		return NULL;
	}
	d.size = g_bytes_get_size(blob);
	d.data = (unsigned char *)g_bytes_get_data(blob, NULL);
	rc = gnutls_x509_crt_import(crt, &d, GNUTLS_X509_FMT_DER);
	if (rc < 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "crt_import: %s [%i]",
			    gnutls_strerror(rc),
			    rc);
		return NULL;
	}
	return g_steal_pointer(&crt);
}
#endif

#ifdef HAVE_GNUTLS
/* create a private key if not already set */
static gboolean
fu_x509_certificate_ensure_privkey(FuX509Certificate *self, GError **error)
{
	int rc;
	g_auto(gnutls_x509_privkey_t) privkey = NULL;

	if (self->privkey != NULL)
		return TRUE;

	/* generate a small private key */
	rc = gnutls_x509_privkey_init(&privkey);
	if (rc < 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "privkey_init: %s [%i]",
			    gnutls_strerror(rc),
			    rc);
		return FALSE;
	}
	rc = gnutls_x509_privkey_generate(privkey,
					  GNUTLS_PK_ECDSA,
					  GNUTLS_CURVE_TO_BITS(GNUTLS_ECC_CURVE_SECP256R1),
					  0);
	if (rc < 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "privkey_generate: %s [%i]",
			    gnutls_strerror(rc),
			    rc);
		return FALSE;
	}

	/* success */
	self->privkey = g_steal_pointer(&privkey);
	return TRUE;
}

/* an unsigned certificate using the private key */
static gnutls_x509_crt_t
fu_x509_certificate_build(FuX509Certificate *self, GError **error)
{
	int rc;
	g_auto(gnutls_x509_crt_t) crt = NULL;

	if (!fu_x509_certificate_ensure_privkey(self, error))
		return NULL;
	rc = gnutls_x509_crt_init(&crt);
	if (rc < 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "crt_init: %s [%i]",
			    gnutls_strerror(rc),
			    rc);
		return NULL;
	}
	rc = gnutls_x509_crt_set_version(crt, 3);
	if (rc < 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "crt_set_version: %s [%i]",
			    gnutls_strerror(rc),
			    rc);
		return NULL;
	}
	if (self->subject != NULL) {
		rc = gnutls_x509_crt_set_dn(crt, self->subject, NULL);
		if (rc < 0) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INTERNAL,
				    "crt_set_dn: %s [%i]",
				    gnutls_strerror(rc),
				    rc);
			return NULL;
		}
	}
	rc = gnutls_x509_crt_set_serial(crt, "\x01", 1);
	if (rc < 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "crt_set_serial: %s [%i]",
			    gnutls_strerror(rc),
			    rc);
		return NULL;
	}
	rc = gnutls_x509_crt_set_activation_time(
	    crt,
	    self->activation_time != NULL ? g_date_time_to_unix(self->activation_time) : 0);
	if (rc < 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "crt_set_activation_time: %s [%i]",
			    gnutls_strerror(rc),
			    rc);
		return NULL;
	}
	rc = gnutls_x509_crt_set_expiration_time(crt, (time_t)-1);
	if (rc < 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "crt_set_expiration_time: %s [%i]",
			    gnutls_strerror(rc),
			    rc);
		return NULL;
	}
	rc = gnutls_x509_crt_set_key(crt, self->privkey);
	if (rc < 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "crt_set_key: %s [%i]",
			    gnutls_strerror(rc),
			    rc);
		return NULL;
	}
	return g_steal_pointer(&crt);
}
#endif

static GByteArray *
fu_x509_certificate_write(FuFirmware *firmware, GError **error)
{
#ifdef HAVE_GNUTLS
	FuX509Certificate *self = FU_X509_CERTIFICATE(firmware);
	int rc;
	g_auto(gnutls_datum_t) d = {0};
	g_auto(gnutls_x509_crt_t) crt = NULL;
	g_auto(gnutls_x509_crt_t) crt_issuer = NULL;
	g_autoptr(GByteArray) buf = NULL;

	/* signed using the issuer, or self-signed */
	crt = fu_x509_certificate_build(self, error);
	if (crt == NULL)
		return NULL;
	if (self->issuer_certificate != NULL) {
		crt_issuer = fu_x509_certificate_build(self->issuer_certificate, error);
		if (crt_issuer == NULL) {
			g_prefix_error_literal(error, "issuer: ");
			return NULL;
		}
		rc = gnutls_x509_crt_sign2(crt,
					   crt_issuer,
					   self->issuer_certificate->privkey,
					   GNUTLS_DIG_SHA256,
					   0);
	} else {
		rc = gnutls_x509_crt_sign2(crt, crt, self->privkey, GNUTLS_DIG_SHA256, 0);
	}
	if (rc < 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "crt_sign2: %s [%i]",
			    gnutls_strerror(rc),
			    rc);
		return NULL;
	}

	/* export as DER */
	rc = gnutls_x509_crt_export2(crt, GNUTLS_X509_FMT_DER, &d);
	if (rc < 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "crt_export2: %s [%i]",
			    gnutls_strerror(rc),
			    rc);
		return NULL;
	}
	buf = g_byte_array_sized_new(d.size);
	g_byte_array_append(buf, d.data, d.size);
	return g_steal_pointer(&buf);
#else
	g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED, "no GnuTLS support");
	return NULL;
#endif
}

/**
 * fu_x509_certificate_set_issuer_certificate:
 * @self: a #FuX509Certificate
 * @issuer_certificate: (nullable): a #FuX509Certificate
 *
 * Sets the certificate used to sign @self when writing, rather than creating a self-signed
 * certificate.
 **/
void
fu_x509_certificate_set_issuer_certificate(FuX509Certificate *self,
					   FuX509Certificate *issuer_certificate)
{
	g_return_if_fail(FU_IS_X509_CERTIFICATE(self));
	g_return_if_fail(issuer_certificate == NULL || FU_IS_X509_CERTIFICATE(issuer_certificate));
	g_set_object(&self->issuer_certificate, issuer_certificate);
}

/**
 * fu_x509_certificate_verify_issuer:
 * @self: a #FuX509Certificate
 * @issuer: a #FuX509Certificate
 * @error: (nullable): optional return location for an error
 *
 * Verifies that @self was issued by @issuer, i.e. that the signature of @self verifies using the
 * public key of @issuer. Both certificates must have been parsed.
 *
 * NOTE: the validity period, the CA basic constraint of @issuer and any unknown critical
 * extensions are not checked.
 *
 * Returns: %TRUE if @self was issued by @issuer
 **/
gboolean
fu_x509_certificate_verify_issuer(FuX509Certificate *self,
				  FuX509Certificate *issuer,
				  GError **error)
{
#ifdef HAVE_GNUTLS
	guint verify = 0;
	int rc;
	g_auto(gnutls_datum_t) d = {0};
	g_auto(gnutls_x509_crt_t) crt = NULL;
	g_auto(gnutls_x509_crt_t) crt_issuer = NULL;

	g_return_val_if_fail(FU_IS_X509_CERTIFICATE(self), FALSE);
	g_return_val_if_fail(FU_IS_X509_CERTIFICATE(issuer), FALSE);
	g_return_val_if_fail(error == NULL || *error == NULL, FALSE);

	crt = fu_x509_certificate_import(self, error);
	if (crt == NULL)
		return FALSE;
	crt_issuer = fu_x509_certificate_import(issuer, error);
	if (crt_issuer == NULL)
		return FALSE;
	rc = gnutls_x509_crt_verify(
	    crt,
	    &crt_issuer,
	    1,
	    GNUTLS_VERIFY_DISABLE_CA_SIGN | GNUTLS_VERIFY_DISABLE_TIME_CHECKS |
		GNUTLS_VERIFY_DISABLE_TRUSTED_TIME_CHECKS | GNUTLS_VERIFY_ALLOW_BROKEN |
		GNUTLS_VERIFY_IGNORE_UNKNOWN_CRIT_EXTENSIONS,
	    &verify);
	if (rc < 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "crt_verify: %s [%i]",
			    gnutls_strerror(rc),
			    rc);
		return FALSE;
	}
	if (verify != 0) {
		rc = gnutls_certificate_verification_status_print(verify, GNUTLS_CRT_X509, &d, 0);
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "not issued by %s: %s",
			    fu_x509_certificate_get_subject(issuer),
			    rc == 0 ? (const gchar *)d.data : "unknown");
		return FALSE;
	}

	/* success */
	return TRUE;
#else
	g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED, "no GnuTLS support");
	return FALSE;
#endif
}

static void
fu_x509_certificate_init(FuX509Certificate *self)
{
}

static void
fu_x509_certificate_finalize(GObject *obj)
{
	FuX509Certificate *self = FU_X509_CERTIFICATE(obj);
	g_free(self->issuer);
	g_free(self->subject);
	if (self->activation_time != NULL)
		g_date_time_unref(self->activation_time);
	if (self->issuer_certificate != NULL)
		g_object_unref(self->issuer_certificate);
#ifdef HAVE_GNUTLS
	if (self->privkey != NULL)
		gnutls_x509_privkey_deinit(self->privkey);
#endif
	G_OBJECT_CLASS(fu_x509_certificate_parent_class)->finalize(obj);
}

static void
fu_x509_certificate_class_init(FuX509CertificateClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS(klass);
	FuFirmwareClass *firmware_class = FU_FIRMWARE_CLASS(klass);
	object_class->finalize = fu_x509_certificate_finalize;
	firmware_class->export = fu_x509_certificate_export;
	firmware_class->parse = fu_x509_certificate_parse;
	firmware_class->write = fu_x509_certificate_write;
	fu_firmware_set_size_max(firmware_class, 1 * FU_MB);
}

/**
 * fu_x509_certificate_new:
 *
 * Creates a new #FuX509Certificate.
 *
 * Returns: (transfer full): object
 **/
FuX509Certificate *
fu_x509_certificate_new(void)
{
	return g_object_new(FU_TYPE_X509_CERTIFICATE, NULL);
}
