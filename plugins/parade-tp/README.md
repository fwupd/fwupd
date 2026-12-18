---
title: Plugin: Parade Touchscreen
---

## Introduction

This plugin allows updating Parade Technologies touchscreen controllers using the HID protocol.
Devices are enumerated using HIDRAW.

## Firmware Format

The daemon will decompress the cabinet archive and extract a firmware blob in
a packed binary file format.

This plugin supports the following protocol ID:

* `com.paradetech.pip`

## GUID Generation

These devices use the standard HIDRAW DeviceInstanceId values, e.g.

* `HIDRAW\VEN_1DA0&DEV_3087`

## Update Behavior

The device is switched into bootloader mode once, where the touchscreen is nonfunctional. Each
matching image is erased and written, and the device is then switched back
to active mode.

If an update is interrupted the device remains in bootloader mode, reports version `0.0.0.0`, and
can be updated again.

## Vendor ID Security

The vendor ID is set from the HID vendor, e.g. `HIDRAW:0x1DA0`

## Quirk Use

This plugin does not use any plugin-specific quirks.

## External Interface Access

This plugin requires read/write access to `/dev/hidraw`.

## Version Considerations

This plugin has been available since fwupd version `2027.0`.