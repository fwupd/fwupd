/*
 * Copyright 2026 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-uefi-boot-common.h"
#include "fu-uefi-boot-dbx-crt.h"

/* a db certificate that can be revoked by adding the exact same certificate to the dbx */
struct _FuUefiBootDbxCrt {
	FuDevice parent_instance;
	FuEfiX509Signature *sig; /* from the db */
};

G_DEFINE_TYPE(FuUefiBootDbxCrt, fu_uefi_boot_dbx_crt, FU_TYPE_DEVICE)

/* a single X.509 certificate is typically less than 2kB */
#define FU_UEFI_BOOT_DBX_CRT_DEFAULT_REQUIRED_FREE (4 * FU_KB) /* bytes */

static void
fu_uefi_boot_dbx_crt_to_string(FuDevice *device, guint idt, GString *str)
{
	FuUefiBootDbxCrt *self = FU_UEFI_BOOT_DBX_CRT(device);
	if (self->sig == NULL)
		return;
	fwupd_codec_string_append(str,
				  idt,
				  "Subject",
				  fu_efi_x509_signature_get_subject(self->sig));
}

/* compare the DER data rather than the key ID, which would also match a reissue */
static gboolean
fu_uefi_boot_dbx_crt_signature_equal(FuEfiSignature *sig1, FuEfiSignature *sig2)
{
	g_autoptr(GBytes) blob1 = NULL;
	g_autoptr(GBytes) blob2 = NULL;

	if (fu_efi_signature_get_kind(sig1) != FU_EFI_SIGNATURE_KIND_X509 ||
	    fu_efi_signature_get_kind(sig2) != FU_EFI_SIGNATURE_KIND_X509)
		return FALSE;
	blob1 = fu_firmware_get_bytes(FU_FIRMWARE(sig1), NULL);
	blob2 = fu_firmware_get_bytes(FU_FIRMWARE(sig2), NULL);
	if (blob1 == NULL || blob2 == NULL)
		return FALSE;
	return g_bytes_equal(blob1, blob2);
}

static gboolean
fu_uefi_boot_dbx_crt_siglist_has_signature(FuUefiBootDbxCrt *self, FuFirmware *siglist)
{
	g_autoptr(GPtrArray) sigs = fu_firmware_get_images(siglist);
	for (guint i = 0; i < sigs->len; i++) {
		FuEfiSignature *sig = g_ptr_array_index(sigs, i);
		if (fu_uefi_boot_dbx_crt_signature_equal(sig, FU_EFI_SIGNATURE(self->sig)))
			return TRUE;
	}
	return FALSE;
}

/* the db must contain a newer certificate with the same vendor and name, e.g. Windows UEFI CA
 * 2023 to replace Microsoft Windows Production PCA 2011 -- otherwise the system might not boot */
static gboolean
fu_uefi_boot_dbx_crt_db_has_replacement(FuUefiBootDbxCrt *self, FuFirmware *db)
{
	g_autoptr(GPtrArray) sigs = fu_efi_signature_list_get_newest(FU_EFI_SIGNATURE_LIST(db));
	for (guint i = 0; i < sigs->len; i++) {
		FuEfiSignature *sig = g_ptr_array_index(sigs, i);
		if (fu_uefi_boot_dbx_crt_signature_equal(sig, FU_EFI_SIGNATURE(self->sig)))
			return FALSE;
	}
	return TRUE;
}

