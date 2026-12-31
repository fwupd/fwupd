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
