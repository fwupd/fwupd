/*
 * Copyright 2026 Mario Limonciello <mario.limonciello@amd.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-dediprog-cfi-device.h"
#include "fu-dediprog-device.h"
#include "fu-dediprog-struct.h"

struct _FuDediprogCfiDevice {
	FuCfiDevice parent_instance;
	guint chip_erase_time; /* s */
};

G_DEFINE_TYPE(FuDediprogCfiDevice, fu_dediprog_cfi_device, FU_TYPE_CFI_DEVICE)

#define FU_DEDIPROG_CFI_DEVICE_FLAG_SUPPORTED "dediprog-supported"

/* the longest chip erase of any supported chip is 1000s, but most are much quicker */
#define FU_DEDIPROG_CFI_DEVICE_CHIP_ERASE_TIME_DEFAULT 600 /* s */
#define FU_DEDIPROG_CFI_DEVICE_CHIP_ERASE_POLL	       500 /* ms */

static FuDediprogDevice *
fu_dediprog_cfi_device_get_proxy(FuDediprogCfiDevice *self, GError **error)
{
	FuDevice *proxy = fu_device_get_proxy(FU_DEVICE(self), error);
	if (proxy == NULL)
		return NULL;
	return FU_DEDIPROG_DEVICE(proxy);
}

/* the programmer asserts CS for each transaction itself */
static gboolean
fu_dediprog_cfi_device_chip_select(FuCfiDevice *self, gboolean value, GError **error)
{
	return TRUE;
}

static gboolean
fu_dediprog_cfi_device_cmd(FuDediprogCfiDevice *self,
			   FuCfiDeviceCmd cmd,
			   guint8 *inbuf,
			   gsize inbufsz,
			   GError **error)
{
	FuDediprogDevice *proxy = fu_dediprog_cfi_device_get_proxy(self, error);
	guint8 opcode = 0x0;

	if (proxy == NULL)
		return FALSE;
	if (!fu_cfi_device_get_cmd(FU_CFI_DEVICE(self), cmd, &opcode, error))
		return FALSE;
	return fu_dediprog_device_transceive(proxy, &opcode, sizeof(opcode), inbuf, inbufsz, error);
}

typedef struct {
	guint8 mask;
	guint8 value;
	GError *error; /* a failed transfer, which is not worth retrying */
} FuDediprogCfiDeviceHelper;

static gboolean
fu_dediprog_cfi_device_wait_for_status_cb(FuDevice *device, gpointer user_data, GError **error)
{
	FuDediprogCfiDeviceHelper *helper = (FuDediprogCfiDeviceHelper *)user_data;
	FuDediprogCfiDevice *self = FU_DEDIPROG_CFI_DEVICE(device);
	guint8 status = 0x0;

	/* stop retrying, and let the caller report the failure */
	if (!fu_dediprog_cfi_device_cmd(self,
					FU_CFI_DEVICE_CMD_READ_STATUS,
					&status,
					sizeof(status),
					&helper->error))
		return TRUE;

	if ((status & helper->mask) != helper->value) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_BUSY,
			    "wanted 0x%x, got 0x%x",
			    helper->value,
			    (guint)(status & helper->mask));
		return FALSE;
	}
	return TRUE;
}

static gboolean
fu_dediprog_cfi_device_wait_for_status(FuDediprogCfiDevice *self,
				       guint8 mask,
				       guint8 value,
				       guint timeout,
				       guint delay,
				       GError **error)
{
	FuDediprogCfiDeviceHelper helper = {.mask = mask, .value = value};

	/* the first poll is immediate, and the last is at the limit so that a chip that finishes
	 * just in time is seen */
	if (!fu_device_retry_full(FU_DEVICE(self),
				  fu_dediprog_cfi_device_wait_for_status_cb,
				  (timeout / delay) + 1,
				  delay,
				  &helper,
				  error))
		return FALSE;
	if (helper.error != NULL) {
		g_propagate_error(error, g_steal_pointer(&helper.error));
		return FALSE;
	}
	return TRUE;
}

