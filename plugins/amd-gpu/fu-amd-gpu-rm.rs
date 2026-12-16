// Copyright 2026 Advanced Micro Devices Inc.
// SPDX-License-Identifier: LGPL-2.1-or-later OR MIT

// AMD GPU RM (Remote Management) firmware format wrapper
// Used for remote management firmware on dGPUs and accelerators delivered via PLDM
// This wraps one or more TAG images (TS1800 signed firmware images with PHCM headers)

// RM IMHD wrapper header - appears at start of PLDM component payload
#[derive(New, ValidateStream, ParseStream, Getters, Default)]
#[repr(C, packed)]
struct FuStructAmdGpuRmHeader {
    signature: [char; 8] == "IMHDSTPN",
    version_major: u16le,
    version_minor: u16le,
    total_size: u32le,
    offset1: u32le,
    offset2: u32le,
}

// TAG image header - the actual TS1800 firmware image format
// Each TAG image is a 0x390-byte signed header followed by the firmware payload
#[derive(New, ValidateStream, ParseStream, Getters, Default)]
#[repr(C, packed)]
struct FuStructAmdGpuRmTagHeader {
    signature: [char; 4] == "PHCM",
    header_version: u16le,
    active_version: u16le,
    payload_size: u32le,
}
