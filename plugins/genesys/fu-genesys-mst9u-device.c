/*
 * Copyright 2026 Michal Formanek <michformanek@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-genesys-common.h"
#include "fu-genesys-mst9u-device.h"
#include "fu-genesys-scaler-firmware.h"
#include "fu-genesys-struct.h"

#define GENESYS_MST9U_CMD_DDCCI_PANEL_REV 0x02

/*
 * MST9U dual-bank layout, from HP HPFwUpdate.exe and a flash dump of an HP U28: each 2 MiB bank
 * starts with a copy of sBoot that is never rewritten, then FuStructGenesysScalerBankInfo; sBoot
 * boots the bank with the higher version, and the end of each bank holds data the update must not
 * touch, e.g. MSTAR_SECURE_STORE at 0x3FE000
 */
#define GENESYS_MST9U_BANK_SIZE		 (2 * FU_MB)
#define GENESYS_MST9U_BANK_SBOOT_SIZE	 0x20000
#define GENESYS_MST9U_BANK_MARKER_OFFSET 0x1FFE0
#define GENESYS_MST9U_BANK_INFO_OFFSET	 0x20000
#define GENESYS_MST9U_BANK_IMAGE_MAX	 0x1F0000
#define GENESYS_MST9U_SIGNATURE_SIZE	 0x100
#define GENESYS_MST9U_SIGNATURE_DELTA	 4 /* signature_offset is 4 bytes short */
#define GENESYS_MST9U_PANEL_TYPE_SIZE	 3 /* "IIM" in "IIM251" */

typedef struct {
	guint32 addr;
	gboolean has_marker; /* in the sBoot copy, which the update cannot repair */
	guint32 version;     /* 0 if the bank holds no valid image */
	guint32 image_size;  /* code, signature and public-key */
} FuGenesysMst9uBank;

struct _FuGenesysMst9uDevice {
	FuGenesysScalerDevice parent_instance;
	FuGenesysPublicKey public_key; /* read from the active bank */
	guint32 sector_size;
	guint32 page_size;
};

G_DEFINE_TYPE(FuGenesysMst9uDevice, fu_genesys_mst9u_device, FU_TYPE_GENESYS_SCALER_DEVICE)

static gboolean
fu_genesys_mst9u_device_check_flash_id(FuGenesysMst9uDevice *self, GError **error)
{
	guint32 flash_id = 0;
	guint32 flash_id_quirk =
	    fu_genesys_scaler_device_get_cfi_flash_id(FU_GENESYS_SCALER_DEVICE(self));

	if (!fu_genesys_scaler_device_read_flash_id(FU_GENESYS_SCALER_DEVICE(self),
						    &flash_id,
						    error))
		return FALSE;
	if (flash_id != flash_id_quirk) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "flash ID is 0x%06x, expected 0x%06x",
			    flash_id,
			    flash_id_quirk);
		return FALSE;
	}

	/* success */
	return TRUE;
}

/* the bank HP HPFwUpdate.exe writes: the older one, or bank B when both are the same */
guint
fu_genesys_mst9u_device_write_bank(guint32 version_a, guint32 version_b)
{
	return version_a < version_b ? 0 : 1;
}

/* the same rules for a bank in flash and for an image about to be written */
static gboolean
fu_genesys_mst9u_device_parse_bank_info(const guint8 *buf,
					gsize bufsz,
					gsize offset,
					guint32 *version,
					guint32 *image_size,
					GError **error)
{
	guint64 tmp = 0;
	guint64 signature_start;
	g_autofree gchar *panel_rev = NULL;
	g_autoptr(FuStructGenesysScalerBankInfo) st = NULL;

	st = fu_struct_genesys_scaler_bank_info_parse(buf, bufsz, offset, error);
	if (st == NULL)
		return FALSE;
	panel_rev = fu_struct_genesys_scaler_bank_info_get_panel_rev(st);
	if (panel_rev == NULL || strlen(panel_rev) <= GENESYS_MST9U_PANEL_TYPE_SIZE) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "no panel revision");
		return FALSE;
	}
	if (!fu_strtoull(panel_rev + GENESYS_MST9U_PANEL_TYPE_SIZE,
			 &tmp,
			 1,
			 G_MAXUINT32,
			 FU_INTEGER_BASE_10,
			 error)) {
		g_prefix_error(error, "invalid panel revision %s: ", panel_rev);
		return FALSE;
	}

	/* the signature follows the bank info, and the key follows the signature */
	signature_start = (guint64)fu_struct_genesys_scaler_bank_info_get_signature_offset(st) +
			  GENESYS_MST9U_SIGNATURE_DELTA;
	if (signature_start <
		GENESYS_MST9U_BANK_INFO_OFFSET + FU_STRUCT_GENESYS_SCALER_BANK_INFO_SIZE ||
	    signature_start + GENESYS_MST9U_SIGNATURE_SIZE + sizeof(FuGenesysPublicKey) >
		GENESYS_MST9U_BANK_IMAGE_MAX) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "invalid signature offset 0x%x",
			    (guint)signature_start);
		return FALSE;
	}
	*version = tmp;
	*image_size = signature_start + GENESYS_MST9U_SIGNATURE_SIZE + sizeof(FuGenesysPublicKey);
	return TRUE;
}