static gboolean
fu_dediprog_cfi_device_read_jedec(FuCfiDevice *device, GError **error)
{
	FuDediprogCfiDevice *self = FU_DEDIPROG_CFI_DEVICE(device);
	FuDediprogDevice *proxy = fu_dediprog_cfi_device_get_proxy(self, error);
	const FuDediprogVcc vccs[] = {FU_DEDIPROG_VCC_V18,
				      FU_DEDIPROG_VCC_V25,
				      FU_DEDIPROG_VCC_V35};

	if (proxy == NULL)
		return FALSE;
	if (fu_device_has_inhibit(FU_DEVICE(proxy), FU_DEDIPROG_DEVICE_INHIBIT_FIRMWARE_OLD)) {
		g_set_error_literal(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_NOT_SUPPORTED,
				    "programmer firmware is too old");
		return FALSE;
	}

	/* the target voltage is unknown, so try the lowest first to avoid overvolting the chip */
	for (guint i = 0; i < G_N_ELEMENTS(vccs); i++) {
		guint8 buf[3] = {0x0};
		g_autofree gchar *flash_id = NULL;

		if (!fu_dediprog_device_set_vcc(proxy, vccs[i], error))
			return FALSE;
		if (!fu_dediprog_cfi_device_cmd(self,
						FU_CFI_DEVICE_CMD_READ_ID,
						buf,
						sizeof(buf),
						error)) {
			g_prefix_error_literal(error, "failed to request JEDEC ID: ");
			return FALSE;
		}
		if ((buf[0] == 0x0 && buf[1] == 0x0 && buf[2] == 0x0) ||
		    (buf[0] == 0xFF && buf[1] == 0xFF && buf[2] == 0xFF)) {
			g_debug("no flash ID at VCC %s", fu_dediprog_vcc_to_string(vccs[i]));
			continue;
		}
		flash_id = g_strdup_printf("%02X%02X%02X", buf[0], buf[1], buf[2]);
		fu_cfi_device_set_flash_id(device, flash_id);
		return TRUE;
	}

	/* leave the target unpowered */
	if (!fu_dediprog_device_set_vcc(proxy, FU_DEDIPROG_VCC_POWER_OFF, error))
		return FALSE;
	g_set_error_literal(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED, "no flash chip found");
	return FALSE;
}

static gboolean
fu_dediprog_cfi_device_write_enable(FuDediprogCfiDevice *self, GError **error)
{
	if (!fu_dediprog_cfi_device_cmd(self, FU_CFI_DEVICE_CMD_WRITE_EN, NULL, 0, error))
		return FALSE;

	/* check that WEL is now set */
	return fu_dediprog_cfi_device_wait_for_status(self, 0b10, 0b10, 50, 5, error);
}

static gboolean
fu_dediprog_cfi_device_chip_erase(FuDediprogCfiDevice *self, GError **error)
{
	if (!fu_dediprog_cfi_device_write_enable(self, error)) {
		g_prefix_error_literal(error, "failed to enable writes: ");
		return FALSE;
	}
	if (!fu_dediprog_cfi_device_cmd(self, FU_CFI_DEVICE_CMD_CHIP_ERASE, NULL, 0, error))
		return FALSE;

	/* poll Read Status register BUSY, for as long as the chip is specified to take */
	return fu_dediprog_cfi_device_wait_for_status(self,
						      0b1,
						      0b0,
						      self->chip_erase_time * 1000,
						      FU_DEDIPROG_CFI_DEVICE_CHIP_ERASE_POLL,
						      error);
}

/* the size is shared CFI metadata, so also require the chip to be known to work with this
 * programmer; it is also the only check that does not need the device */
static gboolean
fu_dediprog_cfi_device_check_supported(FuDediprogCfiDevice *self, GError **error)
{
	if (!fu_device_has_private_flag(FU_DEVICE(self), FU_DEDIPROG_CFI_DEVICE_FLAG_SUPPORTED) ||
	    fu_device_get_firmware_size_max(FU_DEVICE(self)) == 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "flash chip %s is not supported by this programmer",
			    fu_cfi_device_get_flash_id(FU_CFI_DEVICE(self)));
		return FALSE;
	}
	return TRUE;
}

