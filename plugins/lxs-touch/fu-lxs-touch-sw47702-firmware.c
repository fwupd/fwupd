/*
 * Copyright 2026 JS Park <mameforever2@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-lxs-touch-sw47702-firmware.h"

/* flash layout: 12KB bootloader followed by the application */
#define FU_LXS_TOUCH_SW47702_FLASH_SIZE (128 * 1024)
#define FU_LXS_TOUCH_SW47702_BOOT_SIZE	(12 * 1024) /* 0x3000 */

struct _FuLxsTouchSw47702Firmware {
	FuLxsTouchFirmware parent_instance;
};

G_DEFINE_TYPE(FuLxsTouchSw47702Firmware, fu_lxs_touch_sw47702_firmware, FU_TYPE_LXS_TOUCH_FIRMWARE)

static gboolean
fu_lxs_touch_sw47702_firmware_parse(FuFirmware *firmware,
				    FuInputStream *stream,
				    FuFirmwareParseFlags flags,
				    GError **error)
{
	gsize streamsz = 0;

	if (!fu_input_stream_size(stream, &streamsz, error))
		return FALSE;
	if (streamsz == FU_LXS_TOUCH_SW47702_FLASH_SIZE) {
		/* boot + application */
		fu_lxs_touch_firmware_set_offset(FU_LXS_TOUCH_FIRMWARE(firmware), 0x0);
		return TRUE;
	}
	if (streamsz == 0 ||
	    streamsz > FU_LXS_TOUCH_SW47702_FLASH_SIZE - FU_LXS_TOUCH_SW47702_BOOT_SIZE) {
		g_set_error(
		    error,
		    FWUPD_ERROR,
		    FWUPD_ERROR_INVALID_FILE,
		    "invalid firmware size 0x%x, expected 0x%x (boot+app) or "
		    "up to 0x%x (app only)",
		    (guint)streamsz,
		    (guint)FU_LXS_TOUCH_SW47702_FLASH_SIZE,
		    (guint)(FU_LXS_TOUCH_SW47702_FLASH_SIZE - FU_LXS_TOUCH_SW47702_BOOT_SIZE));
		return FALSE;
	}

	/* application only: skip the bootloader */
	fu_lxs_touch_firmware_set_offset(FU_LXS_TOUCH_FIRMWARE(firmware),
					 FU_LXS_TOUCH_SW47702_BOOT_SIZE);
	return TRUE;
}

static void
fu_lxs_touch_sw47702_firmware_init(FuLxsTouchSw47702Firmware *self)
{
}

static void
fu_lxs_touch_sw47702_firmware_class_init(FuLxsTouchSw47702FirmwareClass *klass)
{
	FuFirmwareClass *firmware_class = FU_FIRMWARE_CLASS(klass);
	firmware_class->parse = fu_lxs_touch_sw47702_firmware_parse;
}
