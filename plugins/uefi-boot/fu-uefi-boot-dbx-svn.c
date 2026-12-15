/*
 * Copyright 2026 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-uefi-boot-common.h"
#include "fu-uefi-boot-dbx-device.h"
#include "fu-uefi-boot-dbx-svn.h"

struct _FuUefiBootDbxSvn {
	FuDevice parent_instance;
};

G_DEFINE_TYPE(FuUefiBootDbxSvn, fu_uefi_boot_dbx_svn, FU_TYPE_DEVICE)

static FuFirmware *
fu_uefi_boot_dbx_svn_prepare_firmware(FuDevice *device,
				      FuInputStream *stream,
				      FuProgress *progress,
				      FuFirmwareParseFlags flags,
				      GError **error)
{
	FuContext *ctx = fu_device_get_context(device);
	g_autoptr(FuFirmware) firmware = g_object_new(FU_TYPE_EFI_VARIABLE_AUTHENTICATION2, NULL);

	if (!fu_firmware_parse_stream(firmware, stream, 0x0, flags, error)) {
		g_prefix_error_literal(error, "cannot parse DBX update: ");
		return NULL;
	}

	/* the payload is appended to the dbx, so use the same checks as the parent device */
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
fu_uefi_boot_dbx_svn_write_firmware(FuDevice *device,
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

static gboolean
fu_uefi_boot_dbx_svn_probe(FuDevice *device, GError **error)
{
	FuUefiBootDbxSvn *self = FU_UEFI_BOOT_DBX_SVN(device);
	FuContext *ctx = fu_device_get_context(FU_DEVICE(self));
	gboolean found = FALSE;
	g_autoptr(FuFirmware) db = NULL;
	g_autoptr(FuFirmware) dbx = NULL;
	g_autoptr(FuFirmware) kek = NULL;
	g_autoptr(GPtrArray) db_sigs = NULL;
	g_autoptr(GPtrArray) dbx_sigs = NULL;
	g_autoptr(GPtrArray) kek_sigs = NULL;

	/* SVN is Microsoft-specific, so only continue if the db has a Microsoft certificate */
	db = fu_efivars_get_secure_boot_siglist(fu_context_get_efivars(ctx),
						FU_EFI_SECURE_BOOT_SIGLIST_KIND_DB,
						error);
	if (db == NULL)
		return FALSE;
	db_sigs = fu_firmware_get_images(db);
	for (guint i = 0; i < db_sigs->len; i++) {
		FuEfiSignature *sig = g_ptr_array_index(db_sigs, i);

		if (!FU_IS_EFI_X509_SIGNATURE(sig))
			continue;
		if (g_strcmp0(fu_efi_x509_signature_get_subject_vendor(FU_EFI_X509_SIGNATURE(sig)),
			      "Microsoft") == 0) {
			found = TRUE;
			break;
		}
	}
	if (!found) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "no Microsoft db certs");
		return FALSE;
	}

	/* the dbx update has to be signed by a certificate in the KEK */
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
		fu_device_add_instance_strup(FU_DEVICE(self), "\\CRT", checksum);
		fu_device_build_instance_id(FU_DEVICE(self),
					    NULL,
					    "UEFI",
					    "CRT",
					    "ARCH",
					    "TYPE",
					    NULL);
	}

	/* find the existing SVNs */
	dbx = fu_efivars_get_secure_boot_siglist(fu_context_get_efivars(ctx),
						 FU_EFI_SECURE_BOOT_SIGLIST_KIND_DBX,
						 error);
	if (dbx == NULL)
		return FALSE;
	dbx_sigs = fu_firmware_get_images(dbx);
	fu_device_set_version_raw(FU_DEVICE(self), 0);
	for (guint i = 0; i < dbx_sigs->len; i++) {
		FuEfiSignature *sig = g_ptr_array_index(dbx_sigs, i);
		g_autofree gchar *checksum = NULL;
		g_autoptr(GBytes) blob = NULL;

		if (fu_efi_signature_get_kind(sig) != FU_EFI_SIGNATURE_KIND_SVN)
			continue;

		/* only releases matching an installed SVN can set the version from metadata, and
		 * like the other dbx entries, the SVN is *literally* the fake SHA256 hash */
		blob = fu_firmware_get_bytes(FU_FIRMWARE(sig), error);
		if (blob == NULL)
			return FALSE;
		checksum = fu_bytes_to_string(blob);
		fu_device_add_checksum(FU_DEVICE(self), checksum);

		/* for operating offline */
		fu_device_add_instance_strup(FU_DEVICE(self),
					     "\\OWNER",
					     fu_efi_signature_get_owner(sig));
		fu_device_add_instance_strup(FU_DEVICE(self),
					     "\\SVN",
					     fu_efi_signature_get_svn_guid(sig));
		fu_device_add_instance_strup(FU_DEVICE(self),
					     "\\VER",
					     fu_firmware_get_version(FU_FIRMWARE(sig)));
		fu_device_build_instance_id_full(FU_DEVICE(self),
						 FU_DEVICE_INSTANCE_FLAG_QUIRKS,
						 NULL,
						 "UEFI",
						 "OWNER",
						 "SVN",
						 "VER",
						 NULL);
	}

	/* success */
	return TRUE;
}