static gboolean
fu_uefi_boot_dbx_crt_ensure_version(FuUefiBootDbxCrt *self, GError **error)
{
	FuContext *ctx = fu_device_get_context(FU_DEVICE(self));
	g_autoptr(FuFirmware) dbx = NULL;

	dbx = fu_efivars_get_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_DBX,
						 error);
	if (dbx == NULL)
		return FALSE;
	if (!fu_uefi_boot_dbx_crt_siglist_has_signature(self, dbx)) {
		fu_device_set_version_raw(FU_DEVICE(self), 0);
		return TRUE;
	}

	/* the date of the revocation is set from the quirk file */
	if (!fu_device_build_instance_id_full(FU_DEVICE(self),
					      FU_DEVICE_INSTANCE_FLAG_QUIRKS,
					      error,
					      "UEFI",
					      "CRT",
					      "TYPE",
					      "STATE",
					      NULL))
		return FALSE;
	if (fu_device_get_version_raw(FU_DEVICE(self)) == 0) {
		g_debug("%s is revoked, but no VersionRaw is set",
			fu_efi_x509_signature_get_subject(self->sig));
		fu_device_remove_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_UPDATABLE);
	}

	/* success */
	return TRUE;
}

static gboolean
fu_uefi_boot_dbx_crt_probe(FuDevice *device, GError **error)
{
	FuUefiBootDbxCrt *self = FU_UEFI_BOOT_DBX_CRT(device);
	FuContext *ctx = fu_device_get_context(device);
	const gchar *crt_id;
	const gchar *subject_name;
	const gchar *subject_vendor;
	g_autoptr(FuFirmware) db = NULL;
	g_autoptr(FuFirmware) kek = NULL;
	g_autoptr(GPtrArray) kek_sigs = NULL;

	/* sanity check */
	if (self->sig == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "no certificate");
		return FALSE;
	}
	crt_id = fu_firmware_get_id(FU_FIRMWARE(self->sig));
	subject_name = fu_efi_x509_signature_get_subject_name(self->sig);
	subject_vendor = fu_efi_x509_signature_get_subject_vendor(self->sig);
	if (crt_id == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "no certificate ID");
		return FALSE;
	}
	fu_device_set_logical_id(device, crt_id);

	/* set something plausible, which the quirk can override */
	if (subject_name != NULL) {
		guint64 year = fu_firmware_get_version_raw(FU_FIRMWARE(self->sig));
		if (year != 0) {
			g_autofree gchar *name =
			    g_strdup_printf("%s %u", subject_name, (guint)year);
			fu_device_set_name(device, name);
		} else {
			fu_device_set_name(device, subject_name);
		}
	}
	if (subject_vendor != NULL) {
		fu_device_set_vendor(device, subject_vendor);
		fu_device_build_vendor_id(device, "UEFI", subject_vendor);
	}

	/* the quirk file says which certificates are safe to revoke */
	fu_device_add_instance_strup(device, "CRT", crt_id);
	if (!fu_device_build_instance_id_full(device,
					      FU_DEVICE_INSTANCE_FLAG_QUIRKS,
					      error,
					      "UEFI",
					      "CRT",
					      "TYPE",
					      NULL))
		return FALSE;
	if (!fu_device_has_private_flag(device, FU_UEFI_BOOT_DBX_CRT_FLAG_REVOCABLE)) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "%s is not revocable",
			    fu_efi_x509_signature_get_subject(self->sig));
		return FALSE;
	}

	/* the update payload is signed by the KEK */
	kek = fu_efivars_get_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_KEK,
						 error);
	if (kek == NULL)
		return FALSE;
	kek_sigs = fu_firmware_get_images(kek);
	for (guint i = 0; i < kek_sigs->len; i++) {
		FuEfiSignature *sig = g_ptr_array_index(kek_sigs, i);
		g_autofree gchar *checksum = NULL;

		if (!FU_IS_EFI_X509_SIGNATURE(sig))
			continue;
		checksum = fu_firmware_get_checksum(FU_FIRMWARE(sig), G_CHECKSUM_SHA256, error);
		if (checksum == NULL)
			return FALSE;
		fu_device_add_instance_strup(device, "\\KEK", checksum);
		if (!fu_device_build_instance_id(device, error, "UEFI", "KEK", "CRT", "TYPE", NULL))
			return FALSE;
	}

	/* do not make the system unbootable */
	db = fu_efivars_get_secure_boot_siglist(fu_context_get_efivars(ctx),
						FU_EFI_SECURE_BOOT_SIGLIST_KIND_DB,
						error);
	if (db == NULL)
		return FALSE;
	if (!fu_uefi_boot_dbx_crt_db_has_replacement(self, db)) {
		fu_device_inhibit(device,
				  "no-replacement",
				  "The replacement certificate must be added to the db first");
	}

	/* is this already revoked */
	return fu_uefi_boot_dbx_crt_ensure_version(self, error);
}

