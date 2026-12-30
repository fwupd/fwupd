---
title: Plugin: B.O.W Trackpad Keyboard (HID)
---

## Introduction

The B.O.W Trackpad Keyboard (`USB\VID_38DD&PID_0201`) exposes a vendor-defined HID
interface at `MI_03` (`EP 0x03 OUT` / `EP 0x83 IN`, 64-byte interrupt reports,
Report ID `0x0F`). This plugin performs firmware updates over that interface
without switching to the DFU PID.

## Firmware Format

The cabinet archive contains a raw `.bin` image with an `IBRW` information page
(256 bytes) followed by up to two encrypted regions (KB and TP). The plugin
validates the header, region alignment, bounds and overlap before writing.

This plugin supports the following protocol ID:

* `cn.bow.hid`

## GUID Generation

These devices use the standard USB DeviceInstanceId values, e.g.

* `USB\VID_38DD&PID_0201`

## Update Behavior

The device is updated in place: `IAP_UNLOCK`, `IAP_DATA` (56-byte chunks),
`IAP_UPDATE`, `IAP_VERIFY`, `IAP_RESTART`. After the restart the device
re-enumerates with the same VID/PID and serial; `NEEDS_REBOOT` is used.

## Vendor ID Security

The vendor ID is set from the runtime USB vendor, `USB:0x38DD`.

## External Interface Access

This plugin requires read/write access to `/dev/bus/usb`.