static void
fu_uefi_boot_dbx_svn_set_progress(FuDevice *device, FuProgress *progress)
{
	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_add_step(progress, FWUPD_STATUS_DECOMPRESSING, 0, "prepare-fw");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 0, "detach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 100, "write");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 0, "attach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_BUSY, 0, "reload");
}

static void
fu_uefi_boot_dbx_svn_set_version_raw(FuDevice *device, guint64 *version_raw)
{
	*version_raw = MAX(*version_raw, fu_device_get_version_raw(device));
}

static gchar *
fu_uefi_boot_dbx_svn_convert_version(FuDevice *device, guint64 version_raw)
{
	return fu_version_from_uint64(version_raw, fu_device_get_version_format(device));
}

static void
fu_uefi_boot_dbx_svn_init(FuUefiBootDbxSvn *self)
{
	fu_device_set_physical_id(FU_DEVICE(self), "dbx-svn");
	fu_device_set_name(FU_DEVICE(self), "SVN");
	fu_device_set_summary(FU_DEVICE(self), "UEFI revocation database");
	fu_device_add_protocol(FU_DEVICE(self), "org.uefi.dbx2");
	fu_device_set_version_format(FU_DEVICE(self), FWUPD_VERSION_FORMAT_NUMBER);
	fu_device_set_install_duration(FU_DEVICE(self), 1);
	fu_device_set_firmware_gtype(FU_DEVICE(self), FU_TYPE_EFI_VARIABLE_AUTHENTICATION2);
	fu_device_set_proxy_gtype(FU_DEVICE(self), FU_TYPE_UEFI_DEVICE);
	fu_device_add_icon(FU_DEVICE(self), FU_DEVICE_ICON_APPLICATION_CERTIFICATE);
	fu_device_set_required_free(FU_DEVICE(self), FU_UEFI_BOOT_DBX_DEFAULT_REQUIRED_FREE);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_NEEDS_REBOOT);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_ONLY_VERSION_UPGRADE);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_SIGNED_PAYLOAD);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_USABLE_DURING_UPDATE);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_UPDATABLE);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_CAN_EMULATION_TAG);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_AFFECTS_FDE);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_INTERNAL);
	fu_device_add_private_flag(FU_DEVICE(self),
				   FU_DEVICE_PRIVATE_FLAG_REQUIRES_UNLOCK_SECUREBOOT);
	fu_device_add_private_flag(FU_DEVICE(self), FU_DEVICE_PRIVATE_FLAG_MD_ONLY_CHECKSUM);
	fu_device_add_private_flag(FU_DEVICE(self), FU_DEVICE_PRIVATE_FLAG_MD_SET_VERSION_RAW);
	fu_device_add_private_flag(FU_DEVICE(self), FU_DEVICE_PRIVATE_FLAG_INHIBIT_CHILDREN);
	fu_device_add_private_flag(FU_DEVICE(self), FU_DEVICE_PRIVATE_FLAG_PARENT_NAME_PREFIX);
	fu_device_add_instance_strup(FU_DEVICE(self), "ARCH", fu_uefi_boot_get_efi_arch());
	fu_device_add_instance_strup(FU_DEVICE(self), "TYPE", "SVN");
}

static void
fu_uefi_boot_dbx_svn_class_init(FuUefiBootDbxSvnClass *klass)
{
	FuDeviceClass *device_class = FU_DEVICE_CLASS(klass);
	device_class->probe = fu_uefi_boot_dbx_svn_probe;
	device_class->prepare_firmware = fu_uefi_boot_dbx_svn_prepare_firmware;
	device_class->write_firmware = fu_uefi_boot_dbx_svn_write_firmware;
	device_class->set_progress = fu_uefi_boot_dbx_svn_set_progress;
	device_class->convert_version = fu_uefi_boot_dbx_svn_convert_version;
	device_class->set_version_raw = fu_uefi_boot_dbx_svn_set_version_raw;
}

FuDevice *
fu_uefi_boot_dbx_svn_new(FuContext *ctx)
{
	return g_object_new(FU_TYPE_UEFI_BOOT_DBX_SVN, "context", ctx, NULL);
}
