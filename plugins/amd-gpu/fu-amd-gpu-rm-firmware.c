/*
 * Copyright 2026 Advanced Micro Devices Inc.
 * All rights reserved.
 *
 * This file is provided under a dual MIT/LGPLv2 license.  When using or
 * redistributing this file, you may do so under either license.
 * AMD Chooses the MIT license part of Dual MIT/LGPLv2 license agreement.
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later OR MIT
 */

#include "config.h"

#include "fu-amd-gpu-rm-firmware.h"
#include "fu-amd-gpu-rm-struct.h"

struct _FuAmdGpuRmFirmware {
	FuFirmware parent_instance;
};

G_DEFINE_TYPE(FuAmdGpuRmFirmware, fu_amd_gpu_rm_firmware, FU_TYPE_FIRMWARE)

static gboolean
fu_amd_gpu_rm_firmware_parse(FuFirmware *firmware,
			     FuInputStream *stream,
			     FuFirmwareParseFlags flags,
			     GError **error)
{
	g_autoptr(FuStructAmdGpuRmHeader) st = NULL;

	/* parse the IMHD wrapper header */
	st = fu_struct_amd_gpu_rm_header_parse_stream(stream, 0x0, error);
	if (st == NULL)
		return FALSE;

	/* TODO: parse TAG images as child firmware
	 * The IMHD format is a container for one or more TAG images.
	 * Each TAG image starts with a PHCM signature and has a 0x390-byte header.
	 * For now we just validate the wrapper and expose the whole thing as one blob.
	 */

	return TRUE;
}

static void
fu_amd_gpu_rm_firmware_init(FuAmdGpuRmFirmware *self)
{
}

static void
fu_amd_gpu_rm_firmware_class_init(FuAmdGpuRmFirmwareClass *klass)
{
	FuFirmwareClass *firmware_class = FU_FIRMWARE_CLASS(klass);
	firmware_class->parse = fu_amd_gpu_rm_firmware_parse;
	fu_firmware_set_size_max(firmware_class, 16 * FU_MB);
}

FuFirmware *
fu_amd_gpu_rm_firmware_new(void)
{
	return FU_FIRMWARE(g_object_new(FU_TYPE_AMD_GPU_RM_FIRMWARE, NULL));
}
