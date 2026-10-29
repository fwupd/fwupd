---
title: Plugin: Realtek RTS54HID
---

## Introduction

This plugin allows the user to update any supported hub and attached downstream
ICs using a custom HID-based flashing protocol. It does not support any RTS54xx
device using the HUB update protocol.

## Firmware Format

The daemon will decompress the cabinet archive and extract a firmware blob in
an unspecified binary file format.

This plugin supports the following protocol ID:

* `com.realtek.rts54`

## GUID Generation

These devices use the standard USB DeviceInstanceId values, e.g.

* `USB\VID_0BDA&PID_1100`

## Update Behavior

The firmware is deployed when the device is in normal runtime mode. Whether the
device resets when the new firmware has been written depends on the device
configuration: the hub always resets, but child PD devices only reset if the
`reset-after-update` flag is set using a quirk.

## Vendor ID Security

The vendor ID is set from the USB vendor, in this instance set to `USB:0x0BDA`

## External Interface Access

This plugin requires read/write access to `/dev/bus/usb`.

## Version Considerations

This plugin has been available since fwupd version `2027.0`.
