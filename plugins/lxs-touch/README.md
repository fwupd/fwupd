# lxs-touch

## Introduction

This plugin supports firmware updates for the LX Semicon SW42101, SW47702 and SW47706 touch
controllers. It communicates over the HID RAW interface (hidraw). The SW42101 and SW47702 speak
SWIP, the SW47706 speaks LXSIP, which has the same HID framing and another register map (see
below). The SW47707 is the same IC as the SW47706 in another package and uses the same class, but
the quirk file does not offer it to the plugin until it has a section for its PID.

### Protocol Modes

- **SWIP (Software In-Protocol)**: Normal touch operation mode. Version and panel information can be queried.
- **DFUP (Device Firmware Upgrade Protocol)**: Bootloader mode dedicated to firmware updates.
- **LXSIP (LX Semicon Interface Protocol)**: Normal touch operation mode of the SW47706/SW47707.

### Firmware Update Flow

This is the flow of SWIP. The SW47702 differs in a few steps, and LXSIP has a flow of its own (see
below).

1. **Setup**: On device connection, check the protocol mode and read version and panel information.
2. **Detach** (SWIP): Switch from SWIP mode to DFUP mode (`REG_CTRL_SETTER`, mode=`0x02`) and wait
   until the device is ready. The device is not re-enumerated, it keeps its hidraw node (I2C HID),
   so there is no replug to wait for.
3. **Write**: Write firmware to flash in chunks while in DFUP mode.
4. **Attach**: After firmware write completes, restart the device via watchdog reset (`CMD_WATCHDOG_RESET`).

### Flash Write Modes

| Mode   | Chunk size | Transmit unit | Verification     |
|--------|------------|---------------|------------------|
| Normal | 128 bytes  | 16 bytes      | None             |
| 4K     | 4096 bytes | 48 bytes      | Yes (5 retries)  |

4K mode support is auto-detected at runtime by querying the device (`CMD_FLASH_4KB_UPDATE_MODE`).

## Firmware Formats

The firmware images of the SW42101 (the other ICs are described below):

| Type               | Size  | Flash offset | Description                   |
|--------------------|-------|--------------|-------------------------------|
| Application-only   | 112KB | `0x4000`     | Application area only         |
| Boot + Application | 128KB | `0x0000`     | Bootloader + full application |

## Device Selection

`lxs-touch.quirk` decides which devices are offered to this plugin, by VID and PID.
The table in `fu-lxs-touch-plugin.c` decides which device classes are tried for them. An exact VID
and PID rule wins over a VID rule, so a known PID can be pinned to one class. When a rule lists
several classes they are tried in order: each class verifies the protocol when the device is
opened and declines the device if it speaks another one, so ICs with different protocols can share
a VID without listing every PID.

| VID      | PID      | IC      | Device classes                                          |
|----------|----------|---------|---------------------------------------------------------|
| `0x1FD2` | `0x5010` | SW42101 | `FuLxsTouchDevice`                                      |
| `0x1FD2` | `0xB011` | SW42101 | `FuLxsTouchDevice`                                      |
| `0x1FD2` | other    |         | `FuLxsTouchLxsipDevice`, then `FuLxsTouchDevice`        |
| `0x29BD` | `0x9082` | SW47702 | `FuLxsTouchSw47702Device`                               |
| `0x29BD` | `0x9086` | SW47706 | `FuLxsTouchLxsipDevice`                                 |
| `0x29BD` | other    |         | `FuLxsTouchLxsipDevice`, then `FuLxsTouchSw47702Device` |

The known PIDs are pinned to one class, so the devices that speak SWIP never see the LXSIP probe
(a read of the register `0x0160`). Any other PID that the quirk file offers to the plugin, for
example a new product, is tried as LXSIP first and then as the SWIP IC of its VID.