static gboolean
fu_genesys_mst9u_device_read_bank(FuGenesysMst9uDevice *self,
				  guint32 addr,
				  FuGenesysMst9uBank *bank,
				  GError **error)
{
	guint8 buf[GENESYS_MST9U_BANK_INFO_OFFSET - GENESYS_MST9U_BANK_MARKER_OFFSET +
		   FU_STRUCT_GENESYS_SCALER_BANK_INFO_SIZE] = {0};
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GError) error_local = NULL;

	bank->addr = addr;
	bank->has_marker = FALSE;
	bank->version = 0;
	bank->image_size = 0;
	if (!fu_genesys_scaler_device_read_flash(FU_GENESYS_SCALER_DEVICE(self),
						 addr + GENESYS_MST9U_BANK_MARKER_OFFSET,
						 buf,
						 sizeof(buf),
						 progress,
						 error))
		return FALSE;
	if (!fu_struct_genesys_scaler_bank_marker_validate(buf, sizeof(buf), 0x0, &error_local)) {
		g_info("no sBoot marker in bank at 0x%06x: %s", addr, error_local->message);
		return TRUE;
	}
	bank->has_marker = TRUE;

	/* an interrupted update leaves the bank info erased, so the bank counts as the oldest */
	if (!fu_genesys_mst9u_device_parse_bank_info(buf,
						     sizeof(buf),
						     GENESYS_MST9U_BANK_INFO_OFFSET -
							 GENESYS_MST9U_BANK_MARKER_OFFSET,
						     &bank->version,
						     &bank->image_size,
						     &error_local)) {
		g_info("no valid image in bank at 0x%06x: %s", addr, error_local->message);
		bank->version = 0;
		bank->image_size = 0;
		return TRUE;
	}
	g_info("bank at 0x%06x has version %u, image size 0x%x",
	       addr,
	       bank->version,
	       bank->image_size);

	/* success */
	return TRUE;
}

static gboolean
fu_genesys_mst9u_device_read_banks(FuGenesysMst9uDevice *self,
				   FuGenesysMst9uBank *banks,
				   GError **error)
{
	for (guint i = 0; i < 2; i++) {
		if (!fu_genesys_mst9u_device_read_bank(self,
						       i * GENESYS_MST9U_BANK_SIZE,
						       &banks[i],
						       error))
			return FALSE;
	}
	return TRUE;
}

/* MST9U firmware older than IIM251 does not answer the public-key request, so read the image */
/* the panel revision the probe read over DDC/CI, i.e. of the image that runs now */
static gboolean
fu_genesys_mst9u_device_get_running(FuGenesysMst9uDevice *self, guint32 *running, GError **error)
{
	const gchar *version = fu_device_get_version(FU_DEVICE(self));
	guint64 tmp = 0;

	if (version == NULL || strlen(version) <= GENESYS_MST9U_PANEL_TYPE_SIZE) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_FOUND,
				    "no running panel revision");
		return FALSE;
	}
	if (!fu_strtoull(version + GENESYS_MST9U_PANEL_TYPE_SIZE,
			 &tmp,
			 1,
			 G_MAXUINT32,
			 FU_INTEGER_BASE_10,
			 error))
		return FALSE;
	*running = tmp;
	return TRUE;
}

