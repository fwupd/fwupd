// Copyright 2026 Ruvim Piholyuk <ruvim.piholyuk@paradetech.com>
// SPDX-License-Identifier: LGPL-2.1-or-later

#[repr(u8)]
enum FuParadeTpReportId {
    PipCmd = 0x04,
    SolicitedRsp = 0x44,
}

#[repr(u8)]
enum FuParadeTpPipHdr {
    SeqMask = 0x07,
    TagBit = 0x08,
    CmdIdMask = 0x7F,
    RespBit = 0x80,
}

#[repr(u8)]
enum FuParadeTpFileIoctl {
    EraseFile = 0x00,
    SeekFilePointers = 0x01,
    FileStats = 0x03,
    FileCrc = 0x04,
}

#[repr(u8)]
enum FuParadeTpSysMode {
    Boot,
    Active,
    DeepSleep,
    Test,
    DeepStandby,
}

#[repr(u8)]
enum FuParadeTpFwCatId {
    TouchFw = 0x00,
    ProgrammerFw = 0x10,
    UtilityFw = 0x20,
    BootloaderFw = 0x30,
}

#[derive(ToString)]
#[repr(u8)]
enum FuParadeTpDutState {
    Invalid,
    TpFwBoot,
    TpFwActive,
    TpFwDeepSleep,
    TpFwTest,
    TpFwDeepStandby,
    HidLoader,
    AuxUtility,
    AuxProgrammer,
}

#[derive(ToString)]
enum FuParadeTpPipCmd {
    Status = 0x01,
    SwitchImage = 0x04,
    Version = 0x07,
    FileOpen = 0x10,
    FileClose = 0x11,
    FileWrite = 0x13,
    FileIoctl = 0x14,
    FlashInfo = 0x15,
    FlashIoctl = 0x1A,
    InitializeBaselines = 0x29,
    Calibrate = 0x30,
    GetSysInfo = 0x32,
    SuspendScanning = 0x33,
    ResumeScanning = 0x34,
}

#[derive(ToString, FromString)]
enum FuParadeTpImageType {
    TouchFw = 0x01,
    SecondStageLoader = 0x02,
    DisplayConfig = 0x03,
    DisplayLut = 0x04,
}

#[derive(New, ValidateStream, ParseStream, Default)]
#[repr(C, packed)]
struct FuStructParadeTpMultibinHdr {
    header_len: u16le,
    version: u8 == 0x00,
    reserved: [u8; 2],
    images_size: u32le,
    num_entries: u8,
}

#[derive(New, ParseStream)]
#[repr(C, packed)]
struct FuStructParadeTpMultibinEntry {
    ttpid: u16le,
    file_id: u8,
    image_type: u8,
    image_options: u8,
    image_size: u32le,
    image_offset: u32le,
    sha256: [u8; 32],
}

#[derive(New)]
#[repr(C, packed)]
struct FuStructParadeTpPipCmdHdr {
    report_id: u8,
    payload_len: u16le,
    seq_tag: u8,
    cmd: u8,
}

#[derive(Parse)]
#[repr(C, packed)]
struct FuStructParadeTpPipRspHdr {
    report_id: u8,
    rpt_flags: u8,
    payload_len: u16le,
    seq_tag: u8,
    cmd: u8,
    status: u8,
}

#[derive(Parse)]
#[repr(C, packed)]
struct FuStructParadeTpPipRspStatus {
    hdr: FuStructParadeTpPipRspHdr,
    exec_flags: u8,
    sys_mode: u8,
    protocol_flags: u8,
    sdn: u8,
    crc: u16le,
}

#[derive(Parse)]
#[repr(C, packed)]
struct FuStructParadeTpPipRspVersion {
    hdr: FuStructParadeTpPipRspHdr,
    pip_minor: u8,
    pip_major: u8,
    fw_minor: u8,
    fw_major: u8,
    fw_rev_ctrl: u32le,
    fw_category: u8,
    fw_uid: u8,
    chip_rev: u16le,
    chip_id: u16le,
    silicon_uid: [u8; 12],
    crc: u16be,
}

