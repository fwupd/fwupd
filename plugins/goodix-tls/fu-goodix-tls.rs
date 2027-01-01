// Copyright 2027 Eugene Savelov <6831340+savelov@users.noreply.github.com>
// SPDX-License-Identifier: LGPL-2.1-or-later

#[repr(u8)]
#[derive(ToString)]
enum FuGoodixTlsCmd {
    Nop = 0x00,
    Reset = 0xA2,
    EraseApp = 0xA4,
    FirmwareVersion = 0xA8,
    Ack = 0xB0,
    PskWrite = 0xE0,
    PskRead = 0xE4,
    FirmwareWrite = 0xF0,
    FirmwareCheck = 0xF4,
    BootloaderVersion = 0xF6,
}

#[repr(u32le)]
enum FuGoodixTlsTag {
    PskHash = 0xBB020007,
    PskWhiteBox = 0xBB010003,
}

#[derive(New, Parse, Default)]
#[repr(C, packed)]
struct FuStructGoodixTlsPack {
    flags: u8 == 0xA0,
    length: u16le,
    checksum: u8,
}

#[derive(New, Parse)]
#[repr(C, packed)]
struct FuStructGoodixTlsMsg {
    cmd: FuGoodixTlsCmd,
    length: u16le, // includes the trailing checksum
}

#[derive(Parse)]
#[repr(C, packed)]
struct FuStructGoodixTlsAck {
    cmd: FuGoodixTlsCmd,
    flags: u8,
}

#[derive(New, Default)]
#[repr(C, packed)]
struct FuStructGoodixTlsBootloaderVersionReq {
    length: u8 == 25,
    reserved: u8,
}

#[derive(New, Default)]
#[repr(C, packed)]
struct FuStructGoodixTlsEraseReq {
    reserved: u8,
    delay: u8 == 50,
}

#[derive(New, Default)]
#[repr(C, packed)]
struct FuStructGoodixTlsResetReq {
    kind: u8 == 0x02, // restart the MCU
    delay: u8 == 100,
}

#[derive(New)]
#[repr(C, packed)]
struct FuStructGoodixTlsPskReadReq {
    tag: FuGoodixTlsTag,
    reserved: u32le,
}

#[derive(Parse, Default)]
#[repr(C, packed)]
struct FuStructGoodixTlsPskReadRes {
    status: u8 == 0x00,
    tag: FuGoodixTlsTag == PskHash,
    length: u32le == 32,
    hash: [u8; 32],
}

#[derive(New, Default)]
#[repr(C, packed)]
struct FuStructGoodixTlsPskWriteReq {
    tag: FuGoodixTlsTag == PskWhiteBox,
    length: u32le == 96,
    data: [u8; 96],
}

#[derive(New)]
#[repr(C, packed)]
struct FuStructGoodixTlsFirmwareWriteReq {
    offset: u32le,
    length: u32le,
}

#[derive(New)]
#[repr(C, packed)]
struct FuStructGoodixTlsFirmwareCheckReq {
    offset: u32le,
    length: u32le,
    crc: u32le,
    hmac: [u8; 32],
}