/*
 * the bank that runs now: the one holding the running panel revision, or, when both do, either
 * of them only if they hold the same image; -1 when it cannot be told before a power cycle
 */
gint
fu_genesys_mst9u_device_running_bank(guint32 version_a,
				     guint32 version_b,
				     guint32 running,
				     gboolean same_image)
{
	if (version_a == running && version_b == running)
		return same_image ? 0 : -1;
	if (version_a == running)
		return 0;
	if (version_b == running)
		return 1;
	return -1;
}

/* whether both banks hold the same bytes from @offset to the end of their images */
static gboolean
fu_genesys_mst9u_device_banks_match(FuGenesysMst9uDevice *self,
				    const FuGenesysMst9uBank *banks,
				    guint32 offset,
				    gboolean *match,
				    GError **error)
{
	g_autofree guint8 *buf_a = NULL;
	g_autofree guint8 *buf_b = NULL;
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);

	*match = FALSE;
	if (banks[0].image_size != banks[1].image_size || banks[0].image_size <= offset)
		return TRUE;
	buf_a = g_malloc0(banks[0].image_size - offset);
	buf_b = g_malloc0(banks[1].image_size - offset);
	if (!fu_genesys_scaler_device_read_flash(FU_GENESYS_SCALER_DEVICE(self),
						 banks[0].addr + offset,
						 buf_a,
						 banks[0].image_size - offset,
						 progress,
						 error))
		return FALSE;
	fu_progress_reset(progress);
	if (!fu_genesys_scaler_device_read_flash(FU_GENESYS_SCALER_DEVICE(self),
						 banks[1].addr + offset,
						 buf_b,
						 banks[1].image_size - offset,
						 progress,
						 error))
		return FALSE;
	*match = memcmp(buf_a, buf_b, banks[0].image_size - offset) == 0;
	return TRUE;
}