/* flash larger than 16MiB cannot be addressed using three bytes */
static gboolean
fu_dediprog_cfi_device_is_4byte(FuDediprogCfiDevice *self)
{
	return fu_device_get_firmware_size_max(FU_DEVICE(self)) > FU_DEDIPROG_DEVICE_SEGMENT_SZ;
}

static GBytes *
fu_dediprog_cfi_device_read_firmware(FuDediprogCfiDevice *self,
				     gsize bufsz,
				     FuProgress *progress,
				     GError **error)
{
	FuDediprogDevice *proxy = fu_dediprog_cfi_device_get_proxy(self, error);

	if (proxy == NULL)
		return NULL;
	return fu_dediprog_device_bulk_read(proxy,
					    bufsz,
					    fu_dediprog_cfi_device_is_4byte(self),
					    progress,
					    error);
}

/* checks that do not need the device, so can be done before erasing anything */
static gboolean
fu_dediprog_cfi_device_validate_image(FuDediprogCfiDevice *self, GBytes *fw, GError **error)
{
	gsize sz = g_bytes_get_size(fw);
	guint32 page_size = fu_cfi_device_get_page_size(FU_CFI_DEVICE(self));

	/* only 256 byte pages can be programmed, and each takes one bulk packet */
	if (page_size != FU_DEDIPROG_DEVICE_PAGE_SZ) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "page size 0x%x is not supported, only 0x%x",
			    (guint)page_size,
			    (guint)FU_DEDIPROG_DEVICE_PAGE_SZ);
		return FALSE;
	}
	if (sz == 0 || sz % page_size != 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_FILE,
			    "image size 0x%x is not a multiple of page size 0x%x",
			    (guint)sz,
			    (guint)page_size);
		return FALSE;
	}
	if (!fu_dediprog_cfi_device_is_4byte(self) && sz > FU_DEDIPROG_DEVICE_SEGMENT_SZ) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "cannot write 0x%x bytes using 3-byte addressing",
			    (guint)sz);
		return FALSE;
	}
	return TRUE;
}

static gboolean
fu_dediprog_cfi_device_write_firmware(FuDevice *device,
				      FuFirmware *firmware,
				      FuProgress *progress,
				      FwupdInstallFlags flags,
				      GError **error)
{
	FuDediprogCfiDevice *self = FU_DEDIPROG_CFI_DEVICE(device);
	FuDediprogDevice *proxy;
	g_autoptr(GBytes) fw = NULL;
	g_autoptr(GBytes) fw_verify = NULL;

	/* only chips known to use the supported sequence can be erased or written */
	if (!fu_dediprog_cfi_device_check_supported(self, error))
		return FALSE;
	proxy = fu_dediprog_cfi_device_get_proxy(self, error);
	if (proxy == NULL)
		return FALSE;

	/* progress */
	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_add_flag(progress, FU_PROGRESS_FLAG_GUESSED);
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_ERASE, 33, NULL);
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 44, NULL);
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_VERIFY, 35, NULL);

	/* get default image */
	fw = fu_firmware_get_bytes(firmware, error);
	if (fw == NULL)
		return FALSE;

	/* check the image can be written before destroying the existing contents */
	if (!fu_dediprog_cfi_device_validate_image(self, fw, error))
		return FALSE;

	/* erase */
	if (!fu_dediprog_cfi_device_chip_erase(self, error)) {
		g_prefix_error_literal(error, "failed to erase: ");
		return FALSE;
	}
	fu_progress_step_done(progress);

	/* write; the programmer handles write enable and page program polling */
	if (!fu_dediprog_device_bulk_write(proxy,
					   fw,
					   fu_dediprog_cfi_device_is_4byte(self),
					   fu_cfi_device_get_page_size(FU_CFI_DEVICE(self)),
					   fu_progress_get_child(progress),
					   error)) {
		g_prefix_error_literal(error, "failed to write pages: ");
		return FALSE;
	}
	fu_progress_step_done(progress);

	/* verify */
	fw_verify = fu_dediprog_cfi_device_read_firmware(self,
							 g_bytes_get_size(fw),
							 fu_progress_get_child(progress),
							 error);
	if (fw_verify == NULL) {
		g_prefix_error_literal(error, "failed to verify blocks: ");
		return FALSE;
	}
	if (!fu_bytes_compare(fw, fw_verify, error))
		return FALSE;
	fu_progress_step_done(progress);

	/* success! */
	return TRUE;
}

