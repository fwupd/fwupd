---
title: Plugin: Realtek Billboard
---

## Introduction

This plugin updates the firmware of Realtek USB bridge devices. Two kinds of device are supported:

* **USB Billboard Class** (USB class `0x11`), where the device exposes its characteristics to the
  operating system and the vendor control transfers are used to program the on-board flash.
* **Vendor HID interface**, where all the commands are carried in HID input and output reports
  rather than in vendor control transfers, so the device is claimed as a `FuHidDevice` and the ISP
  flow is run from the runtime firmware.

## Firmware Format

The daemon will decompress the cabinet archive and extract a raw binary firmware blob.
There is no specific header or container format; the payload is the flash contents of the device,
written in chunks of at most 256 bytes.

This plugin supports the following protocol IDs:

* `com.realtek.billboard`
* `com.realtek.scaler-hid`

## Billboard-Protocol Commands

These commands are carried over vendor control transfers with `wIndex = 0x0000` and the opcode in
the low byte of `wValue`.
Every reply starts with a one byte `bRequest` echo, and all commands with an opcode repeat it as a
second echo byte.
A reply of `0x00` to a command that reports a result means failure, `0x01` means success.
Reset is the exception: it has no data stage and no reply, so the device reports failure with a
STALL on the status stage.

| bmRequestType | bRequest | wValue | wLength | Reply |
| --- | --- | --- | --- | --- |
| `0xC0` | `0x20` | `0x0000` | 3 | `0x20` + 2 byte FW version |
| `0xC0` | `0x21` | `0x0001` | 7 | `0x21` + `0x01` + 4 byte addr + 1 byte len |
| `0x40` | `0x21` | `0x0002` | len | Project ID to verify |
| `0xC0` | `0x21` | `0x0003` | 3 | `0x21` + `0x03` + 1 byte result |
| `0xC0` | `0x22` | `0x0001` | 3 | `0x22` + `0x01` + 1 byte result |
| `0x40` | `0x22` | `0x0002` | len | Firmware data |
| `0xC0` | `0x22` | `0x0003` | 3 | `0x22` + `0x03` + 1 byte result |
| `0x40` | `0x23` | `0x0000` | 0 | none, STALL means failure |

## HID-Protocol Commands

Every command except `FW Update Write data` uses this 32 byte header, sent as a HID output report
and optionally followed by a data stage. Commands with the `0xC0` direction byte produce a reply
that is fetched with a HID input report.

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

The `data block length` field has a different meaning depending on the direction:

* for a write command it is the length of the data stage that follows the header, so the
  command is `0x20 + data block length` bytes long;
* for a read command it is the length of the reply fetched with the input report, including
  the echoed command byte and, for commands with an opcode, the opcode echo, so the request
  is only the 32 byte header.

The output report is always padded with zeroes to 288 bytes regardless of the command, so the
device takes the real payload length from the header. The data block length may not exceed 256
bytes, i.e. the 32 byte header followed by up to 256 bytes of data.

| Direction | Command ID | Opcode | Data block len | Payload |
|---|---|---|---|---|
| `0xC0` | `0x20` | — | 3 | reply: `0x20` + 2 byte version |
| `0xC0` | `0x21` | `0x01` | 7 | reply: `0x21` `0x01` + 4 byte addr (big-endian) + 1 byte len |
| `0x40` | `0x21` | `0x02` | len | Project ID to verify |
| `0xC0` | `0x21` | `0x03` | 3 | reply: `0x21` `0x03` + 1 byte result |
| `0xC0` | `0x22` | `0x01` | 3 | reply: `0x22` `0x01` + 1 byte result |
| `0xC0` | `0x22` | `0x03` | 3 | reply: `0x22` `0x03` + 1 byte result |
| `0x40` | `0x23` | — | 0 | none |

A result byte of `0x00` means failure and `0x01` means success.

The `addr` of the `GetProjectIDAddressInfo` reply is the one big-endian field in the protocol, all
the other fields are little-endian.

### HID WriteData Packets

`FW Update Write data` uses its own 32 byte header rather than the shared command header, so the
firmware data still starts at the same offset:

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

* `USB\VID_32AC&PID_0029`
* `USB\VID_0BDA&PID_2722`

## Update Behavior

The update is a five step sequence, the same for both transports:

1. `GetProjectIDAddressInfo` is used to find where the Project ID lives in the
   image, that region of the new image is sent with `SetVerifyProjectID`, and
   `GetVerifyProjectIDResult` confirms the device accepted it, so an image built
   for a different project is rejected before anything is written. The device
   reports the offset relative to the start of the image, not an absolute flash
   address, so it is used to seek directly into the payload.
2. `FW Update Start` initializes the update and erases the bank the new image is written to.
3. The image is streamed with `FW Update Write data`, carrying up to 256 bytes of firmware payload
   per packet.
4. `FW Update Finish` commits the image and makes the device check it.
5. `Reset` starts the device running the new image.

The billboard function keeps running while the flash is written, but `Reset` takes the device off
the bus, so the daemon waits for it to re-enumerate and only then reads the new version back.
A Billboard device must be plugged into a USB-C port that exposes the Billboard function.

The HID interface does not answer anything while the erase runs, so the daemon waits a fixed
second after `FW Update Start` before sending the first data packet, and the packet is not
retried as the write path is armed by the device main loop a moment later. Since `Start` only
erases the bank the new image is written to rather than the whole chip, that second is ample and
the device keeps running the current image until `Reset` starts the new one.
The reset reboots the scaler, so the device may take much longer than the default to come back on
the bus, and the user may have to replug it.

## Vendor ID Security

The vendor ID is set from the USB vendor, in this instance set to `USB:0x32AC` or `USB:0x0BDA`.

## External Interface Access

This plugin requires read/write access to `/dev/bus/usb`.

## Version Considerations

This plugin has been available since fwupd version `2027.0`.