static gboolean
fu_genesys_mst9u_device_read_public_key(FuGenesysMst9uDevice *self,
					const FuGenesysMst9uBank *bank,
					GError **error)
{
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);

	if (bank->version == 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_FOUND,
			    "no valid image in bank at 0x%06x",
			    bank->addr);
		return FALSE;
	}
	if (!fu_genesys_scaler_device_read_flash(FU_GENESYS_SCALER_DEVICE(self),
						 bank->addr + bank->image_size -
						     sizeof(self->public_key),
						 (guint8 *)&self->public_key,
						 sizeof(self->public_key),
						 progress,
						 error))
		return FALSE;
	fu_genesys_scaler_firmware_xor_mstar((guint8 *)&self->public_key, sizeof(self->public_key));
	if (memcmp(self->public_key.N, "N = ", 4) != 0 ||
	    memcmp(self->public_key.E, "E = ", 4) != 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_SIGNATURE_INVALID,
			    "invalid public-key in bank at 0x%06x",
			    bank->addr);
		return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_genesys_mst9u_device_write_bank_sector(FuGenesysMst9uDevice *self,
					  const FuGenesysMst9uBank *bank,
					  guint32 addr,
					  const guint8 *data,
					  GError **error)
{
	g_autofree guint8 *buf = g_malloc0(self->sector_size);
	g_autoptr(FuProgress) progress = fu_progress_new(G_STRLOC);
	g_autoptr(GPtrArray) chunks = NULL;

	/* never touch sBoot or the data after the image */
	if (addr < bank->addr + GENESYS_MST9U_BANK_SBOOT_SIZE ||
	    addr + self->sector_size > bank->addr + GENESYS_MST9U_BANK_IMAGE_MAX ||
	    addr % self->sector_size != 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "refusing to write 0x%06x outside bank at 0x%06x",
			    addr,
			    bank->addr);
		return FALSE;
	}

	if (!fu_genesys_scaler_device_read_flash(FU_GENESYS_SCALER_DEVICE(self),
						 addr,
						 buf,
						 self->sector_size,
						 progress,
						 error))
		return FALSE;
	if (data != NULL && memcmp(buf, data, self->sector_size) == 0)
		return TRUE;
	for (guint i = 0; i < self->sector_size; i++) {
		if (buf[i] == 0xff)
			continue;
		if (!fu_genesys_scaler_device_flash_control_sector_erase(
			FU_GENESYS_SCALER_DEVICE(self),
			addr,
			error))
			return FALSE;
		fu_progress_reset(progress);
		if (!fu_genesys_scaler_device_read_flash(FU_GENESYS_SCALER_DEVICE(self),
							 addr,
							 buf,
							 self->sector_size,
							 progress,
							 error))
			return FALSE;
		for (guint j = 0; j < self->sector_size; j++) {
			if (buf[j] != 0xff) {
				g_set_error(error,
					    FWUPD_ERROR,
					    FWUPD_ERROR_WRITE,
					    "blank check failed at 0x%06x",
					    addr + j);
				return FALSE;
			}
		}
		break;
	}
	if (data == NULL)
		return TRUE;

	/* program the pages last to first, and check the rest of the sector before the first
	 * page: the first page of the bank info sector holds the revision, so a write that is
	 * interrupted or reads back wrong leaves the bank without a version, and the next attempt
	 * writes the same bank again instead of the only complete one */
	chunks = fu_chunk_array_new(data, self->sector_size, addr, 0, self->page_size, error);
	if (chunks == NULL)
		return FALSE;
	fu_progress_reset(progress);
	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_set_steps(progress, chunks->len + 1);
	for (guint i = chunks->len; i > 0; i--) {
		FuChunk *chk = g_ptr_array_index(chunks, i - 1);
		if (i == 1) {
			if (!fu_genesys_scaler_device_read_flash(FU_GENESYS_SCALER_DEVICE(self),
								 addr,
								 buf,
								 self->sector_size,
								 fu_progress_get_child(progress),
								 error))
				return FALSE;
			if (!fu_memcmp_safe(buf,
					    self->sector_size,
					    self->page_size,
					    data,
					    self->sector_size,
					    self->page_size,
					    self->sector_size - self->page_size,
					    error))
				return FALSE;
			fu_progress_step_done(progress);
		}
		if (!fu_genesys_scaler_device_flash_control_page_program(
			FU_GENESYS_SCALER_DEVICE(self),
			fu_chunk_get_address(chk),
			fu_chunk_get_data(chk),
			fu_chunk_get_data_sz(chk),
			fu_progress_get_child(progress),
			error))
			return FALSE;
		fu_progress_step_done(progress);
	}
	fu_progress_reset(progress);
	if (!fu_genesys_scaler_device_read_flash(FU_GENESYS_SCALER_DEVICE(self),
						 addr,
						 buf,
						 self->sector_size,
						 progress,
						 error))
		return FALSE;
	return fu_memcmp_safe(buf,
			      self->sector_size,
			      0x0,
			      data,
			      self->sector_size,
			      0x0,
			      self->sector_size,
			      error);
}

