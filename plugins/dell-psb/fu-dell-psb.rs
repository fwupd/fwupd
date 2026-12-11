// Copyright 2026 Arno Dubois <a.dubois@criteo.com>
// SPDX-License-Identifier: LGPL-2.1-or-later

// SCSI opcodes (SPC-4)
#[repr(u8)]
enum FuDellPsbScsiOpcode {
    WriteBuffer = 0x3B,
    ReadBuffer,
}

// iDRAC OEM "MASER" sub-commands
#[repr(u8)]
enum FuDellPsbMaserSub {
    EndSession = 0x01,
    SetStateFlag = 0x11,
    BeginSession,
}

// READ BUFFER(10) command descriptor block (SPC-4)
#[derive(New, Default)]
#[repr(C, packed)]
struct FuStructDellPsbReadBuffer {
    opcode: FuDellPsbScsiOpcode == ReadBuffer,
    mode: u8 == 0x01,
    buffer_id: u8,
    offset: u24be,
    length: u24be,
    control: u8,
}

// WRITE BUFFER(10) command descriptor block (SPC-4)
#[derive(New, Default)]
#[repr(C, packed)]
struct FuStructDellPsbWriteBuffer {
    opcode: FuDellPsbScsiOpcode == WriteBuffer,
    mode: u8 == 0x02,
    buffer_id: u8,
    offset: u24be,
    length: u24be,
    control: u8,
}

// start of every vendor image, as shipped in the DUP, followed by the
// "@(#)PCI-<version> <date>" banner
#[derive(ParseStream, Default)]
#[repr(C, packed)]
struct FuStructDellPsbImage {
    magic0: [u8; 8] == 0x220000EA03A5EA5A,
    magic1: [u8; 8] == 0xA5EA5AA5325AA541,
    reserved: [u8; 52],
    psp_banner: [char; 8] == "@(#)PCI-",
}

// iDRAC OEM "MASER" request (netfn 0x30, cmd 0xA2): open a session
#[derive(New, Default)]
#[repr(C, packed)]
struct FuStructDellPsbMaserBeginSession {
    sub: FuDellPsbMaserSub == BeginSession,
    mode: u8 == 0x02,
    timeout: u16le,
    reserved: u16le,
}

// the response data of FuStructDellPsbMaserBeginSession
#[derive(Parse)]
#[repr(C, packed)]
struct FuStructDellPsbMaserBeginSessionRes {
    session: u16le,
    reserved: u16le,
}

// iDRAC OEM "MASER" request: set a state flag in a session
#[derive(New, Default)]
#[repr(C, packed)]
struct FuStructDellPsbMaserSetStateFlag {
    sub: FuDellPsbMaserSub == SetStateFlag,
    session: u16le,
    reserved: u8,
    flag: u8,
}

// iDRAC OEM "MASER" request: close a session
#[derive(New, Default)]
#[repr(C, packed)]
struct FuStructDellPsbMaserEndSession {
    sub: FuDellPsbMaserSub == EndSession,
    session: u16le,
    reserved: u16le,
}
