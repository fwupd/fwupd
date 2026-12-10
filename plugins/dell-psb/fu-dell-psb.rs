// Copyright 2026 Arno Dubois <a.dubois@criteo.com>
// SPDX-License-Identifier: LGPL-2.1-or-later

// READ BUFFER(10) command descriptor block (SPC-4)
#[derive(New, Default)]
#[repr(C, packed)]
struct FuStructDellPsbReadBuffer {
    opcode: u8 == 0x3C,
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
    opcode: u8 == 0x3B,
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
    sub: u8 == 0x12,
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
    sub: u8 == 0x11,
    session: u16le,
    reserved: u8,
    flag: u8,
}

// iDRAC OEM "MASER" request: close a session
#[derive(New, Default)]
#[repr(C, packed)]
struct FuStructDellPsbMaserEndSession {
    sub: u8 == 0x01,
    session: u16le,
    reserved: u16le,
}