static gboolean
fu_genesys_mst9u_device_check_payload(const guint8 *data,
				      gsize datasz,
				      guint32 *version,
				      GError **error)
{
	guint32 image_size = 0;

	if (!fu_struct_genesys_scaler_bank_marker_validate(data,
							   datasz,
							   GENESYS_MST9U_BANK_MARKER_OFFSET,
							   error))
		return FALSE;
	if (!fu_genesys_mst9u_device_parse_bank_info(data,
						     datasz,
						     GENESYS_MST9U_BANK_INFO_OFFSET,
						     version,
						     &image_size,
						     error))
		return FALSE;
	if (image_size != datasz) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_FILE,
			    "image info says size 0x%x, got 0x%x",
			    image_size,
			    (guint)datasz);
		return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_genesys_mst9u_device_write_firmware(FuDevice *device,
				       FuFirmware *firmware,
				       FuProgress *progress,
				       FwupdInstallFlags flags,
				       GError **error)
{
	FuGenesysMst9uDevice *self = FU_GENESYS_MST9U_DEVICE(device);
	FuGenesysMst9uBank banks[2] = {0};
	const FuGenesysMst9uBank *target;
	const FuGenesysMst9uBank *active;
	const guint8 *data;
	gsize datasz = 0;
	gsize bufsz;
	guint32 info_addr;
	gboolean same_image = FALSE;
	gint running_idx;
	guint32 version = 0;
	guint32 running = 0;
	g_autofree guint8 *buf = NULL;
	g_autofree guint8 *buf_verify = NULL;
	g_autoptr(FuFirmware) firmware_mtk = NULL;
	g_autoptr(FwupdRequest) request = fwupd_request_new();
	g_autoptr(GBytes) blob_payload = NULL;
	g_autoptr(GBytes) blob_public_key = NULL;

	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_READ, 1, "check");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 79, NULL);
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_VERIFY, 20, NULL);

	firmware_mtk =
	    fu_firmware_get_image_by_id(firmware, FU_GENESYS_SCALER_FIRMWARE_ID_MTK, NULL);
	if (firmware_mtk == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_FILE,
				    "MST9U needs an image with MTK_RSA_HEADER");
		return FALSE;
	}
	blob_payload = fu_firmware_get_image_by_id_bytes(firmware, FU_FIRMWARE_ID_PAYLOAD, error);
	if (blob_payload == NULL)
		return FALSE;
	data = g_bytes_get_data(blob_payload, &datasz);
	if (!fu_genesys_mst9u_device_check_payload(data, datasz, &version, error))
		return FALSE;

	/* pick the bank and check the image is signed with the key the device already has */
	if (!fu_genesys_mst9u_device_check_flash_id(self, error))
		return FALSE;
	if (!fu_genesys_mst9u_device_read_banks(self, banks, error))
		return FALSE;
	target = &banks[fu_genesys_mst9u_device_write_bank(banks[0].version, banks[1].version)];
	active = target == &banks[0] ? &banks[1] : &banks[0];
	if (!fu_genesys_mst9u_device_get_running(self, &running, error))
		return FALSE;
	if (banks[0].version == running && banks[1].version == running) {
		/* the write never touches sBoot, so only the rest has to match */
		if (!fu_genesys_mst9u_device_banks_match(self,
							 banks,
							 GENESYS_MST9U_BANK_SBOOT_SIZE,
							 &same_image,
							 error))
			return FALSE;
	}
	running_idx = fu_genesys_mst9u_device_running_bank(banks[0].version,
							   banks[1].version,
							   running,
							   same_image);
	if (running_idx < 0 && banks[0].version == running && banks[1].version == running) {
		g_set_error(
		    error,
		    FWUPD_ERROR,
		    FWUPD_ERROR_NOT_SUPPORTED,
		    "both banks hold panel revision %u with different images, so the running "
		    "one cannot be told apart",
		    running);
		return FALSE;
	}
	/* when both banks hold the same image, either one may be rewritten */
	if (!same_image && running_idx == (target == &banks[0] ? 0 : 1)) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "bank at 0x%06x still runs, power-cycle the monitor to start the image "
			    "in the other bank before updating again",
			    target->addr);
		return FALSE;
	}
	if (!target->has_marker) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "bank at 0x%06x has no sBoot marker, refusing to write it",
			    target->addr);
		return FALSE;
	}
	if (version < active->version) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "panel revision %u is older than %u in the other bank, and sBoot only "
			    "boots the newer one",
			    version,
			    active->version);
		return FALSE;
	}
	if (!fu_genesys_mst9u_device_read_public_key(self, active, error))
		return FALSE;
	blob_public_key =
	    fu_firmware_get_image_by_id_bytes(firmware, FU_FIRMWARE_ID_SIGNATURE, error);
	if (blob_public_key == NULL)
		return FALSE;
	if (g_bytes_get_size(blob_public_key) != sizeof(self->public_key) ||
	    memcmp(g_bytes_get_data(blob_public_key, NULL),
		   &self->public_key,
		   sizeof(self->public_key)) != 0) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_SIGNATURE_INVALID,
				    "mismatch public-key");
		return FALSE;
	}
	g_info("writing bank at 0x%06x, keeping bank at 0x%06x", target->addr, active->addr);
	fu_progress_step_done(progress);

	/* pad to whole sectors */
	bufsz = (datasz + self->sector_size - 1) / self->sector_size * self->sector_size;
	buf = g_malloc(bufsz);
	memset(buf, 0xff, bufsz);
	memcpy(buf, data, datasz); /* nocheck:blocked */

	/* invalidate the bank first and validate it last, so sBoot never boots a partial image */
	info_addr = target->addr + GENESYS_MST9U_BANK_INFO_OFFSET;
	if (!fu_genesys_mst9u_device_write_bank_sector(self, target, info_addr, NULL, error))
		return FALSE;
	fu_progress_set_percentage_full(fu_progress_get_child(progress), 0, bufsz);
	for (gsize off = GENESYS_MST9U_BANK_SBOOT_SIZE; off < bufsz; off += self->sector_size) {
		if (target->addr + off == info_addr)
			continue;
		if (!fu_genesys_mst9u_device_write_bank_sector(self,
							       target,
							       target->addr + off,
							       buf + off,
							       error))
			return FALSE;
		fu_progress_set_percentage_full(fu_progress_get_child(progress), off, bufsz);
	}
	if (!fu_genesys_mst9u_device_write_bank_sector(self,
						       target,
						       info_addr,
						       buf + GENESYS_MST9U_BANK_INFO_OFFSET,
						       error))
		return FALSE;
	fu_progress_step_done(progress);

	/* read back everything that was written */
	buf_verify = g_malloc0(bufsz);
	if (!fu_genesys_scaler_device_read_flash(FU_GENESYS_SCALER_DEVICE(self),
						 target->addr + GENESYS_MST9U_BANK_SBOOT_SIZE,
						 buf_verify,
						 bufsz - GENESYS_MST9U_BANK_SBOOT_SIZE,
						 fu_progress_get_child(progress),
						 error))
		return FALSE;
	if (!fu_memcmp_safe(buf_verify,
			    bufsz,
			    0x0,
			    buf,
			    bufsz,
			    GENESYS_MST9U_BANK_SBOOT_SIZE,
			    bufsz - GENESYS_MST9U_BANK_SBOOT_SIZE,
			    error))
		return FALSE;
	fu_progress_step_done(progress);

	/* sBoot picks the bank, and the panel revision changes, only on the next power-on */
	fwupd_request_set_kind(request, FWUPD_REQUEST_KIND_POST);
	fwupd_request_set_id(request, FWUPD_REQUEST_ID_REPLUG_POWER);
	fwupd_request_add_flag(request, FWUPD_REQUEST_FLAG_ALLOW_GENERIC_MESSAGE);
	if (!fu_device_emit_request(FU_DEVICE(self), request, progress, error))
		return FALSE;

	/* success */
	return TRUE;
}