static GBytes *
fu_dediprog_cfi_device_dump_firmware(FuDevice *device, FuProgress *progress, GError **error)
{
	FuDediprogCfiDevice *self = FU_DEDIPROG_CFI_DEVICE(device);
	gsize bufsz = fu_device_get_firmware_size_max(device);

	/* only chips known to use the supported sequence can be read */
	if (!fu_dediprog_cfi_device_check_supported(self, error))
		return NULL;
	return fu_dediprog_cfi_device_read_firmware(self, bufsz, progress, error);
}

static gboolean
fu_dediprog_cfi_device_set_quirk_kv(FuDevice *device,
				    const gchar *key,
				    const gchar *value,
				    GError **error)
{
	FuDediprogCfiDevice *self = FU_DEDIPROG_CFI_DEVICE(device);

	if (g_strcmp0(key, "DediprogChipEraseTime") == 0) {
		guint64 tmp = 0;
		if (!fu_strtoull(value, &tmp, 1, 3600, FU_INTEGER_BASE_AUTO, error))
			return FALSE;
		self->chip_erase_time = tmp;
		return TRUE;
	}

	/* FuCfiDevice->set_quirk_kv */
	return FU_DEVICE_CLASS(fu_dediprog_cfi_device_parent_class)
	    ->set_quirk_kv(device, key, value, error);
}

static void
fu_dediprog_cfi_device_set_progress(FuDevice *device, FuProgress *progress)
{
	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_add_step(progress, FWUPD_STATUS_DECOMPRESSING, 0, "prepare-fw");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 0, "detach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 100, "write");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 0, "attach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_BUSY, 0, "reload");
}

static void
fu_dediprog_cfi_device_init(FuDediprogCfiDevice *self)
{
	fu_device_add_protocol(FU_DEVICE(self), "org.jedec.cfi");
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_UNSIGNED_PAYLOAD);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_CAN_VERIFY_IMAGE);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_IS_PROGRAMMER_TARGET);
	fu_device_set_proxy_gtype(FU_DEVICE(self), FU_TYPE_DEDIPROG_DEVICE);
	fu_device_add_private_flag(FU_DEVICE(self), FU_DEVICE_PRIVATE_FLAG_USE_PROXY_FOR_OPEN);
	self->chip_erase_time = FU_DEDIPROG_CFI_DEVICE_CHIP_ERASE_TIME_DEFAULT;
}

static void
fu_dediprog_cfi_device_class_init(FuDediprogCfiDeviceClass *klass)
{
	FuDeviceClass *device_class = FU_DEVICE_CLASS(klass);
	FuCfiDeviceClass *cfi_class = FU_CFI_DEVICE_CLASS(klass);

	cfi_class->chip_select = fu_dediprog_cfi_device_chip_select;
	cfi_class->read_jedec = fu_dediprog_cfi_device_read_jedec;

	device_class->write_firmware = fu_dediprog_cfi_device_write_firmware;
	device_class->dump_firmware = fu_dediprog_cfi_device_dump_firmware;
	device_class->set_progress = fu_dediprog_cfi_device_set_progress;
	device_class->set_quirk_kv = fu_dediprog_cfi_device_set_quirk_kv;
	fu_device_register_private_flag(device_class, FU_DEDIPROG_CFI_DEVICE_FLAG_SUPPORTED);
}
