---
title: Plugin: UEFI Secure Boot
---

## Introduction

The platform key (PK) specifies the machine owner, typically the OEM that created the laptop or
desktop.

Several device manufacturers decide to ship the default "AMI Test PK" platform key instead of a
Device Manufacturer specific one. This will cause an HSI-1 failure.

The EFI Key Exchange Key (also known as `KEK`) contains multiple certificates used to update the
`db`, all signed by the `PK`.

The EFI Signature Database (also known as `db`) contains multiple certificates, hashes and
signatures, all signed by the KEK.
The `db` is used to allow signed binaries to be run with SecureBoot enabled.

Updating the UEFI revocation database (also known as `dbx`) prevents starting EFI binaries with
known security issues, and is typically no longer done from a firmware update due to the risk of
the machine being "bricked" if the bootloader is not updated first.

This plugin also checks if the UEFI dbx contains all the most recent revoked checksums.
The result will be stored in an security attribute for HSI.

## Firmware Format

The daemon will decompress the cabinet archive and extract a firmware blob in `EFI_SIGNATURE_LIST`
format.
See <https://www.uefi.org/sites/default/files/resources/UEFI%20Spec%202_6.pdf> for details.

This plugin supports the following protocol ID:

* `org.uefi.dbx2`

## PK GUID Generation

These devices use the GUID constructed of the uppercase SHA256 of the X.509 certificate. e.g.

* `UEFI\CRT_{sha256}`

Additionally, the subject vendor and name are used if provided.

* `UEFI\VENDOR_{vendor}&NAME_{name}`

These GUIDs can be used to fulfill "other device" requirements when installing `KEK` updates.

## KEK GUID Generation

These devices use the GUID constructed of the uppercase SHA256 of the X.509 certificate. e.g.

* `UEFI\CRT_{sha256}`

Additionally, the subject vendor and name are used if provided.

* `UEFI\VENDOR_{vendor}&NAME_{name}`

## db GUID Generation

These devices use the GUID constructed of the uppercase SHA256 of the X.509 certificate. e.g.

* `UEFI\CRT_{sha256}`

If the device has been vendor-quirked with `use-db-default-ids` then the keys from `dbDefault`
are also added as a suffix:

* `UEFI\CRT_{sha256}&CRTD_{sha256}`

Additionally, the subject vendor and name are used if provided.

* `UEFI\VENDOR_{vendor}&NAME_{name}`

## dbx GUID Generation

These devices use the GUID constructed of the uppercase SHA256 of the X509
certificates found in the system KEK and optionally the EFI architecture. e.g.

* `UEFI\CRT_{sha256}` (quirk-only)
* `UEFI\CRT_{sha256}&ARCH_{arch}`

...where `arch` is typically one of `IA32`, `X64`, `ARM` or `AA64`

Additionally, the last listed dbx SHA256 checksum is added as a quirk-only GUID so that the version
can be corrected even when fwupd is operating 100% offline.

* `UEFI\CSUM_{sha256}`

## dbx SVN GUID Generation

Microsoft can also revoke old bootloaders by adding a Secure Version Number (SVN) to the `dbx`,
which is stored as a fake SHA256 hash that contains the SVN GUID and a `major.minor` version.
This is only supported when the system `db` contains a Microsoft X.509 certificate.

The update has to be signed by a certificate in the system `KEK`, and so this child device uses the
GUIDs constructed of the uppercase SHA256 of each `KEK` X.509 certificate, the EFI architecture and
the type. e.g.

* `UEFI\CRT_{sha256}&ARCH_{arch}&TYPE_SVN`

Additionally, each SVN found in the `dbx` is added as a quirk-only GUID so that the version can be
set from the quirk files:

* `UEFI\OWNER_{owner}&SVN_{svn}&VER_{version}` (quirk-only)

...where `owner` is the signature owner GUID, `svn` is the SVN GUID and `version` is the SVN
`major.minor` version, e.g.
`UEFI\OWNER_9D132B6C-59D5-4388-AB1C-185CFCB2EB92&SVN_9D132B61-59D5-4388-AB1C-185C3CB2EB92&VER_9.0`

The version can also be set from the metadata, but only by a release with a device checksum that
matches an SVN entry already in the `dbx`, e.g.
`<checksum type="sha256" target="device">01612b139dd5598843ab1c185c3cb2eb92000009000000000000000000000000</checksum>`
for SVN 9.0. Releases without a matching device checksum do not change the installed version.

## dbx Certificate Revocation GUID Generation

Old `db` certificates can be revoked by adding the exact same X.509 certificate to the `dbx`, for
instance revoking the *Microsoft Windows Production PCA 2011* certificate to block old Windows boot
managers. These child devices are only created for `db` certificates that are marked as revocable
in the quirk file, using the certificate key ID and the type:

* `UEFI\CRT_{keyid}&TYPE_REVOKE` (quirk-only)

The update payload is signed by the KEK, and so the child devices use the GUID constructed of the
uppercase SHA256 of each X.509 certificate found in the system KEK, the key ID of the certificate
being revoked, and the type. e.g.