/* the image sBoot is running, which is the bank an update would not write */
static FuFirmware *
fu_genesys_mst9u_device_read_firmware(FuDevice *device, FuProgress *progress, GError **error)
{
	FuGenesysMst9uDevice *self = FU_GENESYS_MST9U_DEVICE(device);
	FuGenesysMst9uBank banks[2] = {0};
	const FuGenesysMst9uBank *active;
	gboolean same_image = FALSE;
	gint idx;
	guint32 running = 0;
	g_autofree guint8 *buf = NULL;
	g_autofree gchar *guid = NULL;
	g_autoptr(FuDeviceLocker) locker = NULL;
	g_autoptr(GBytes) blob = NULL;

	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_BUSY, 1, "detach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_READ, 99, NULL);

	if (!fu_genesys_mst9u_device_get_running(self, &running, error))
		return NULL;

	locker = fu_device_locker_new_full(device,
					   (FuDeviceLockerFunc)fu_device_detach,
					   (FuDeviceLockerFunc)fu_device_attach,
					   error);
	if (locker == NULL)
		return NULL;
	if (!fu_genesys_mst9u_device_check_flash_id(self, error))
		return NULL;
	if (!fu_genesys_mst9u_device_read_banks(self, banks, error))
		return NULL;

	/* after an update the newer bank only runs from the next power-on */
	if (banks[0].version == running && banks[1].version == running) {
		/* the read returns the bank from its start, so sBoot has to match too */
		if (!fu_genesys_mst9u_device_banks_match(self, banks, 0x0, &same_image, error))
			return NULL;
	}
	idx = fu_genesys_mst9u_device_running_bank(banks[0].version,
						   banks[1].version,
						   running,
						   same_image);
	if (idx < 0) {
		g_set_error(
		    error,
		    FWUPD_ERROR,
		    FWUPD_ERROR_NOT_FOUND,
		    "cannot tell which bank runs panel revision %s, power-cycle the monitor",
		    fu_device_get_version(device));
		return NULL;
	}
	active = &banks[idx];
	if (!fu_genesys_mst9u_device_read_public_key(self, active, error))
		return NULL;
	guid = fwupd_guid_hash_data((const guint8 *)&self->public_key,
				    sizeof(self->public_key),
				    FWUPD_GUID_FLAG_NONE);
	g_info("bank at 0x%06x is active, public-key %s", active->addr, guid);
	fu_progress_step_done(progress);

	buf = g_malloc0(active->image_size);
	if (!fu_genesys_scaler_device_read_flash(FU_GENESYS_SCALER_DEVICE(self),
						 active->addr,
						 buf,
						 active->image_size,
						 fu_progress_get_child(progress),
						 error))
		return NULL;
	fu_progress_step_done(progress);

	if (!fu_device_locker_close(locker, error))
		return NULL;
	blob = g_bytes_new_take(g_steal_pointer(&buf), active->image_size);
	return fu_firmware_new_from_bytes(blob);
}

