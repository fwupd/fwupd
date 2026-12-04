---
title: Plugin: Genesys Logic
---

## Introduction

This plugin allows updating the Genesys Logic USB Hub devices.

* GL3521
* GL3523
* GL3525
* GL3590

Additionally, this plugin allows updating the MStar Semiconductor Scaler connected via an I²C bus.

* TSUM G

## Firmware Format

The daemon will decompress the cabinet archives and extract the firmware blob in an unspecified binary file format.

This plugin supports the following protocol IDs:

* `com.genesys.usbhub`
* `com.mstarsemi.scaler`

## GUID Generation

These devices use the standard USB DeviceInstanceId values for the USB Hub, e.g.

* `USB\VID_05E3&PID_0610` (quirk-only)

These devices use the standard USB DeviceInstanceId values for the HID under USB hub, e.g.

* `USB\VID_05E3&PID_0102` (quirk-only)

Additionally, some customized instance IDs are added. e.g.

* `USB\VID_03F0&PID_0610&IC_352330&BONDING_0F`
* `USB\VID_03F0&PID_0610&IC_352330&BONDING_0F&RUNMODE_M`
* `USB\VID_03F0&PID_0610&VENDOR_GENESYSLOGIC&IC_352330&BONDING_0F&PORTNUM_23&VENDORSUP_C09B5DD3-1A23-51D2-995A-F7366AAB3CA4`
* `USB\VID_05E3&PID_0630&PROJECT_1885D34D-0418-5EF8-8E69-4CEF77B6B6E8`
* `USB\VID_03F0&PID_0610&PUBKEY_AB859399-95B8-5817-B521-9AD8CC7F5BD6`

Additionally, if `build-parent-id` is set the parent VID and PID values are added too:

* `USB\VID_17EF&PID_1122&PVID_17EF&PPID_1121`

These devices also use custom GUID values for the Scaler, e.g.

* `GENESYS_SCALER\MSTAR_TSUM_G&PUBKEY_B335BDCE-7073-5D0E-9BD3-9B69C1A6899F&PANELREV_RIM101`

The Public Key is product-specific and is required to identify the product.

## Quirk Use

This plugin uses the following plugin-specific quirks:

### `Flags=has-mstar-scaler`

USB Hub has a MStar Semiconductor Scaler attached via I²C.

Since 1.7.6.

### `Flags=has-mstar-mst9u-scaler`

USB Hub has a MStar Semiconductor MST9U Scaler attached via I²C.

The MST9U keeps two 2 MiB banks, each starting with a copy of sBoot, which boots the bank with the
higher version. The update writes the older bank, or the second one when both are the same, from
0x20000 to the end of the 4 KiB sector holding the last byte of the image, like HP's updater; it
never touches sBoot (the first 0x20000) or anything from 0x1F0000 of the bank onwards. The sector
holding the bank info at 0x20000 is erased first and written last, and every sector is programmed
from its last page to its first, with the rest of the sector read back before its first page, so an
interrupted update leaves that bank without a version and the next attempt writes it again. The new
image only runs, and the panel revision only changes, after the monitor is power-cycled, so the
update asks for that and skips the version check. Until then the update refuses to run again, because it
would target the bank that is still running. The running bank is the one whose revision matches
the panel revision over DDC/CI. When both banks hold that revision, they are read back and compared:
if the images match, either may be read or rewritten; if they differ, the running bank cannot be
told apart, and both the read and the update refuse. The version
is the panel revision read over DDC/CI, e.g. `IIM251`. Old firmware does not answer the public-key
request, so the key is read from the image in the active bank before writing.

The firmware is the HP image as shipped, which ends with the signature, the public-key and an
`MTK_RSA_HEADER`, the last two XORed with `mstar`.

Since 2027.0

### `Flags=has-public-key`

Device has a public-key appended to firmware.

Since 1.8.0

### `Flags=pause-r2-cpu`

Pause R2 CPU.

Since 1.7.6

### `Flags=use-i2c-ch0`

Use I2C ch0.

Since 1.7.6

### `Flags=proxy-required`