The SW47702 and the SW47706 keep their VID and PID when they are in the bootloader, so one quirk
section and one table row cover both modes of the IC. The protocol name read from the device tells
the modes apart (`DFUP` for SWIP, `DFUPA1`, `DFUPA2` and `DFUPB` for LXSIP), and a device that was
left in the bootloader, for example by an interrupted update, is found like any other and is not
switched again. The SW42101 is listed with a second PID.

Devices that are not in the table are ignored without being opened. A device that every class
declines is ignored too, and an error is only reported when a class failed to talk to the device.
A `GType` set from a quirk file takes precedence over the table, which allows a new PID to be tried
without rebuilding.

The protocol ID of a device is declared using `fu_device_add_protocol()`, and the firmware must use
the same value as `LVFS::UpdateProtocol`. All the ICs use `com.lxsemicon.touch`.

## SW47702 (VID `0x29BD`, PID `0x9082`)

Selected by its VID and PID in the table of `fu-lxs-touch-plugin.c`. Differences from SW42101:

- The application jumps to the bootloader when it is told to switch to DFUP, which is not there for
  a while: unlike the SW42101 it is not checked at once. The setter is read and written back with
  the mode set to DFUP, then the DFUP flag (`0x0623`, the last byte of the setter) is written on
  its own, as one byte. Nothing is written when the setter already has the DFUP mode. READY is not
  read. If the flag cannot be written the mode is put back, so that the next try does not find a
  setter that already has it. The switch takes 3 to 5 seconds, so the protocol name is read after
  3 seconds, and polled for 5 seconds more until it is `DFUP`. A reconnect, which the jump needs on
  USB, is not needed with I2C HID.
- There is no 4KB update mode: firmware is always written in 128 byte blocks.
- The first 12KB (`0x3000`) of flash is the bootloader.

| Type               | Size                    | Flash offset |
|--------------------|-------------------------|--------------|
| Application-only   | up to 116KB (`0x1D000`) | `0x3000`     |
| Boot + Application | 128KB                   | `0x0000`     |

- After the watchdog reset the update result at `0x060A` is polled. The codes from 128 to 254 fail
  the update. A result of 0 or `0xFF` is no result yet, and when the device reports none the update
  goes on, like the vendor's tool does.
- The PID is `0x9082` in the bootloader too, there is no other PID to wait for or to look for when
  the device is switched, and a device that is found in the bootloader starts with the write.

## SW47706 and SW47707 (LXSIP)

The SW47706 (VID `0x29BD`, PID `0x9086`) and the SW47707 are the same IC in two packages. LXSIP
reads and writes registers in the same HID reports as SWIP, only the register map is another one.
The PID is `0x9086` in the bootloader too, and the switch to DFUP needs no reconnect.
The protocol name is read at `0x0160`: `LXSIP` while the application is running, and `DFUPA1`,
`DFUPA2` or `DFUPB` in the bootloader. A device whose name is none of these is declined, which is
how the plugin tells LXSIP and SWIP devices apart.

| Register | Name                                                 |
|----------|------------------------------------------------------|
| `0x0130` | Version: boot, application and config                |
| `0x0160` | Protocol name, protocol version, VID and PID         |
| `0x0202` | Ready status, `0xA0` when the device is ready        |
| `0x0210` | Mode: `0` normal, `2` DFUP, `4` watchdog reset       |
| `0x0602` | Flash IAP control: address, size, status and command |
| `0x6010` | SRAM buffer for one 4KB block                        |

Firmware update flow:

1. **Detach**: Write mode `2` to `0x0210`, wait until the device is ready, give the bootloader
   500ms and poll the protocol name until it is `DFUP*`. The engine does not attach a device that
   could not be detached, so a device that was switched and does not get there is reset.
2. **Write**: Enter IAP mode (command `0x05`, status `0x11`). Then for every 4KB block: stage the
   data in the SRAM buffer 48 bytes at a time, and write it to flash (command `0x07`, status
   `0x13`). A block is written up to three times in total: the first write and two more if it
   fails. Exit IAP mode (command `0x06`, with the address and size of the last block), which
   verifies the image: the status is `0x16` to `0x1A` for success, and `0x21` to `0x26` for a
   failure.
