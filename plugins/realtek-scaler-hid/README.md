---
title: Plugin: Realtek Scaler HID
---
## Introduction

This plugin updates the firmware of Realtek scaler controllers that expose a
vendor HID interface. All the commands are carried in HID input and output
reports rather than in vendor control transfers, so the device is claimed as a
`FuHidDevice` and the ISP flow is run from the runtime firmware.

## Firmware Format

The daemon will decompress the cabinet archive and extract a raw binary
firmware blob. There is no specific header or container format; the payload is
the flash contents of the device, written in packets of at most 256 data bytes.

This plugin supports the following protocol ID:

* `com.realtek.scaler-hid`

## HID-Protocol Commands

Every command is a 32 byte header sent as a HID output report, optionally
followed by a data stage. Commands with the `0xC0` direction byte produce a
reply that is fetched with a HID input report.

| Offset | Size | Contents |
|---|---|---|
| `0x00` | 4 | reserved |
| `0x04` | 4 | data block length, u32le |
| `0x08` | 4 | reserved |
| `0x0C` | 1 | direction: `0x40` write, `0xC0` read |
| `0x0D` | 1 | command ID: `0x20` `0x21` `0x22` `0x23` |
| `0x0E` | 1 | reserved |
| `0x0F` | 1 | opcode |
| `0x10` | 16 | reserved |

The data block length is the length of the data following the header for a
write command, and the length of the expected reply for a read command. The
request packet is therefore always `0x20 + data block length` bytes long, and a
single packet may not exceed 288 bytes, i.e. the 32 byte header and up to 256
bytes of data.

| Direction | Command ID | Opcode | Data block len | Payload |
|---|---|---|---|---|
| `0xC0` | `0x20` | — | 3 | reply: `0x20` + 2 byte version |
| `0xC0` | `0x21` | `0x01` | 7 | reply: `0x21` `0x01` + 4 byte addr (big-endian) + 1 byte len |
| `0x40` | `0x21` | `0x02` | len | Project ID to verify |
| `0xC0` | `0x21` | `0x03` | 3 | reply: `0x21` `0x03` + 1 byte result |
| `0xC0` | `0x22` | `0x01` | 3 | reply: `0x22` `0x01` + 1 byte result |
| `0x40` | `0x22` | `0x02` | len | firmware data, see below |
| `0xC0` | `0x22` | `0x03` | 3 | reply: `0x22` `0x03` + 1 byte result |
| `0x40` | `0x23` | — | 0 | none |

A result byte of `0x00` means failure and `0x01` means success.

The `addr` of the `GetProjectIDAddressInfo` reply is the one big-endian field in
the protocol, all the other fields are little-endian.

### WriteData Packets

`FW Update Write data` uses its own 32 byte header rather than the shared
command header, so the firmware data still starts at the same offset:

| Offset | Size | Contents |
|---|---|---|
| `0x00` | 4 | signature, always `0x00000001` |
| `0x04` | 4 | data block length, u32le |
| `0x08` | 4 | reserved |
| `0x0C` | 4 | packet type, always `0x00000004` |
| `0x10` | 4 | transfer type, always `0x00000003` |
| `0x14` | 4 | packet opcode, always `0x00000001` |
| `0x18` | 4 | total firmware length, u32le |
| `0x1C` | 4 | offset of this chunk within the image, u32le |
| `0x20` | ≤256 | firmware data, pure data with no header |

## GUID Generation

These devices use the standard USB Device InstanceId values, e.g.

* `USB\VID_0BDA&PID_2722`

## Update Behavior

The update is a five step sequence:

1. `GetProjectIDAddressInfo` is used to find where the Project ID lives in the
   image, that region of the new image is sent with `VerifyProjectIDAddr`, and
   `GetProjectVerifyResult` confirms the device accepted it, so an image built
   for a different project is rejected before anything is written. The device
   reports the offset relative to the start of the image, not an absolute flash
   address, so it is used to seek directly into the payload. The offset is
   big-endian, so it has to be byte swapped before it is used as a seek.
2. `FW Update Start` erases the flash and gets the device ready for data.
3. The image is streamed with `FW Update Write data`, one packet per control
   transfer, carrying at most 256 bytes of pure firmware data.
4. `FW Update Finish` commits the image and makes the device check it.
5. `Reset` starts the device running the new image.

`Reset` takes the device off the bus, so the daemon waits for it to
re-enumerate and only then reads the new version back.

## Vendor ID Security

The vendor ID is set from the USB vendor, in this instance set to `USB:0x0BDA`
only when the USB device vendor matches.

## External Interface Access

This plugin requires the following access:

* USB device — `USB\VID_0BDA&PID_2722`
