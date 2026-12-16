// Copyright 2026 Advanced Micro Devices Inc.
// SPDX-License-Identifier: LGPL-2.1-or-later OR MIT

// PLDM firmware update package, as defined by DMTF DSP0267.
// The fixed-size leading portion of each table is described here; the
// trailing variable-length fields (version strings, descriptors, bitmaps
// and package data) are read by C code.

// DSP0267 Table 20 -- string type values
#[repr(u8)]
enum FuPldmStringType {
    Unknown = 0x00,
    Ascii = 0x01,
    Utf8 = 0x02,
    Utf16 = 0x03,
    Utf16Le = 0x04,
    Utf16Be = 0x05,
}

// DSP0267 Table 7 -- descriptor identifier table
#[derive(ToString)]
#[repr(u16le)]
enum FuPldmDescriptorType {
    PciVendorId = 0x0000,
    IanaEnterpriseId = 0x0001,
    Uuid = 0x0002,
    PnpVendorId = 0x0003,
    AcpiVendorId = 0x0004,
    PciDeviceId = 0x0100,
    PciSubsystemVendorId = 0x0101,
    PciSubsystemId = 0x0102,
    PciRevisionId = 0x0103,
    PnpProductId = 0x0104,
    AcpiProductId = 0x0105,
    VendorDefined = 0xFFFF,
}

// DSP0267 Table 4 -- DeviceUpdateOptionFlags
#[derive(ToString, FromString, Bitfield)]
#[repr(u32le)]
enum FuPldmDeviceUpdateOptionFlags {
    None = 0x00000000,
    ContinueComponentUpdatesAfterFailure = 0x00000001,
}

// DSP0267 Table 22 -- ComponentClassificationValues
#[derive(ToString, FromString)]
#[repr(u16le)]
enum FuPldmComponentClassification {
    Unknown = 0x0000,
    Other = 0x0001,
    Driver = 0x0002,
    ConfigurationSoftware = 0x0003,
    ApplicationSoftware = 0x0004,
    Instrumentation = 0x0005,
    FirmwareBios = 0x0006,
    DiagnosticSoftware = 0x0007,
    OperatingSystem = 0x0008,
    Middleware = 0x0009,
    Firmware = 0x000A,
    BiosFcode = 0x000B,
    SupportServicePack = 0x000C,
    SoftwareBundle = 0x000D,
    DownstreamDevice = 0xFFFF,
}

// DSP0267 Table 5 -- ComponentOptions
#[derive(ToString, FromString, Bitfield)]
#[repr(u16le)]
enum FuPldmComponentOptions {
    None = 0x0000,
    ForceUpdate = 0x0001,
    UseComponentComparisonStamp = 0x0002,
    ComponentOpaqueData = 0x0004,
    SecurityRevisionUpdate = 0x0008,
}

// DSP0267 Table 5 -- RequestedComponentActivationMethod
#[derive(ToString, FromString, Bitfield)]
#[repr(u16le)]
enum FuPldmComponentActivationMethod {
    None = 0x0000,
    Automatic = 0x0001,
    SelfContained = 0x0002,
    MediumSpecificReset = 0x0004,
    SystemReboot = 0x0008,
    DcPowerCycle = 0x0010,
    AcPowerCycle = 0x0020,
}

// DSP0267 Table 3 -- PLDM firmware package header (Package Header Information)
// The PackageHeaderIdentifier UUID changes with each DSP0267 revision, so the
// magic is not validated here; fu_pldm_firmware_validate() accepts any of the
// known revision identifiers instead.
#[derive(New, ParseStream, Getters, Default)]
#[repr(C, packed)]
struct FuStructPldmHeader {
    // PackageHeaderIdentifier: the UUID is stored big-endian on the wire as
    // F018878CCB7D49439800A02F059ACA02 (DSP0267 1.0.x); the value below is the
    // same 16 bytes expressed as a mixed-endian GUID string and is only used as
    // the default when constructing a new header.
    identifier: Guid = "8c8718f0-7dcb-4349-9800-a02f059aca02",
    format_revision: u8 = 0x01,
    header_size: u16le,
    release_date_time: [u8; 13],
    component_bitmap_bit_length: u16le = 8,
    version_string_type: FuPldmStringType = Ascii,
    version_string_length: u8,
}

// DSP0267 Table 4 -- Firmware Device ID record
#[derive(New, ParseStream, Getters, Default)]
#[repr(C, packed)]
struct FuStructPldmDeviceIdRecord {
    record_length: u16le,
    descriptor_count: u8,
    device_update_option_flags: FuPldmDeviceUpdateOptionFlags,
    version_string_type: FuPldmStringType = Ascii,
    version_string_length: u8,
    package_data_length: u16le,
}

// DSP0267 Table 6 -- Descriptor definition (Type, Length, Value)
#[derive(New, ParseStream, Getters, Default)]
#[repr(C, packed)]
struct FuStructPldmDescriptor {
    descriptor_type: FuPldmDescriptorType,
    descriptor_length: u16le,
}

// DSP0267 Table 5 -- Component image information
#[derive(New, ParseStream, Getters, Default)]
#[repr(C, packed)]
struct FuStructPldmComponent {
    classification: FuPldmComponentClassification = Firmware,
    identifier: u16le,
    comparison_stamp: u32le,
    options: FuPldmComponentOptions,
    requested_activation_method: FuPldmComponentActivationMethod,
    location_offset: u32le,
    size: u32le,
    version_string_type: FuPldmStringType = Ascii,
    version_string_length: u8,
}
