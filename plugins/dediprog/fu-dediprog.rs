// Copyright 2026 Richard Hughes <richard@hughsie.com>
// SPDX-License-Identifier: LGPL-2.1-or-later

enum FuDediprogCmd {
    Transceive = 0x01,
    SetTarget = 0x04,
    SetVcc = 0x09,
    ProgInfo = 0x08,
    StartAppli = 0x0B,
    Read = 0x20,
    Write = 0x30,
}

#[repr(u8)]
enum FuDediprogSpiCmd {
    Default = 0xFF, // programmer chooses the opcode for 3-byte addressing
    FastRead4Addr = 0x0C,
    PageProgram4Addr = 0x12,
    Enter4Addr = 0xB7,
    Exit4Addr = 0xE9,
}

#[derive(ToString)]
#[repr(u8)]
enum FuDediprogVcc {
    PowerOff = 0x00,
    V35 = 0x10,
    V25 = 0x11,
    V18 = 0x12,
}

#[repr(u8)]
enum FuDediprogWriteMode {
    PageProgram = 0x01,
    PageProgram4Addr256 = 0x09,
}

#[repr(u8)]
enum FuDediprogReadMode {
    FastRead = 0x02,
    FastRead4Addr = 0x04,
}

#[derive(New, Setters, Default)]
#[repr(C, packed)]
struct FuStructDediprogReadReq {
    npages: u24le,
    mode: FuDediprogReadMode,
    cmd: FuDediprogSpiCmd,
    reserved0: u8 = 0xFF,
    addr: u32le,
    addr_len: u8,
    dummy_len: u8 = 4,
}

#[derive(New, Setters)]
#[repr(C, packed)]
struct FuStructDediprogWriteReq {
    npages: u24le,
    mode: FuDediprogWriteMode,
    cmd: FuDediprogSpiCmd,
    reserved0: u8,
    addr: u32le,
    page_size: u32le,
    addr_len: u8,
}
