// Copyright 2026 B.O.W
// SPDX-License-Identifier: LGPL-2.1-or-later

#[derive(ToString)]
#[repr(u8)]
enum FuBowHidCmd {
    GetKbVersion = 0x01,
    GetMcuId = 0x02,
    GetTpVersion = 0x03,
    IapUnlock = 0x80,
    IapData = 0x81,
    IapUpdate = 0x83,
    IapVerify = 0x85,
    IapRestart = 0x86,
}

#[derive(ToString)]
#[repr(u8)]
enum FuBowHidStatus {
    Ok = 0x00,
    Param = 0x01,
    Locked = 0x02,
    Range = 0x03,
    Flash = 0x04,
    Crc = 0x05,
    Format = 0x06,
}

#[derive(ToString)]
#[repr(u8)]
enum FuBowHidTag {
    Request = 0x5A,
    Response = 0xA5,
}

#[derive(Parse, New)]
struct FuStructBowHidHeader {
    report_id: u8,
    cmd: FuBowHidCmd,
    tag: FuBowHidTag,
    len: u8,
}

#[derive(ParseStream, Default)]
#[repr(C, packed)]
struct FuStructBowHidInfoHeader {
    magic: u32le == 0x57524249, // "IBRW"
    version: u8 == 11,
    transform: u8 == 2,
    flags: u8,
    region_count: u8,
    page_size: u32le == 256,
    info_size: u32le == 256,
}

#[derive(ParseStream, Default)]
#[repr(C, packed)]
struct FuStructBowHidRegion {
    present: u8,
    rot: u8,
    name: [char; 16],
    version: u16le,
    plain_len: u32le,
    stored_len: u32le,
    offset: u32le,
    crc32_orig: u32le,
    crc32_xform: u32le,
    enc: u8,
    _reserved: [u8; 3],
}