/* the panel revision is the panel type and the version, e.g. IIM251 */
static gchar *
fu_genesys_mst9u_device_get_panel_rev(FuGenesysMst9uDevice *self, GError **error)
{
	guint8 buf[0x40] = {0};
	guint8 checksum = 0;
	gsize len;
	const gsize offset = 7; /* 6f 6e 8a cd 02 00 02 */

	if (!fu_genesys_scaler_device_get_ddcci_data(FU_GENESYS_SCALER_DEVICE(self),
						     GENESYS_MST9U_CMD_DDCCI_PANEL_REV,
						     buf,
						     sizeof(buf),
						     error))
		return NULL;
	if (buf[0] != 0x6f || buf[1] != 0x6e || buf[3] != 0xcd ||
	    buf[4] != GENESYS_MST9U_CMD_DDCCI_PANEL_REV) {
		fu_dump_raw(G_LOG_DOMAIN, "DDC/CI", buf, sizeof(buf));
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "invalid DDC/CI panel revision reply");
		return NULL;
	}
	len = buf[2] ^ 0x80;
	if (len + 3 >= sizeof(buf) || len < offset - 3 + 1) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "invalid DDC/CI length 0x%x",
			    (guint)len);
		return NULL;
	}
	buf[0] = 0x50; /* drifted value */
	if (!fu_xor8_safe(buf, sizeof(buf), 0x0, len + 3, &checksum, error))
		return NULL;
	if (checksum != buf[len + 3]) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "DDC/CI checksum mismatch, got 0x%02x, expected 0x%02x",
			    buf[len + 3],
			    checksum);
		return NULL;
	}
	return fu_memstrsafe(buf, sizeof(buf), offset, len + 3 - offset, error);
}

static gboolean
fu_genesys_mst9u_device_probe(FuDevice *device, GError **error)
{
	FuGenesysMst9uDevice *self = FU_GENESYS_MST9U_DEVICE(device);
	g_autofree gchar *panel_rev = NULL;
	g_autofree gchar *panel_type = NULL;

	if (!fu_genesys_scaler_device_ensure_vendor_commands(FU_GENESYS_SCALER_DEVICE(self), error))
		return FALSE;
	panel_rev = fu_genesys_mst9u_device_get_panel_rev(self, error);
	if (panel_rev == NULL)
		return FALSE;
	if (strlen(panel_rev) <= GENESYS_MST9U_PANEL_TYPE_SIZE) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "invalid panel revision %s",
			    panel_rev);
		return FALSE;
	}
	panel_type = g_strndup(panel_rev, GENESYS_MST9U_PANEL_TYPE_SIZE);
	fu_device_set_version(device, panel_rev);

	/* the public key is only readable in ISP mode, which blanks the screen */
	fu_device_add_instance_str(device, "MSTAR", "MST9U");
	fu_device_add_instance_strup(device, "PANELTYPE", panel_type);
	if (!fu_device_build_instance_id(device, error, "GENESYS_SCALER", "MSTAR", NULL))
		return FALSE;
	if (!fu_device_build_instance_id(device,
					 error,
					 "GENESYS_SCALER",
					 "MSTAR",
					 "PANELTYPE",
					 NULL))
		return FALSE;

	/* success */
	return TRUE;
}
static gboolean
fu_genesys_mst9u_device_setup(FuDevice *device, GError **error)
{
	FuGenesysMst9uDevice *self = FU_GENESYS_MST9U_DEVICE(device);
	FuGenesysScalerDevice *scaler = FU_GENESYS_SCALER_DEVICE(device);

	if (!FU_DEVICE_CLASS(fu_genesys_mst9u_device_parent_class)->setup(device, error))
		return FALSE;
	self->sector_size = fu_genesys_scaler_device_get_sector_size(scaler);
	self->page_size = fu_genesys_scaler_device_get_page_size(scaler);
	if (fu_device_get_firmware_size_max(FU_DEVICE(self)) == 0 || self->sector_size == 0 ||
	    self->page_size == 0 || self->sector_size % self->page_size != 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INTERNAL,
			    "invalid flash geometry, sector 0x%x, page 0x%x",
			    self->sector_size,
			    self->page_size);
		return FALSE;
	}

	/* success */
	return TRUE;
}