static gboolean
fu_uefi_boot_dbx_crt_reload(FuDevice *device, GError **error)
{
	FuUefiBootDbxCrt *self = FU_UEFI_BOOT_DBX_CRT(device);
	return fu_uefi_boot_dbx_crt_ensure_version(self, error);
}

static FuFirmware *
fu_uefi_boot_dbx_crt_prepare_firmware(FuDevice *device,
				      FuInputStream *stream,
				      FuProgress *progress,
				      FuFirmwareParseFlags flags,
				      GError **error)
{
	FuUefiBootDbxCrt *self = FU_UEFI_BOOT_DBX_CRT(device);
	FuContext *ctx = fu_device_get_context(device);
	g_autoptr(FuFirmware) firmware = g_object_new(FU_TYPE_EFI_VARIABLE_AUTHENTICATION2, NULL);

	if (!fu_firmware_parse_stream(firmware, stream, 0x0, flags, error)) {
		g_prefix_error_literal(error, "cannot parse DBX update: ");
		return NULL;
	}

	/* make sure this is the correct payload */
	if (!fu_uefi_boot_dbx_crt_siglist_has_signature(self, firmware)) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_FILE,
			    "DBX update does not revoke %s",
			    fu_efi_x509_signature_get_subject(self->sig));
		return NULL;
	}

	/* nothing in the ESP can be signed by the certificate we are revoking */
	if ((flags & FU_FIRMWARE_PARSE_FLAG_IGNORE_CHECKSUM) == 0) {
		fu_progress_set_status(progress, FWUPD_STATUS_DEVICE_VERIFY);
		if (!fu_uefi_boot_signature_list_validate(ctx,
							  FU_EFI_SIGNATURE_LIST(firmware),
							  flags,
							  error)) {
			g_prefix_error_literal(error,
					       "Blocked executable in the ESP, "
					       "ensure all bootloaders are up to date: ");
			return NULL;
		}
	}

	/* success */
	return g_steal_pointer(&firmware);
}

static gboolean
fu_uefi_boot_dbx_crt_write_firmware(FuDevice *device,
				    FuFirmware *firmware,
				    FuProgress *progress,
				    FwupdInstallFlags install_flags,
				    GError **error)
{
	FuContext *ctx = fu_device_get_context(device);
	fu_progress_set_status(progress, FWUPD_STATUS_DEVICE_WRITE);
	return fu_efivars_set_secure_boot_siglist(fu_context_get_efivars(ctx),
						  FU_EFI_SECURE_BOOT_SIGLIST_KIND_DBX,
						  firmware,
						  error);
}

static void
fu_uefi_boot_dbx_crt_set_progress(FuDevice *device, FuProgress *progress)
{
	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_add_step(progress, FWUPD_STATUS_DECOMPRESSING, 0, "prepare-fw");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 0, "detach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 100, "write");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 0, "attach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_BUSY, 0, "reload");
}

static gchar *
fu_uefi_boot_dbx_crt_convert_version(FuDevice *device, guint64 version_raw)
{
	return fu_version_from_uint64(version_raw, fu_device_get_version_format(device));
}

