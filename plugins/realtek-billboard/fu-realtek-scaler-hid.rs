// Copyright 2026 Realtek Corporation
// Copyright 2026 Shadow Zhang <shadow_zhang@realsil.com.cn>
// SPDX-License-Identifier: LGPL-2.1-or-later

// direction byte at offset 0x0C of the command header, which also tells the
// device whether a reply has to be produced after the command is accepted
#[repr(u8)]
enum FuRealtekScalerHidDirection {
    Write = 0x40,
    Read = 0xC0,
}

// command ID at offset 0x0D of the command header
#[repr(u8)]
#[derive(ToString)]
enum FuRealtekScalerHidCmd {
    GetFwVersion = 0x20,
    ProjectId = 0x21,
    FwUpdate = 0x22,
    Reset = 0x23,
}

// opcodes for the ProjectId command, set as byte 0x0F of the header
#[repr(u8)]
#[derive(ToString)]
enum FuRealtekScalerHidProjectIdOp {
    GetAddressInfo = 0x01,
    SetVerify = 0x02,
    GetVerifyResult = 0x03,
}

// opcodes for the FwUpdate command, set as byte 0x0F of the header
#[repr(u8)]
#[derive(ToString)]
enum FuRealtekScalerHidFwUpdateOp {
    Start = 0x01,
    WriteData = 0x02,
    Finish = 0x03,
}

// result byte of the ProjectId verify and firmware update commands
#[repr(u8)]
#[derive(ToString)]
enum FuRealtekScalerHidCmdResult {
    Fail = 0x00,
    Success = 0x01,
}

// the fixed 32 byte header sent as the data stage of every command except
// WriteData. the data block length is the length of the data following the
// header for a Write command, and the length of the reply the device returns for
// a Read one, so a Write request is 0x20 + @data_block_len bytes long while a
// Read request is only this header
#[derive(New, Setters, Default)]
#[repr(C, packed)]
struct FuStructRealtekScalerHidHdr {
    _reserved_1: [u8; 4],
    data_block_len: u32le,
    _reserved_2: [u8; 4],
    direction: FuRealtekScalerHidDirection,
    cmd: FuRealtekScalerHidCmd,
    _reserved_3: u8,
    opcode: u8,
    _reserved_4: [u8; 16],
}

// GetFwVersion reply: the command echo followed by two version bytes
#[derive(Parse, ToString)]
#[repr(C, packed)]
struct FuStructRealtekScalerHidFwVersionRsp {
    cmd: FuRealtekScalerHidCmd,
    major: u8,
    minor: u8,
}

// GetProjectIDAddressInfo reply: the command echo, the opcode echo, the offset
// of the Project ID within the image and its length in bytes. the offset is the
// only big-endian field in the protocol, everything else is little-endian
#[derive(Parse, ToString)]
#[repr(C, packed)]
struct FuStructRealtekScalerHidProjectIdAddressInfoRsp {
    cmd: FuRealtekScalerHidCmd,
    opcode: FuRealtekScalerHidProjectIdOp,
    address: u32be,
    length: u8,
}

// reply shared by the commands that only report success or failure
#[derive(Parse, ToString)]
#[repr(C, packed)]
struct FuStructRealtekScalerHidResultRsp {
    cmd: FuRealtekScalerHidCmd,
    opcode: u8,
    result: FuRealtekScalerHidCmdResult,
}

// WriteData carries its own 32 byte header rather than the shared command
// header, so the firmware data still starts at the same offset in the packet
#[derive(New, Setters, Default)]
#[repr(C, packed)]
struct FuStructRealtekScalerHidWriteDataHdr {
    signature: u32le == 0x00000001,
    data_block_len: u32le,
    _reserved_1: [u8; 4],
    packet_type: u32le == 0x00000004,
    transfer_type: u32le == 0x00000003,
    packet_opcode: u32le == 0x00000001,
    fw_total_len: u32le,
    fw_offset: u32le,
}
