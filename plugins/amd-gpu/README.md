---
title: Plugin: AMDGPU
---

## Introduction

This plugin reports the vbios version of APU devices supported by amdgpu and supports
flashing the IFWI of some dGPU devices.

## External Interface Access

This plugin requires R/W access to sysfs files located within `/sys/bus/pci/drivers/*/amdgpu`.
This plugin requires ioctl access to `DRM_IOCTL_AMDGPU_INFO`.

## Firmware Format

This plugin supports the following protocol IDs:

* `com.amd.pspvbflash`
* `org.kernel.firmware`

The plugin can also parse firmware update packages formatted as a PLDM firmware
update package, as defined by [DMTF DSP0267](https://www.dmtf.org/sites/default/files/standards/documents/DSP0267_1.0.1.pdf).
The package header is identified by the well-known UUID
`F018878C-CB7D-4943-9800-A02F059ACA02`; each component image within the package
is exposed as a child firmware image located at its `ComponentLocationOffset`.

On accelerators where the PSP supports in-band firmware update, the
amdgpu driver registers a node with the kernel firmware upload API at
`/sys/class/firmware/<pci address>/`. A separate PLDM device is
created for this node as a *child* of the GPU device. Its current version is
read from the `fw_version/pldm_fw_version` sysfs file of the GPU, and it is
updated by uploading the whole PLDM firmware bundle (protocol `org.kernel.firmware`)
through the `loading` and `data` sysfs files and waiting for the `status` sysfs
file to return to `idle`. A reboot is needed to activate the new firmware.

## GUID Generation

The GPU device uses standard PCI GUIDs, plus an AMD GPU-specific GUID with the
VBIOS part number:

* `AMD\$PART_NUMBER`

The PLDM child device uses the following GUIDs, distinct from the PCI and PSP
GUIDs of the parent GPU:

* `PCI\VEN_$VID&DEV_$PID&TYPE_PLDM`
* `AMDPLDM\PN_$PART_NUMBER` (using the VBIOS part number from `vbios_version`)

## Update behavior

The dGPU will boot into the new firmware when the system is rebooted.
The dGPU contains two partitions, and the update will be applied to the inactive
partition. If the active partition becomes corrupted for any reason the dGPU may
revert back to an older firmware present on the inactive partition.

## Version Considerations

This plugin has been available since fwupd version `1.8.11`.
PSP Update functionality has been available since fwupd version `1.9.6`.
PLDM Update functionality has been available since fwupd version `2027.0`.

## Threat Model

The plugin runs within the privileged fwupd process.  The plugin doesn't directly
interface with the hardware, but rather interfaces with the kernel driver which
interfaces with the hardware.

```mermaid
  flowchart LR
      subgraph dGPU
        PSP
        PMFW
        SPI[(SPI)]
      end
      subgraph fwupd Process
        fwupdengine(FuEngine)
        plugin(AmdGpu\nPlugin)
      end
      subgraph Linux Kernel
       kernel(amdgpu driver)
       fwupload(firmware_upload\nAPI)
      end
      PSP <-.-> SPI
      PSP <-.-> PMFW
      kernel <--"mailbox"--> PSP
      fwupload <--> kernel
      plugin --"psp_vbflash\nsysfs"--> kernel
      plugin <--"psp_vbflash_status\nsysfs"--> kernel
      plugin <--"DRM_IOCTL_AMDGPU_INFO()"--> kernel
      plugin <--"fw_version/pldm_fw_version\nsysfs"--> kernel
      plugin <--"loading/data/status\nsysfs"--> fwupload
      fwupdengine -.- plugin
      PSP ~~~ kernel
      kernel ~~~ fwupdengine
```