static void
fu_uefi_boot_dbx_crt_init(FuUefiBootDbxCrt *self)
{
	fu_device_set_physical_id(FU_DEVICE(self), "dbx-crt");
	fu_device_set_summary(FU_DEVICE(self), "UEFI revocation database certificate");
	fu_device_add_protocol(FU_DEVICE(self), "org.uefi.dbx2");
	fu_device_set_version_format(FU_DEVICE(self), FWUPD_VERSION_FORMAT_NUMBER);
	fu_device_set_install_duration(FU_DEVICE(self), 1);
	fu_device_set_firmware_gtype(FU_DEVICE(self), FU_TYPE_EFI_VARIABLE_AUTHENTICATION2);
	fu_device_add_icon(FU_DEVICE(self), FU_DEVICE_ICON_APPLICATION_CERTIFICATE);
	fu_device_set_required_free(FU_DEVICE(self), FU_UEFI_BOOT_DBX_CRT_DEFAULT_REQUIRED_FREE);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_NEEDS_REBOOT);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_ONLY_VERSION_UPGRADE);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_SIGNED_PAYLOAD);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_USABLE_DURING_UPDATE);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_UPDATABLE);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_CAN_EMULATION_TAG);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_AFFECTS_FDE);
	fu_device_add_private_flag(FU_DEVICE(self),
				   FU_DEVICE_PRIVATE_FLAG_REQUIRES_UNLOCK_SECUREBOOT);
	fu_device_add_private_flag(FU_DEVICE(self), FU_DEVICE_PRIVATE_FLAG_HOST_FIRMWARE_CHILD);
	fu_device_add_private_flag(FU_DEVICE(self), FU_DEVICE_PRIVATE_FLAG_PARENT_NAME_PREFIX);
	fu_device_add_instance_str(FU_DEVICE(self), "TYPE", "REVOKE");
	fu_device_add_instance_str(FU_DEVICE(self), "STATE", "REVOKED");
}

static void
fu_uefi_boot_dbx_crt_finalize(GObject *object)
{
	FuUefiBootDbxCrt *self = FU_UEFI_BOOT_DBX_CRT(object);
	if (self->sig != NULL)
		g_object_unref(self->sig);
	G_OBJECT_CLASS(fu_uefi_boot_dbx_crt_parent_class)->finalize(object);
}

static void
fu_uefi_boot_dbx_crt_class_init(FuUefiBootDbxCrtClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS(klass);
	FuDeviceClass *device_class = FU_DEVICE_CLASS(klass);
	object_class->finalize = fu_uefi_boot_dbx_crt_finalize;
	device_class->to_string = fu_uefi_boot_dbx_crt_to_string;
	device_class->probe = fu_uefi_boot_dbx_crt_probe;
	device_class->reload = fu_uefi_boot_dbx_crt_reload;
	device_class->prepare_firmware = fu_uefi_boot_dbx_crt_prepare_firmware;
	device_class->write_firmware = fu_uefi_boot_dbx_crt_write_firmware;
	device_class->set_progress = fu_uefi_boot_dbx_crt_set_progress;
	device_class->convert_version = fu_uefi_boot_dbx_crt_convert_version;
	fu_device_register_private_flag(device_class, FU_UEFI_BOOT_DBX_CRT_FLAG_REVOCABLE);
}

/**
 * fu_uefi_boot_dbx_crt_new:
 * @ctx: a #FuContext
 * @sig: a #FuEfiX509Signature from the db
 *
 * Creates a device that can revoke the db certificate by adding it to the dbx.
 *
 * Returns: (transfer full): a #FuDevice
 **/
FuDevice *
fu_uefi_boot_dbx_crt_new(FuContext *ctx, FuEfiX509Signature *sig)
{
	FuUefiBootDbxCrt *self;

	g_return_val_if_fail(FU_IS_CONTEXT(ctx), NULL);
	g_return_val_if_fail(FU_IS_EFI_X509_SIGNATURE(sig), NULL);

	self = g_object_new(FU_TYPE_UEFI_BOOT_DBX_CRT, "context", ctx, NULL);
	self->sig = g_object_ref(sig);
	return FU_DEVICE(self);
}
