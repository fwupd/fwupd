/*
 * Copyright 2026 JS Park <mameforever2@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-lxs-touch-lxsip-firmware.h"

/* flash layout: 12KB bootloader followed by the application and its config */
#define FU_LXS_TOUCH_LXSIP_FLASH_SIZE (124 * 1024) /* 0x1F000 */
#define FU_LXS_TOUCH_LXSIP_BOOT_SIZE  (12 * 1024)  /* 0x3000 */

struct _FuLxsTouchLxsipFirmware {
	FuLxsTouchFirmware parent_instance;
};

G_DEFINE_TYPE(FuLxsTouchLxsipFirmware, fu_lxs_touch_lxsip_firmware, FU_TYPE_LXS_TOUCH_FIRMWARE)

static gboolean
fu_lxs_touch_lxsip_firmware_parse(FuFirmware *firmware,
				  FuInputStream *stream,
				  FuFirmwareParseFlags flags,
				  GError **error)
{
	gsize streamsz = 0;

	if (!fu_input_stream_size(stream, &streamsz, error))
		return FALSE;
	if (streamsz == FU_LXS_TOUCH_LXSIP_FLASH_SIZE) {
		/* boot + application */
		fu_lxs_touch_firmware_set_offset(FU_LXS_TOUCH_FIRMWARE(firmware), 0x0);
		return TRUE;
	}
	if (streamsz == 0 ||
	    streamsz > FU_LXS_TOUCH_LXSIP_FLASH_SIZE - FU_LXS_TOUCH_LXSIP_BOOT_SIZE) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_FILE,
			    "invalid firmware size 0x%x, expected 0x%x (boot+app) or "
			    "up to 0x%x (app only)",
			    (guint)streamsz,
			    (guint)FU_LXS_TOUCH_LXSIP_FLASH_SIZE,
			    (guint)(FU_LXS_TOUCH_LXSIP_FLASH_SIZE - FU_LXS_TOUCH_LXSIP_BOOT_SIZE));
		return FALSE;
	}

	/* application only: skip the bootloader */
	fu_lxs_touch_firmware_set_offset(FU_LXS_TOUCH_FIRMWARE(firmware),
					 FU_LXS_TOUCH_LXSIP_BOOT_SIZE);
	return TRUE;
}

static void
fu_lxs_touch_lxsip_firmware_init(FuLxsTouchLxsipFirmware *self)
{
}

static void
fu_lxs_touch_lxsip_firmware_class_init(FuLxsTouchLxsipFirmwareClass *klass)
{
	FuFirmwareClass *firmware_class = FU_FIRMWARE_CLASS(klass);
	firmware_class->parse = fu_lxs_touch_lxsip_firmware_parse;
}
