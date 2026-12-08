# lxs-touch

## Introduction

This plugin supports firmware updates for the LX Semicon SW42101 and SW47702 touch controllers. It
communicates over the HID RAW interface (hidraw). Both speak SWIP.

### Protocol Modes

- **SWIP (Software In-Protocol)**: Normal touch operation mode. Version and panel information can be queried.
- **DFUP (Device Firmware Upgrade Protocol)**: Bootloader mode dedicated to firmware updates.

### Firmware Update Flow

This is the flow of the SW42101. The SW47702 differs in a few steps (see below).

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

`lxs-touch.quirk` decides which devices are offered to this plugin, by VID and PID, and which
device class handles each one with `GType`. A new PID needs a section of its own.

| VID      | PID      | IC      | `GType`                   |
|----------|----------|---------|---------------------------|
| `0x1FD2` | `0x5010` | SW42101 | `FuLxsTouchDevice`        |
| `0x1FD2` | `0xB011` | SW42101 | `FuLxsTouchDevice`        |
| `0x29BD` | `0x9082` | SW47702 | `FuLxsTouchSw47702Device` |

The SW47702 keeps its VID and PID when it is in the bootloader, so one quirk section covers both
modes of the IC. The protocol name read from the device tells the modes apart (`DFUP` or `SWIP`),
and a device that was left in the bootloader, for example by an interrupted update, is found like
any other and is not switched again. The SW42101 is listed with a second PID.

A class verifies the protocol when the device is opened and declines a device that speaks another
one, so a wrong `GType` in the quirk file is reported when the device is opened.

The protocol ID of a device is declared using `fu_device_add_protocol()`, and the firmware must use
the same value as `LVFS::UpdateProtocol`. All the ICs use `com.lxsemicon.touch`.

## SW47702 (VID `0x29BD`, PID `0x9082`)

Selected by its quirk section (`GType = FuLxsTouchSw47702Device`). Differences from SW42101:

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

## Version Format

The device version used for update comparison consists of three application fields
(excluding the bootloader version):

`{core_ver}.{app_ver}.{param_ver}`

Example: `0000.0400.0000`

SW47702 reports the version of its application only, which is the core version of the device.
It is the major and minor version, in lower case hexadecimal without leading zeros
(`fu_version_from_uint16_hex()`, so the digits are the ones the vendor's tool prints):

`{core_major}.{core_minor}`

Example: `6.3` for the register value `0x0603`

The version format of the SW47702 is `pair`, so the `release` version of the metainfo has to be
written like the device reports it, without leading zeros: `6.3`, not `06.03`, and
`LVFS::VersionFormat` is `pair`. A test firmware may have a version with hexadecimal letters
(`ff.1`): it is shown like that, but it is not a valid `pair` and fwupd warns about it. This does
not apply to the SW42101, which keeps the format `plain` and the version
`{core_ver}.{app_ver}.{param_ver}` as above.

The bootloader version is stored separately via `fu_device_set_version_bootloader()`
and is not included in upgrade/downgrade comparisons. This prevents false downgrade
detection when the boot firmware is updated independently of the application firmware.
It is written in the format of the device, `1.4` for SW47702.

A bootloader without an application reads the application version as `0xFF`. That would be the
highest version, so the update would be refused as a downgrade. The version of such a device is
the lowest one instead: `0.0` for SW47702, `0000.0000.0000` for SW42101
when all of its three fields are `0xFF`. The bootloader version is not set (or cleared) if it is `0xFF`.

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

### Flags:attach-reset

The engine attaches the device after a failed update too. If the device is still in the bootloader,
and so without a touch screen, it is reset. Set for the SW47702.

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
to `HIDRAW:0x1FD2` for SW42101 and `HIDRAW:0x29BD` for SW47702.

## External Interface Access

This plugin requires ioctl `HIDIOCSFEATURE` and `HIDIOCGFEATURE` access.

## Version Considerations

This plugin has been available since fwupd version `2.1.2`.
