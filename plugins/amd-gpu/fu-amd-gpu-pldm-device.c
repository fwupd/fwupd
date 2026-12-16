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

#include "fu-amd-gpu-device.h"
#include "fu-amd-gpu-pldm-device.h"

struct _FuAmdGpuPldmDevice {
	FuLinuxFwUploadDevice parent_instance;
};

/**
 * FuAmdGpuPldmDevice:
 *
 * The in-band PLDM firmware update interface of an AMD accelerator or dGPU.
 *
 * The amdgpu driver registers a node with the kernel firmware upload framework at
 * `/sys/class/firmware/<pci address>/` on devices where the PSP supports in-band firmware
 * update. The whole PLDM firmware update package (DMTF DSP0267) is uploaded unmodified; the ASP
 * parses the bundle, stages the IFWI and updates the remote management firmware through the PMFW.
 * A reboot or PERST is needed to activate the new firmware.
 *
 * This device is exposed as a child of the #FuAmdGpuDevice it belongs to.
 *
 * See also: #FuLinuxFwUploadDevice
 */

G_DEFINE_TYPE(FuAmdGpuPldmDevice, fu_amd_gpu_pldm_device, FU_TYPE_LINUX_FW_UPLOAD_DEVICE)

static gboolean
fu_amd_gpu_pldm_device_probe(FuDevice *device, GError **error)
{
	const gchar *driver;
	g_autofree gchar *version = NULL;
	g_autofree gchar *vbios_version = NULL;
	g_autoptr(FuDevice) pci_parent = NULL;

	/* FuLinuxFwUploadDevice */
	if (!FU_DEVICE_CLASS(fu_amd_gpu_pldm_device_parent_class)->probe(device, error))
		return FALSE;

	/* the driver registers the node against the GPU PCI device */
	pci_parent = fu_device_get_backend_parent_with_subsystem(device, "pci", error);
	if (pci_parent == NULL)
		return FALSE;
	driver = fu_udev_device_get_driver(FU_UDEV_DEVICE(pci_parent));
	if (g_strcmp0(driver, "amdgpu") != 0) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_NOT_SUPPORTED,
			    "firmware upload parent bound to %s, not amdgpu",
			    driver != NULL ? driver : "no driver");
		return FALSE;
	}

	/* current firmware version, as reported by the PMFW */
	version = fu_udev_device_read_sysfs(FU_UDEV_DEVICE(pci_parent),
					    "fw_version/pldm_fw_version",
					    FU_UDEV_DEVICE_ATTR_READ_TIMEOUT_DEFAULT,
					    error);
	if (version == NULL) {
		g_prefix_error_literal(error, "failed to read pldm_fw_version: ");
		return FALSE;
	}
	fu_device_set_version(device, version);

	/* GUIDs distinct from the PCI GUIDs of the GPU */
	fu_device_incorporate(device,
			      pci_parent,
			      FU_DEVICE_INCORPORATE_FLAG_VENDOR |
				  FU_DEVICE_INCORPORATE_FLAG_VENDOR_IDS |
				  FU_DEVICE_INCORPORATE_FLAG_VID | FU_DEVICE_INCORPORATE_FLAG_PID);
	fu_device_add_instance_u16(device, "VEN", fu_device_get_vid(device));
	fu_device_add_instance_u16(device, "DEV", fu_device_get_pid(device));
	fu_device_add_instance_str(device, "TYPE", "PLDM");
	if (!fu_device_build_instance_id(device, error, "PCI", "VEN", "DEV", "TYPE", NULL))
		return FALSE;

	/*
	 * Also match on the VBIOS part number, the same way the PSP upgrade path does
	 * with its AMD\<part number> GUID, but namespaced under AMDPLDM so the two
	 * firmware types are not confused. The part number is the vbios_version sysfs
	 * attribute of the GPU, which the driver always exposes.
	 */
	vbios_version = fu_udev_device_read_sysfs(FU_UDEV_DEVICE(pci_parent),
						  "vbios_version",
						  FU_UDEV_DEVICE_ATTR_READ_TIMEOUT_DEFAULT,
						  NULL);
	if (vbios_version != NULL) {
		g_autofree gchar *vbios_pn =
		    fu_strsafe(vbios_version, FU_AMD_GPU_PART_NUM_STR_SIZE);
		if (vbios_pn != NULL) {
			fu_device_add_instance_strsafe(device, "PN", vbios_pn);
			if (!fu_device_build_instance_id(device, error, "AMDPLDM", "PN", NULL))
				return FALSE;
		}
	} else {
		g_debug("failed to read vbios_version, skipping the AMDPLDM part-number GUID");
	}

	/* adopted as a child of the FuAmdGpuDevice */
	fu_device_add_parent_backend_id(device, fu_device_get_backend_id(pci_parent));

	/* success */
	return TRUE;
}

static void
fu_amd_gpu_pldm_device_set_progress(FuDevice *device, FuProgress *progress)
{
	fu_progress_set_id(progress, G_STRLOC);
	fu_progress_add_step(progress, FWUPD_STATUS_DECOMPRESSING, 0, "prepare-fw");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 0, "detach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_WRITE, 100, "write");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_RESTART, 0, "attach");
	fu_progress_add_step(progress, FWUPD_STATUS_DEVICE_BUSY, 0, "reload");
}

static void
fu_amd_gpu_pldm_device_init(FuAmdGpuPldmDevice *self)
{
	fu_device_set_name(FU_DEVICE(self), "Platform Level Data Model");
	fu_device_set_firmware_gtype(FU_DEVICE(self), FU_TYPE_PLDM_FIRMWARE);
	fu_device_set_logical_id(FU_DEVICE(self), "pldm");
	fu_device_set_version_format(FU_DEVICE(self), FWUPD_VERSION_FORMAT_PLAIN);
	fu_device_add_private_flag(FU_DEVICE(self), FU_DEVICE_PRIVATE_FLAG_NO_GENERIC_GUIDS);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_INTERNAL);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_UPDATABLE);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_SIGNED_PAYLOAD);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_USABLE_DURING_UPDATE);
	fu_device_add_flag(FU_DEVICE(self), FWUPD_DEVICE_FLAG_NEEDS_REBOOT);
	/* the driver allows the ASP and PMFW 30 minutes, and FuLinuxFwUploadDevice waits twice
	 * install_duration (60 minutes) */
	fu_device_set_install_duration(FU_DEVICE(self), 30 * 60);
	fu_device_add_icon(FU_DEVICE(self), "video-display");
}

static void
fu_amd_gpu_pldm_device_class_init(FuAmdGpuPldmDeviceClass *klass)
{
	FuDeviceClass *device_class = FU_DEVICE_CLASS(klass);
	device_class->probe = fu_amd_gpu_pldm_device_probe;
	device_class->set_progress = fu_amd_gpu_pldm_device_set_progress;
}
