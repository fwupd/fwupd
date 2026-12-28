// Copyright 2023 Richard Hughes <richard@hughsie.com>
// SPDX-License-Identifier: LGPL-2.1-or-later

#[repr(u8)]
enum FuSelfTestRevision {
    None = 0x0,
    All	= 0xF_F,
}

#[derive(New, Validate, Parse, ToString, Default)]
#[repr(C, packed)]
struct FuStructSelfTest {
    signature: u32be == 0x1234_5678,
    length: u32le = $struct_size, // bytes
    revision: FuSelfTestRevision,
    owner: Guid,
    oem_id: [char; 6] == "ABCDEF",
    oem_table_id: [char; 8],
    oem_revision: u32le,
    asl_compiler_id: [u8; 4] =	[0xDF; 4],
    asl_compiler_revision: u32le,
    reserved: [u8; 8] == [0xFF; 8],
}

#[derive(New, Validate, Parse, ToString)]
#[repr(C, packed)]
struct FuStructSelfTestWrapped {
    less: u8,
    base: FuStructSelfTest,
    more: u8,
}

#[repr(u4)]
enum FuStructSelfTestLower {
    None = 0x0,
    One = 0x1,
    Two = 0x2,
}

#[derive(New, Parse, ToString, Default)]
#[repr(C, packed)]
struct FuStructSelfTestBits {
    lower: FuStructSelfTestLower = Two,
    middle: u1 = 0b1,
    upper: u4 = 0xF,
}

#[derive(New, Getters)]
#[repr(C, packed)]
struct FuStructSelfTestListMember {
    data1: u8,
    data2: u8,
}

#[derive(New, Setters, Getters, ToString)]
#[repr(C, packed)]
struct FuStructSelfTestList {
    basic: [u32le; 8],
    members: [FuStructSelfTestListMember; 5],
}

#[derive(New, Parse, Default)]
#[repr(u32le)]
struct FuStructSelfTestTaggedBits {
    tag: u8 = 0x11,
    low: u4 = 0x2,
    high: u4 = 0xA,
    tail: u8 = 0x7E,
    last: u8 = 0x91,
}

#[derive(New, Default)]
#[repr(u8)]
struct FuStructSelfTestFlags {
    mode: FuStructSelfTestLower = Two,
    mask: u4 = 0xA,
}

#[derive(New, Default)]
#[repr(u16le)]
struct FuStructSelfTestVersion {
    minor: u12 = 0x234,
    major: u4 = 0xB,
}

#[derive(New, Default)]
#[repr(u24be)]
struct FuStructSelfTestCode {
    low: u4 = 0x6,
    middle: u8 = 0x45,
    high: u12 = 0x123,
}

#[derive(New, Parse, Default)]
#[repr(C, packed)]
struct FuStructSelfTestPacket {
    length: u8 = $struct_size,
    flags: FuStructSelfTestFlags,
    versions: [FuStructSelfTestVersion; 2],
    code: FuStructSelfTestCode,
    tail: u8 = 0x7E,
}
