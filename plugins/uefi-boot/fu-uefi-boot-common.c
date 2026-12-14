/*
 * Copyright 2020 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#ifdef HAVE_UTSNAME_H
#include <sys/utsname.h>
#endif

#include "fu-uefi-boot-common.h"

const gchar *
fu_uefi_boot_get_efi_arch(void)
{
#ifdef HAVE_UTSNAME_H
	struct utsname name_tmp = {0};
	struct {
		const gchar *arch;
		const gchar *arch_efi;
	} map[] = {
	    {"x86", "ia32"},
	    {"x86_64", "x64"},
	    {"arm", "arm"},
	    {"aarch64", "aa64"},
	    {"loongarch64", "loongarch64"},
	    {"riscv64", "riscv64"},
	};

	if (uname(&name_tmp) < 0)
		return NULL;
	for (guint i = 0; i < G_N_ELEMENTS(map); i++) {
		if (g_strcmp0(name_tmp.machine, map[i].arch) == 0)
			return map[i].arch_efi;
	}
#endif
	return NULL;
}

/* an EFI_CERT_X509_GUID entry in the dbx revokes that certificate, and also anything it signed */
gboolean
fu_uefi_boot_x509_signature_matches_certificate(FuEfiX509Signature *sig, FuX509Certificate *crt)
{
	g_autoptr(FuX509Certificate) crt_revoked = fu_x509_certificate_new();
	g_autoptr(GBytes) blob_crt = NULL;
	g_autoptr(GBytes) blob_sig = NULL;
	g_autoptr(GError) error_local = NULL;

	g_return_val_if_fail(FU_IS_EFI_X509_SIGNATURE(sig), FALSE);
	g_return_val_if_fail(FU_IS_X509_CERTIFICATE(crt), FALSE);

	/* the same certificate, using the exact DER data */
	blob_sig = fu_firmware_get_bytes(FU_FIRMWARE(sig), &error_local);
	if (blob_sig == NULL) {
		g_debug("no revoked certificate data: %s", error_local->message);
		return FALSE;
	}
	blob_crt = fu_firmware_get_bytes(FU_FIRMWARE(crt), &error_local);
	if (blob_crt == NULL) {
		g_debug("no signer certificate data: %s", error_local->message);
		return FALSE;
	}
	if (g_bytes_equal(blob_sig, blob_crt))
		return TRUE;

	/* issued by the revoked certificate, which needs the signature to verify */
	if (!fu_firmware_parse_bytes(FU_FIRMWARE(crt_revoked),
				     blob_sig,
				     0x0,
				     FU_FIRMWARE_PARSE_FLAG_NONE,
				     &error_local)) {
		g_debug("failed to parse revoked certificate: %s", error_local->message);
		return FALSE;
	}
	if (!fu_x509_certificate_verify_issuer(crt, crt_revoked, &error_local)) {
		g_debug("%s", error_local->message);
		return FALSE;
	}
	return TRUE;
}

static gboolean
fu_uefi_boot_signature_list_has_x509(FuEfiSignatureList *siglist)
{
	g_autoptr(GPtrArray) sigs = fu_firmware_get_images(FU_FIRMWARE(siglist));
	for (guint i = 0; i < sigs->len; i++) {
		FuEfiSignature *sig = g_ptr_array_index(sigs, i);
		if (FU_IS_EFI_X509_SIGNATURE(sig))
			return TRUE;
	}
	return FALSE;
}

static gboolean
fu_uefi_boot_x509_signature_validate_certificates(FuEfiX509Signature *sig,
						  GPtrArray *crts,
						  const gchar *fn,
						  GError **error)
{
	for (guint i = 0; i < crts->len; i++) {
		FuX509Certificate *crt = g_ptr_array_index(crts, i);
		if (fu_uefi_boot_x509_signature_matches_certificate(sig, crt)) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NEEDS_USER_ACTION,
				    "%s is signed by [%s] which is revoked by [%s]",
				    fn,
				    fu_x509_certificate_get_subject(crt),
				    fu_efi_x509_signature_get_subject(sig));
			return FALSE;
		}
	}
	return TRUE;
}

static gboolean
fu_uefi_boot_signature_list_validate_pefile(FuEfiSignatureList *siglist,
					    FuPefileFirmware *pefile,
					    const gchar *fn,
					    GError **error)
{
	g_autofree gchar *checksum = NULL;
	g_autoptr(FuFirmware) img = NULL;
	g_autoptr(GError) error_local = NULL;
	g_autoptr(GPtrArray) crts = NULL;
	g_autoptr(GPtrArray) sigs = fu_firmware_get_images(FU_FIRMWARE(siglist));

	/* authenticode signature is present in dbx! */
	checksum = fu_firmware_get_checksum(FU_FIRMWARE(pefile), G_CHECKSUM_SHA256, &error_local);
	if (checksum == NULL) {
		g_debug("failed to get checksum for %s: %s", fn, error_local->message);
	} else {
		g_debug("fn=%s, checksum=%s", fn, checksum);
		img = fu_firmware_get_image_by_checksum(FU_FIRMWARE(siglist), checksum, NULL);
		if (img != NULL) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NEEDS_USER_ACTION,
				    "%s Authenticode checksum [%s] is present in dbx",
				    fn,
				    checksum);
			return FALSE;
		}
	}

	/* signed by a certificate that is going to be revoked */
	if (!fu_uefi_boot_signature_list_has_x509(siglist))
		return TRUE;
	if (!fu_pefile_firmware_get_certificates_complete(pefile)) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "cannot check if the signer of %s is revoked as the Authenticode "
			    "certificate table could not be fully parsed",
			    fn);
		return FALSE;
	}
	crts = fu_pefile_firmware_get_certificates(pefile);
	for (guint i = 0; i < sigs->len; i++) {
		FuEfiSignature *sig = g_ptr_array_index(sigs, i);
		if (!FU_IS_EFI_X509_SIGNATURE(sig))
			continue;
		if (!fu_uefi_boot_x509_signature_validate_certificates(FU_EFI_X509_SIGNATURE(sig),
								       crts,
								       fn,
								       error))
			return FALSE;
	}

	/* success */
	return TRUE;
}

