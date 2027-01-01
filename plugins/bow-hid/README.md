---
title: Plugin: B.O.W Trackpad Keyboard (HID)
---

## Introduction

The Trackpad Keyboard from Shenzhen Hangshi (brand B.O.W, `USB\VID_38DD&PID_0201`)
exposes a vendor-defined HID interface at `MI_03` (`EP 0x03 OUT` / `EP 0x83 IN`,
64-byte interrupt reports, Report ID `0x0F`). This plugin performs firmware
updates over that interface without switching to the DFU PID.

## Firmware Format

The cabinet archive contains a raw `.bin` image with an `IBRW` information page
(256 bytes) followed by up to two encrypted regions (KB and TP). The header and
region descriptors are parsed with `fu-bow-hid.rs` structs, and each present
region is represented as a `FuBowHidImage` GObject. The plugin validates the
header, region alignment, bounds and overlap before writing; at least one region
must be present and no region may overlap the information page. The parent
firmware version is taken from the KB region version.

This plugin supports the following protocol ID:

* `cn.bow.hid`

## Version

The device version is read from `GET_KB_VERSION` (`0x01`) as a 16-bit BCD value:
high byte is the KB version, low byte is the TP version (e.g. `0x0206` → `2.6`).
The USB `bcdDevice` is fixed and is not used for version comparison.

## GUID Generation

These devices use the standard USB DeviceInstanceId values, e.g.

* `USB\VID_38DD&PID_0201`

## Update Behavior

The device is updated in place: `IAP_UNLOCK`, `IAP_DATA` (56-byte chunks),
`IAP_UPDATE`, `IAP_VERIFY`, `IAP_RESTART`. After `IAP_RESTART` the device
disconnects and re-enumerates with the same VID/PID and serial. The plugin sets
`FU_DEVICE_REMOVE_DELAY_RE_ENUMERATE` during initialization and
`FWUPD_DEVICE_FLAG_WAIT_FOR_REPLUG` in `->attach` so the engine waits for the
replacement USB device before reloading. No host reboot is required.

## Vendor ID Security

The vendor ID is set from the runtime USB vendor, `USB:0x38DD`. The vendor name
is mapped from `[USB\VID_38DD]` in `data/vendors.quirk` to `Shenzhen Hangshi`.

## External Interface Access

This plugin requires read/write access to `/dev/bus/usb`.
