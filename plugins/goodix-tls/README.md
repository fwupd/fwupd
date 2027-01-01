---
title: Plugin: Goodix TLS Fingerprint Sensor
---

## Introduction

This plugin updates the firmware of Goodix fingerprint sensors that send images to the host over a
TLS-PSK channel, rather than matching the finger on the sensor itself. For the latter see the
`goodix-moc` plugin.

These sensors were sold with a Windows driver that replaces the sensor firmware when required. The
free software drivers need newer firmware than some of them shipped with.

## Firmware Format

The daemon will decompress the cabinet archive and extract a raw binary firmware blob, which is the
contents of the application flash.

Each image contains one or more strings such as `GF3268_RTSEC_APP_10037`, which are used to read the
version and to check that the image is for the connected sensor. This is done before the existing
firmware is erased.

This plugin supports the following protocol ID:

* `com.goodix.tls`

## GUID Generation

These devices use the standard USB DeviceInstanceId values, e.g.

* `USB\VID_27C6&PID_55B4`

## Quirk Use

This plugin uses the following plugin-specific quirks:

### GoodixTlsFirmwareName

The firmware name the sensor reports, without the version, e.g. `GF3268_RTSEC_APP`.

Since: 2027.0

## Update Behavior

The device usually presents in runtime mode. The only way to enter the bootloader is to erase the
firmware, which happens on detach. The device then re-enumerates with the same USB VID and PID, but
reports the bootloader version instead of the firmware version.

In bootloader mode the pre-shared key is set if required, the firmware is written and then checked
by the sensor, and on attach the device is restarted into the new firmware.

If the update fails then the device stays in bootloader mode, where the update can be tried again.
The firmware is then erased again, as some of the blocks may have been written already. The device
does not re-enumerate in this case. The bootloader itself is never erased or written.

**NOTE:** The old firmware cannot be read back from the sensor, and so it can only be restored if
there is a copy of that version.

**NOTE:** The sensor verifies the image with a key derived from the pre-shared key, and that cannot
be read from the sensor. The plugin sets the same key of 32 zero bytes that the free software
drivers use, which replaces the key set by Windows. The Windows driver has to set its own key again
before the sensor can be used there.

## Protocol

Every message is wrapped in a pack, which is padded with zeros to a multiple of 64 bytes. Each 64
bytes has to be sent as a separate bulk transfer to endpoint `0x01`, and replies are read from
endpoint `0x82`. All the integers are little endian.

| Part | Contents |
| --- | --- |
| Pack | `0xA0`, 2 byte message size, sum of the previous 3 bytes, message |
| Message | 1 byte command, 2 byte payload size plus one, payload, checksum |

The message checksum is `0xAA` minus the sum of all the previous bytes in the message.
The sensor acknowledges each command with a `0xB0` message, where the payload is the command and a
flags byte with the lowest bit set. Some commands then send a reply using the same command byte.

| Command | Payload | Reply |
| --- | --- | --- |
| `0xA8` firmware version | 2 zero bytes | version string |
| `0xF6` bootloader version | `0x19 0x00` | version string, not NUL terminated |
| `0xA4` erase firmware | `0x00`, delay | none, re-enumerates if in runtime mode |
| `0xE4` read key hash | tag `0xBB020007`, 4 zero bytes | `0x00`, tag, size, hash |
| `0xE0` write key | tag `0xBB010003`, size, wrapped key | `0x00` on success |
| `0xF0` write firmware | offset, size, up to 256 bytes of data | `0x01` on success |
| `0xF4` check firmware | offset, size, CRC-32/MPEG-2, HMAC-SHA256 | `0x01` on success |
| `0xA2` restart | `0x02`, delay | none, re-enumerates |

In bootloader mode `0xA8` returns the bootloader version, and `0xF6` must not be used as the sensor
never replies. The command `0xF8` erases the bootloader, and is deliberately not implemented.

The HMAC key is `HMAC-SHA256(SHA256(premaster), 01 02 .. 40)`, where the premaster secret is the
2 byte big endian key size and the key, repeated twice.

The wrapped key is a 16 byte IV, then the key with PKCS#7 padding encrypted using AES-128-CBC, then
the HMAC-SHA256 of the encrypted key. The constants used are the same for all sensors, and were
found by the [goodix-521d-linux](https://github.com/Iverik/goodix-521d-linux) project.

The protocol was documented by the [goodix-fp-dump](https://github.com/mpi3d/goodix-fp-dump) project
and from the behavior of the Windows driver.

## Tested Hardware

| Sensor | Bootloader | From | To | Using |
| --- | --- | --- | --- | --- |
| `27C6:55B4`, Lenovo IdeaPad S540-14API | `10013` | `10024` | `10037` | standalone script |
| `27C6:55B4`, Lenovo IdeaPad S540-14API | `10013` | `10037` | `10037` | this plugin |
| `27C6:55B4`, Lenovo IdeaPad S540-14API | `10013` | `10037` | `10024` | this plugin |
| `27C6:55B4`, Lenovo IdeaPad S540-14API | `10013` | `10024` | `10037` | this plugin |

The standalone script replaced a different key with the all-zero key. The sensor already had that
key when the plugin was used, so setting it was tested with a modified plugin that always writes the
key.

Recovery was tested on the same sensor by writing only the first 16 KiB of `10024` in bootloader
mode, and then installing `10037` using this plugin.

## Vendor ID Security

The vendor ID is set from the USB vendor, in this instance set to `USB:0x27C6`

## External Interface Access

This plugin requires read/write access to `/dev/bus/usb`.

## Version Considerations

This plugin has been available since fwupd version `2027.0`.