gboolean
fu_uefi_boot_signature_list_validate_filename(FuContext *ctx,
					      FuEfiSignatureList *siglist,
					      const gchar *fn,
					      FuFirmwareParseFlags flags,
					      GError **error)
{
	g_autoptr(FuFirmware) pefile = fu_pefile_firmware_new();
	g_autoptr(GFile) file = g_file_new_for_path(fn);
	g_autoptr(GError) error_local = NULL;

	if (!fu_firmware_parse_file(pefile, file, FU_FIRMWARE_PARSE_FLAG_NONE, &error_local)) {
		g_debug("failed to parse %s: %s", fn, error_local->message);
		return TRUE;
	}
	return fu_uefi_boot_signature_list_validate_pefile(siglist,
							   FU_PEFILE_FIRMWARE(pefile),
							   fn,
							   error);
}

static gboolean
fu_uefi_boot_signature_list_validate_windows_volume(FuContext *ctx,
						    FuEfiSignatureList *siglist,
						    FuVolume *esp,
						    FuFirmwareParseFlags flags,
						    GError **error)
{
	g_autofree gchar *fn = NULL;
	g_autofree gchar *mount_point = NULL;
	g_autoptr(FuVolumeLocker) locker = NULL;

	locker = fu_volume_locker_new(esp, error);
	if (locker == NULL)
		return FALSE;
	mount_point = fu_volume_get_mount_point(esp);
	if (mount_point == NULL)
		return TRUE;
	fn = g_build_filename(mount_point, "EFI", "Microsoft", "Boot", "bootmgfw.efi", NULL);
	if (!g_file_test(fn, G_FILE_TEST_EXISTS))
		return TRUE;
	return fu_uefi_boot_signature_list_validate_filename(ctx, siglist, fn, flags, error);
}

/* the Windows Boot Manager might not be in BootOrder, but could still be chainloaded */
static gboolean
fu_uefi_boot_signature_list_validate_windows(FuContext *ctx,
					     FuEfiSignatureList *siglist,
					     FuFirmwareParseFlags flags,
					     GError **error)
{
	g_autoptr(GPtrArray) volumes = NULL;
	g_autoptr(GError) error_local = NULL;

	volumes = fu_context_get_esp_volumes(ctx, &error_local);
	if (volumes == NULL) {
		g_debug("ignoring Windows Boot Manager check: %s", error_local->message);
		return TRUE;
	}
	for (guint i = 0; i < volumes->len; i++) {
		FuVolume *esp = g_ptr_array_index(volumes, i);
		if (!fu_uefi_boot_signature_list_validate_windows_volume(ctx,
									 siglist,
									 esp,
									 flags,
									 error))
			return FALSE;
	}

	/* success */
	return TRUE;
}

gboolean
fu_uefi_boot_signature_list_validate(FuContext *ctx,
				     FuEfiSignatureList *siglist,
				     FuFirmwareParseFlags flags,
				     GError **error)
{
	g_autoptr(GPtrArray) files = NULL;
	g_autoptr(GError) error_local = NULL;

	files = fu_context_get_esp_files(ctx,
					 FU_CONTEXT_ESP_FILE_FLAG_INCLUDE_FIRST_STAGE |
					     FU_CONTEXT_ESP_FILE_FLAG_INCLUDE_SECOND_STAGE,
					 &error_local);
	if (files == NULL) {
		/* there is no BootOrder in CI */
		if (!g_error_matches(error_local, FWUPD_ERROR, FWUPD_ERROR_NOT_FOUND)) {
			g_propagate_error(error, g_steal_pointer(&error_local));
			return FALSE;
		}
		g_debug("ignoring ESP files: %s", error_local->message);
	}
	for (guint i = 0; files != NULL && i < files->len; i++) {
		FuFirmware *firmware = g_ptr_array_index(files, i);
		if (!FU_IS_PEFILE_FIRMWARE(firmware))
			continue;
		if (!fu_uefi_boot_signature_list_validate_pefile(siglist,
								 FU_PEFILE_FIRMWARE(firmware),
								 fu_firmware_get_filename(firmware),
								 error))
			return FALSE;
	}

	/* revoking a certificate affects more than just the BootOrder */
	if (fu_uefi_boot_signature_list_has_x509(siglist)) {
		if (!fu_uefi_boot_signature_list_validate_windows(ctx, siglist, flags, error))
			return FALSE;
	}

	/* success */
	return TRUE;
}
