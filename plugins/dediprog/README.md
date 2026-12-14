---
title: Plugin: Dediprog
---

## Introduction

The Dediprog SF600 is a USB in-system SPI flash programmer. This plugin exposes the SPI flash
attached to the programmer as a device that can be read, written and verified.

> [!WARNING]
> The SF600 powers the target flash itself. The voltage is not known in advance, so it is probed
> from the lowest setting (1.8V) upwards until a flash chip responds, as the vendor tool does.

Flash chips larger than 16MiB are accessed using 4-byte addressing, and the programmer firmware
must be at least version `6.9.0`.

The flash chip must be described in `dediprog-chips.quirk`, which is generated from the vendor
chip database using `contrib/dediprog-chipdb-to-quirk.py`. Only chips that use the generic read and
page program sequence are included; chips needing a different one (AAI programming, multi-die,
octal, SST26, AT45, NAND, ...) are deliberately left out and will be refused.

## Firmware Format

The daemon will decompress the cabinet archive and extract a firmware blob of unspecified format.
The image size must be a multiple of the flash page size.

This plugin supports the following protocol ID:

- `org.jedec.cfi`

## GUID Generation

These devices use the standard USB DeviceInstanceId values, e.g.

- `USB\VID_0483&PID_DADA`

## Update Behavior

The device programs devices in raw mode, and can best be used with `fwupdtool`.

To backup the contents of a SPI device use
`sudo fwupdtool --plugins dediprog firmware-dump backup.bin` and keep it somewhere safe.

To write an image, use `sudo fwupdtool --plugins dediprog write-blob firmware.bin`.

> [!WARNING]
> Writing erases the entire flash chip, even if the image is smaller than the chip. Only the bytes
> of the image are written and verified, so any other contents are lost. To restore every byte, a
> full-chip image, for instance the backup, must be written.

## Quirk Use

This plugin uses the following plugin-specific quirks:

### Flags=dediprog-supported

The flash chip is known to work with the read and page program sequence used by this plugin. Chips
without this flag can be detected but are refused for dumping and writing, even if a size is
known, e.g. from `cfi.quirk`.

Since: 2027.0

### DediprogChipEraseTime

The longest time in seconds the flash chip takes to erase, e.g. `300`. If unset a default of 600
seconds is used.

Since: 2027.0

## Vendor ID Security

The vendor ID is set from the USB vendor, in this instance set to `USB:0x0483`

## External Interface Access

This plugin requires read/write access to `/dev/bus/usb`.

## Version Considerations

This plugin has been available since fwupd version `2027.0`.