3. **Attach**: Write mode `4` to reset the device. The engine attaches the device after a failed
   update too, so the device does not stay in the bootloader. The device is given 3 seconds to
   settle.

Every command is followed by polling the ready status, as the status of the command is only valid
when the device is ready.

| Type               | Size                    | Flash offset |
|--------------------|-------------------------|--------------|
| Application-only   | up to 112KB (`0x1C000`) | `0x3000`     |
| Boot + Application | 124KB (`0x1F000`)       | `0x0000`     |

The last block of an image is written with the size that is left, like the vendor's tool does.
The released application images are 112KB, which makes 28 blocks from `0x3000` to the end of flash.

The IC has two application banks. One update writes one bank, like the vendor's tool does:
writing the same application to the second bank (a second pass after the reset) and forcing the
bank that is written or loaded are not supported.

## Version Format

The device version used for update comparison consists of three application fields
(excluding the bootloader version):

`{core_ver}.{app_ver}.{param_ver}`

Example: `0000.0400.0000`

SW47702 reports the version of its application only, which is the core version of the device.
It is the major and minor version, in hexadecimal like the vendor's tool prints it:

`{core_major}.{core_minor}`

Example: `06.03`

The LXSIP devices (SW47706 and SW47707) report the major and minor version of the application
in the same way:

`{app_major}.{app_minor}`

Example: `00.16`

The version format is `plain`, so the versions are compared as strings. The `release` version
of the metainfo has to be written like the device reports it, with two upper case digits for
each part: `0A.01`, not `A.1` or `0a.01`.

The bootloader version is stored separately via `fu_device_set_version_bootloader()`
and is not included in upgrade/downgrade comparisons. This prevents false downgrade
detection when the boot firmware is updated independently of the application firmware.
It is written in the format of the device, `01.04` for SW47702 and the LXSIP devices.

A bootloader without an application reads the application version as `0xFF`. That would be the
highest version, so the update would be refused as a downgrade. The version of such a device is
the lowest one instead: `00.00` for SW47702 and the LXSIP devices, `0000.0000.0000` for SW42101
when all of its three fields are `0xFF`. The bootloader version is not set if it is `0xFF`.

## Communication Protocol

Uses HID Output Reports (Report ID `0x09`, 64-byte buffer).

Read response header is 4 bytes; payload data starts at offset 4.

The device is polled for READY and for the result of an update. A try that is not answered takes
as long as the HID timeout (2.5 seconds), so a poll is limited by its time (30 seconds) as well as
by the number of its tries.

## Quirk Use

This plugin uses the following plugin-specific quirks. The device class of an IC sets the ones that
it needs in its `init()`, and they can be set with `Flags` in the quirk file too.

### Flags:use-4k-mode

The device supports the 4KB update mode. The plugin sets it when the device is switched to DFUP and
says that it does, so it does not have to be set in the quirk file.

### Flags:check-result

The result code of the update, which the device reports after the watchdog reset, is polled and a
failure fails the update. Set for the SW47702.

### Flags:core-ver-only

The version of the device is the core version only, `{major}.{minor}`. Set for the SW47702.

### Flags:dfup-flag

The application only jumps to the bootloader when the DFUP flag of the setter is written too, and the
bootloader is not there for 3 to 5 seconds. Set for the SW47702.

## Vendor ID Security

The vendor ID is set from the HID vendor ID, in this instance set
to `HIDRAW:0x1FD2` for SW42101 and `HIDRAW:0x29BD` for SW47702 and SW47706/SW47707.

## External Interface Access

This plugin requires ioctl `HIDIOCSFEATURE` and `HIDIOCGFEATURE` access.

## Version Considerations

This plugin has been available since fwupd version `2.1.2`.