static gboolean
fu_genesys_mst9u_device_check_firmware(FuDevice *device,
				       FuFirmware *firmware,
				       FuFirmwareParseFlags flags,
				       GError **error)
{
	const guint8 *data;
	gsize datasz = 0;
	guint32 version = 0;
	g_autoptr(FuFirmware) firmware_mtk = NULL;
	g_autoptr(GBytes) blob_payload = NULL;

	/* the key is read from the flash when writing */
	firmware_mtk =
	    fu_firmware_get_image_by_id(firmware, FU_GENESYS_SCALER_FIRMWARE_ID_MTK, NULL);
	if (firmware_mtk == NULL) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_FILE,
				    "MST9U needs an image with MTK_RSA_HEADER");
		return FALSE;
	}
	blob_payload = fu_firmware_get_image_by_id_bytes(firmware, FU_FIRMWARE_ID_PAYLOAD, error);
	if (blob_payload == NULL)
		return FALSE;
	data = g_bytes_get_data(blob_payload, &datasz);
	return fu_genesys_mst9u_device_check_payload(data, datasz, &version, error);
}

static void
fu_genesys_mst9u_device_init(FuGenesysMst9uDevice *self)
{
	fu_device_set_name(FU_DEVICE(self), "MST9U");
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_INSTALL_SKIP_VERSION_CHECK);
	fu_device_add_request_flag(FU_DEVICE(self), FWUPD_REQUEST_FLAG_ALLOW_GENERIC_MESSAGE);
	fu_device_set_version_format(FU_DEVICE(self), FWUPD_VERSION_FORMAT_PLAIN);
	fu_device_set_logical_id(FU_DEVICE(self), "scaler");
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_UPDATABLE);
	fu_device_add_private_flag(FU_DEVICE(self),
				   FU_GENESYS_SCALER_DEVICE_FLAG_KEEP_FLASH_PROTECTION);

	/* the file is the HP image, not a whole bank */
	fu_device_set_firmware_size_min(FU_DEVICE(self),
					GENESYS_MST9U_BANK_INFO_OFFSET +
					    FU_STRUCT_GENESYS_SCALER_BANK_INFO_SIZE);
	fu_device_set_firmware_size_max(FU_DEVICE(self),
					GENESYS_MST9U_BANK_IMAGE_MAX +
					    FU_STRUCT_GENESYS_SCALER_MTK_HEADER_SIZE);
}

static void
fu_genesys_mst9u_device_class_init(FuGenesysMst9uDeviceClass *klass)
{
	FuDeviceClass *device_class = FU_DEVICE_CLASS(klass);
	device_class->probe = fu_genesys_mst9u_device_probe;
	device_class->setup = fu_genesys_mst9u_device_setup;
	device_class->check_firmware = fu_genesys_mst9u_device_check_firmware;
	device_class->write_firmware = fu_genesys_mst9u_device_write_firmware;
	device_class->read_firmware = fu_genesys_mst9u_device_read_firmware;
}

FuGenesysMst9uDevice *
fu_genesys_mst9u_device_new(FuDevice *proxy)
{
	return g_object_new(FU_TYPE_GENESYS_MST9U_DEVICE, "proxy", proxy, NULL);
}