* `UEFI\KEK_{sha256}&CRT_{keyid}&TYPE_REVOKE`

If the certificate is already present in the `dbx`, a quirk-only GUID is added so that the version
can be set from the quirk file, typically using the date the revocation was published:

* `UEFI\CRT_{keyid}&TYPE_REVOKE&STATE_REVOKED` (quirk-only)

e.g.

    [UEFI\CRT_1A8B6903D64CC9AD09D12FCB355663A458A09EF0&TYPE_REVOKE]
    Flags = revocable
    [UEFI\CRT_1A8B6903D64CC9AD09D12FCB355663A458A09EF0&TYPE_REVOKE&STATE_REVOKED]
    VersionRaw = 20240409

The device is inhibited if the `db` does not contain a newer certificate with the same subject
vendor and name, e.g. *Windows UEFI CA 2023* to replace *Microsoft Windows Production PCA 2011*.
Before the update is deployed, the bootloaders in `BootOrder` and the Windows Boot Manager on each
ESP are checked to ensure they are not signed by, or issued by, the certificate being revoked.
These checks are best-effort: `BootOrder` entries that do not use a hard drive device path (e.g.
network or removable media), no ESP being found, and files that cannot be parsed as PE binaries are
skipped rather than blocking the update.

Revoking certificates is enabled by default, but can be disabled using `RevokeCertificates=false`
in the `[uefi_boot]` section of `fwupd.conf`.

## Comparing dbx Versions

Earlier versions of fwupd used the `org.uefi.dbx` protocol which counted the number of Microsoft
hashes in the local `dbx` file and in the firmware payload.

The equivalent versions are given below:

### x64

| Old Version | New Version |
|-------------|-------------|
| `9`         | `20100307`  |
| `13`        | `20140413`  |
| `77`        | `20160809`  |
| `190`       | `20200701`  |
| `211`       | `20210401`  |
| `217`       | `20220801`  |
| `220`       | `20230301`  |
| `371`       | `20230501`  |

### aarch64

| Old Version | New Version |
|-------------|-------------|
| `19`        | `20200729`  |
| `21`        | `20210401`  |
| `22`        | `20220801`  |
| `26`        | `20230501`  |

### i386

| Old Version | New Version |
|-------------|-------------|
| `41`        | `20200701`  |
| `55`        | `20210401`  |
| `57`        | `20230301`  |
| `89`        | `20230501`  |

## Metadata

Microsoft actually removes checksums in some UEFI dbx updates, which is probably a result of OEM
pressure about SPI usage -- but local dbx updates are append-only.
This means that if you remove hashes then you can have a different number of dbx checksums on your
machine depending on whether you went `A→B→C→D` or `A→D`...

In these cases we look at the *last-entry* dbx checksum and compare to the set we know, either from
the quirk files, local metadata, or remote metadata from the LVFS.

The `org.linuxfoundation.dbx.*.firmware` components will match against a hash of the system PK.
The latest cabinet archive can also be installed into the `vendor-firmware`
remote found in `/usr/share/fwupd/remotes.d/vendor/firmware/` which allows the version-fixup to work
even when offline -- although using the LVFS source is recommended for most users.

> [!TIP]
> The *last-entry checksum* can be found from the
> `fwupdtool firmware-parse DBXUpdate-$VERSION$.x64.bin efi-signature-list` command.

## Update Behavior

The firmware is deployed when the machine is in normal runtime mode, but it is only activated when
the system is restarted.

## Quirk Use

This plugin uses the following plugin-specific quirks:

### `Flags=revocable`

The `db` certificate can be revoked by adding it to the `dbx`.

Since: 2027.0

### `Flags=use-db-default-ids`

Use the contents of `dbDefault` to build the instance ID.

For instance, for HP machines we want to only offer the 2023 UEFI db update to machines with
firmware new enough to not be bricked. We can identify these by looking at `dbDefault` and matching
the 2011 CA in `db` and the 2023 CA in `dbDefault`. e.g.
`UEFI\CRT_E30CF09DABEAB32A6E3B07A7135245DE05FFB658&CRTD_7CD7437C555F89E7C2B50E21937E420C4E583E80`

Since: 2.1.5

### `Flags=no-dbx-updates`

This HWID flag inhibits the dbx device, so no dbx update is offered. Use it for system firmware
that cannot accept a dbx update.

Since: 1.8.0

### `Flags=no-kek-updates`

This HWID flag inhibits the KEK device, so no KEK update is offered. Use it for system firmware
that rejects an authenticated append to the `KEK` EFI variable with `EFI_INVALID_PARAMETER`.

Since: 2027.0

## Vendor ID Security

The vendor ID is set from the certificate vendor, e.g. `UEFI:Microsoft`.

## External Interface Access

This plugin requires:

* Read and write access to `/sys/firmware/efi/efivars`

## Version Considerations

UEFI dbx updates have been available since fwupd version `1.5.0` with `org.uefi.dbx2`
being available in fwupd 1.9.27 (from the 1.9.x series) and 2.0.4 (from the 2.0.x series).

This plugin has been available since fwupd version `2027.0`.
