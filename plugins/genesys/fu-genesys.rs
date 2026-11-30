// Copyright 2023 Adam.Chen <Adam.Chen@genesyslogic.com.tw>
// Copyright 2026 Richard Hughes <richard@hughsie.com>
// SPDX-License-Identifier: LGPL-2.1-or-later

#[derive(ToString)]
enum FuGenesysIspModel {
    Unknown,
    HubGl3521, // EOL
    HubGl3523,
    HubGl3523Plus,
    HubGl3510,
    HubGl3590,
    HubGl7000,
    HubGl3525,
    PdGl9510,
}

// HP appends this after the public key in its MStar dual-bank images; it is XORed with "mstar"
#[derive(New, Validate, Parse, Default)]
#[repr(C, packed)]
struct FuStructGenesysScalerMtkHeader {
    magic: [char; 16] == "MTK_RSA_HEADER",
    model_name: [char; 24],
    scaler: [char; 10],
    panel: [char; 24],
    panel_vendor: [char; 10],
    panel_rev: [char; 10],
    date: [char; 8],
    _reserved1: [u8; 26],
    _unknown: u8,
    _reserved2: [u8; 7],
    bank_offset: u8, // 64 KiB units
    _reserved3: [u8; 119],
}

// at 0x20000 into each 2 MiB flash bank
#[derive(New, Parse)]
#[repr(C, packed)]
struct FuStructGenesysScalerBankInfo {
    _reserved1: [u8; 0x20],
    signature_offset: u32le, // minus 4, from the bank start
    _reserved2: [u8; 0x4C],
    date: [char; 8],
    panel_rev: [char; 8],
}

// at 0x1FFE0 into each 2 MiB flash bank, just before the bank info
#[derive(New, Validate, Default)]
#[repr(C, packed)]
struct FuStructGenesysScalerBankMarker {
    magic: [char; 10] == "MSVC0000S3",
}