A HID proxy must be found to use the USB hub device.

Since 2027.0

### `Flags=verify-project`

Verify the firmware project matches between device and firmware.

Since 2027.0

### GenesysUsbhubSwitchRequest

USB Hub Switch Request value.

* HP Mxfd FHD Monitors: `0xA1`
* HP U28 4K HDR Monitor: `0xA1`

Since 1.7.6.

### GenesysUsbhubReadRequest

USB Hub Read Request value.

* HP Mxfd FHD Monitors: `0xA2`
* HP U28 4K HDR Monitor: `0xA2`

Since 1.7.6.

### GenesysUsbhubWriteRequest

USB Hub Write Request value.

* HP Mxfd FHD Monitors: `0xA3`
* HP U28 4K HDR Monitor: `0xA3`

Since 1.7.6.

### GenesysUsbhubHidProxyId

The optional filter to use when finding the HID proxy, e.g. `USB\VID_273F&PID_1001`

Since 2027.0

### GenesysScalerDeviceTransferSize

Scaler Block size to use for transfers.

* MStar Semiconductor TSUM G: `0x40`

Since 1.7.6.

### GenesysScalerGpioOutputRegister

Scaler GPIO Output Register value.

* MStar Semiconductor TSUM G: `0x0426`
* MStar Semiconductor MST9U (HP U28): `0x0426`

Since 1.7.6.

### GenesysScalerGpioEnableRegister

Scaler GPIO Enable Register value.

* MStar Semiconductor TSUM G: `0x0428`
* MStar Semiconductor MST9U (HP U28): `0x0428`

Since 1.7.6.

### GenesysScalerGpioValue

Scaler GPIO value.

* MStar Semiconductor TSUM G: `0x01`
* MStar Semiconductor MST9U (HP U28): `0x01`

Since 1.7.6.

### GenesysScalerCfiFlashId

CFI Flash Id.

* HP M24fd USB-C Monitor: `0xC22016`
* HP M27fd USB-C Monitor: `0xC84016`
* HP U28 4K HDR Monitor: `0xEF4018`

Since 1.8.2.

## Firmware Bank Quirk Use

These parameters are used to configure and manage Genesys firmware banks.

This plugin uses the following plugin-specific quirks to indicate firmware bank detail:

### GenesysSupportDualBank

Indicates if dual-bank support is enabled.

Since 2.0.17

### GenesysSupportCodeSize

Indicatess if code size support is enabled.

Since 2.0.17

### GenesysHubBank1Address / GenesysHubBank2Address

Memory addresses for Hub bank 1 and 2.

Since 2.0.17

### GenesysHubBankCapacity

Capacity of the Hub bank.

Since 2.0.17

### GenesysDevBank1Address / GenesysDevBank2Address

Memory addresses for Device bank 1 and 2.

Since 2.0.17

### GenesysDevBankCapacity

Capacity of the Device bank.

Since 2.0.17

### GenesysPdBank1Address / GenesysPdBank2Address

Memory addresses for PD bank 1 and 2.

Since 2.0.17

### GenesysPdBankCapacity

Capacity of the PD bank.

Since 2.0.17

### GenesysCodesignBank1Address / GenesysCodesignBank2Address

Memory addresses for Codesign bank 1 and 2.

Since 2.0.17

### GenesysCodesignBankCapacity

Capacity of the Codesign bank.

Since 2.0.17

### GenesysFwDataMaxCount

Maximum count of firmware data.

Since 2.0.17

## Update Behavior

The devices are independently updated at runtime using USB control transfers.

The firmware is deployed when the device is in normal runtime mode, and the device will reset when the new firmware has been written.

The HP Mxfd FHD Monitors must be connected to host via the USB-C cable to apply an update. The devices remain functional during the update; the Scaler update is ~10 minute long.

## Vendor ID Security

The vendor ID is set from the USB vendor, for example set to `USB:0x03F0` for HP.

## External Interface Access

This plugin requires read/write access to `/dev/bus/usb`.

## Version Considerations

This plugin has been available since fwupd version `1.7.6`.