#[derive(New)]
#[repr(C, packed)]
struct FuStructParadeTpPipCmdSwitchImage {
    image_id: u8,
}

#[derive(New)]
#[repr(C, packed)]
struct FuStructParadeTpPipCmdFileOpen {
    file_id: u8,
}

#[derive(New)]
#[repr(C, packed)]
struct FuStructParadeTpPipCmdFileClose {
    file_handle: u8,
}

#[derive(New)]
#[repr(C, packed)]
struct FuStructParadeTpPipCmdFileWrite {
    file_handle: u8,
}

#[derive(New)]
#[repr(C, packed)]
struct FuStructParadeTpPipCmdFileEraseFile {
    file_handle: u8,
    ioctl_code: u8,
}

#[derive(New)]
#[repr(C, packed)]
struct FuStructParadeTpPipCmdFileIoctl {
    file_handle: u8,
    ioctl_code: u8,
}

#[derive(New)]
#[repr(C, packed)]
struct FuStructParadeTpPipCmdFileSeekPointer {
    file_handle: u8,
    ioctl_code: u8,
    read_pointer: u32le,
    write_pointer: u32le,
}

#[derive(New)]
#[repr(C, packed)]
struct FuStructParadeTpPipCmdFileCrc {
    file_handle: u8,
    ioctl_code: u8,
    offset: u32le,
    length: u32le,
}

#[derive(New)]
#[repr(C, packed)]
struct FuStructParadeTpPipCmdFlashIoctl {
    ioctl_code: u8,
}

#[derive(New)]
#[repr(C, packed)]
struct FuStructParadeTpPipCmdInitBaselines {
    data_id_mask: u8,
}

#[derive(New)]
#[repr(C, packed)]
struct FuStructParadeTpPipCmdCalibrate {
    calibration_mode: u8,
    data_0: u8,
    data_1: u8,
    data_2: u8,
}

#[derive(Parse)]
#[repr(C, packed)]
struct FuStructParadeTpPipRspFileOpen {
    hdr: FuStructParadeTpPipRspHdr,
    file_handle: u8,
    crc: u16be,
}

#[derive(Parse)]
#[repr(C, packed)]
struct FuStructParadeTpPipRspFileStats {
    hdr: FuStructParadeTpPipRspHdr,
    address: u32le,
    size: u32le,
    crc: u16be,
}

#[derive(Parse)]
#[repr(C, packed)]
struct FuStructParadeTpPipRspFileCrc {
    hdr: FuStructParadeTpPipRspHdr,
    file_crc: u16le,
    crc: u16be,
}

#[derive(Parse)]
#[repr(C, packed)]
struct FuStructParadeTpPipRspFlashInfo {
    hdr: FuStructParadeTpPipRspHdr,
    manufacturing_id: u8,
    memory_type: u8,
    sector_count: u32le,
    sector_size: u32le,
    page_size: u32le,
    status_reg_1: u8,
    status_reg_2: u8,
    crc: u16be,
}

#[derive(Parse)]
#[repr(C, packed)]
struct FuStructParadeTpPipRspGetSysInfo {
    hdr: FuStructParadeTpPipRspHdr,
    _reserved1: [u8; 2],
    touch_fw_product_id: u16le,
    fw_major: u8,
    fw_minor: u8,
    fw_rev_ctrl: u32le,
    fw_config_version: u16le,
    _reserved2: [u8; 37],
    crc: u16be,
}
#[repr(u8)]
enum FuParadeTpReportFlags {
    None = 0,
    Mrpt = 1 << 0,
    Frpt = 1 << 1,
}

#[repr(u8)]
enum FuParadeTpActiveProcessor {
    Primary,
    Aux,
}

#[repr(u8)]
enum FuParadeTpPipImageId {
    Application,
    HidLoader,
}
