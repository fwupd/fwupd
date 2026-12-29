---
title: Plugin: Ilitek TDDI
---

## Introduction

This plugin updates the firmware of ILITEK TDDI touch controllers, such as the
ILI79900A, which are enumerated via HID-over-I2C.

The ILI79900A is a cascaded pair of ICs. The SPI flash is attached to the
master IC, so only the master is updated and every command selects it.

## Firmware Format

The daemon will decompress the cabinet archive and extract a firmware blob in
the Intel HEX format written by the ILITEK tools, with extra record types for
the list of flash blocks. Each block ends with a CRC-32/MPEG-2 of its contents.
The bootloader block is never written.

This plugin supports the following protocol ID:

* `tw.com.ilitek.tddi`

## GUID Generation

These devices use the standard DeviceInstanceId values, e.g.

* `HIDRAW\VEN_222A&DEV_FFF1`

Different ILITEK chips can use the same HID product ID, so an additional
instance ID is added with the chip ID read from the IC, and firmware should be
released for this one:

* `HIDRAW\VEN_222A&DEV_FFF1&CHIP_799000`

## Update Behavior

The device is switched into bootloader mode, where the touchscreen does not
work. The SPI flash is unlocked, each block is erased, written and checked
against the CRC computed by the IC, and the flash is locked again, even if the
write failed. A whole chip reset then starts the new firmware on the same hidraw
node.

If an update is interrupted, the device stays in bootloader mode and reports
version `0.0.0.0`, so that any firmware can be installed.

## Vendor ID Security

The vendor ID is set from the HID vendor, in this instance set to `HIDRAW:0x222A`

## Quirk Use

The SPI flash is identified by its JEDEC ID, which is used to look up the
quirks of e.g. `CFI\FLASHID_205015`. The bits of status registers 1, 2 and 3 of
each flash part are described with the following quirks, with register 1 in the
lowest byte.
Updates are refused if the lock or unlock mask is missing. The values and the OTP
mask default to zero.

### IlitekTddiFlashLockMask

The status bits to change after the update, both those to set and those to clear.

Since: 2027.0

### IlitekTddiFlashLockValue

The values of the `IlitekTddiFlashLockMask` bits after the update.

Since: 2027.0

### IlitekTddiFlashUnlockMask

The status bits to change during the update, both those to set and those to clear.

Since: 2027.0

### IlitekTddiFlashUnlockValue

The values of the `IlitekTddiFlashUnlockMask` bits during the update, which should
still protect the bootloader.

Since: 2027.0

### IlitekTddiFlashOtpMask

The status bits that are set when the status register is permanently locked.

Since: 2027.0

## External Interface Access

This plugin requires ioctl access to `HIDIOCSFEATURE` and `HIDIOCGFEATURE`, and
read and write access to `/dev/hidraw*`.

## Version Considerations

This plugin has been available since fwupd version `2027.0`.
