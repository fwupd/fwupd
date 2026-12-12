// Copyright 2026 JS Park <mameforever2@gmail.com>
// SPDX-License-Identifier: LGPL-2.1-or-later

/* SWIP protocol register addresses */
enum FuLxsTouchReg {
    InfoPanel       = 0x0110,
    InfoVersion     = 0x0120,
    InfoIntegrity   = 0x0140,
    InfoInterface   = 0x0150,
    CtrlGetter      = 0x0600,
    CtrlSetter      = 0x0610,
    CtrlResult      = 0x060A,
    CtrlDfupFlag    = 0x0623,
    FlashIapCtrlCmd = 0x1400,
    ParameterBuffer = 0x6000,
}

// Flash IAP Commands
#[repr(u8)]
enum FuLxsTouchCmd {
    FlashWrite = 0x03,
    Flash_4kbUpdateMode = 0x04,
    FlashGetVerify = 0x05,
    WatchdogReset = 0x11,
}

// Protocol Modes
#[repr(u8)]
enum FuLxsTouchMode {
    Normal = 0x00,
    Diag = 0x01,
    Dfup = 0x02,
}

// Ready Status Values
#[repr(u8)]
enum FuLxsTouchReadyStatus {
    Ready = 0xA0,
    None = 0x05,
    Log = 0x77,
    Image = 0xAA,
}

// Firmware update result codes (read from CtrlResult after the watchdog reset)
#[derive(ToString)]
#[repr(u8)]
enum FuLxsTouchUpdateResult {
    None = 0,
    BootOnlySuccess = 1,
    AppConfigCodeSuccess = 2,
    ConfigOnlySuccess = 3,
    TotalCodeSuccess = 4,
    UnknownFail = 128,
    BootFail = 129,
    AppFail = 130,
    ConfigFail = 131,
    MagicCodeFail = 132,
    AppConfigFail = 133,
    ConnectionFail = 134,
    TimeoutFail = 135,
    WriteProtectionDisableFail = 136,
    Limit = 255,
}

// Write/Read Command Flags
#[repr(u8)]
enum FuLxsTouchFlag {
    Write = 0x68,
    Read = 0x69,
}

#[derive(New, Default)]
#[repr(C, packed)]
struct FuStructLxsTouchPacket {
    report_id: u8 == 0x09,
    flag: FuLxsTouchFlag,
    length: u16le,
    command: u16be,
}

#[derive(Parse)]
#[repr(C, packed)]
struct FuStructLxsTouchInterface {
    protocol_name: [char; 8],
}

#[derive(Parse)]
#[repr(C, packed)]
struct FuStructLxsTouchPanel {
    x_resolution: u16le,
    y_resolution: u16le,
    x_node: u8,
    y_node: u8,
}

// The IC headers call these bcdBootVer, bcdCoreVer, bcdPublVer and bcdParaVer. SW47702 keeps the
// version of its application in the second one (core_ver), as MSB.LSB
#[derive(Parse)]
#[repr(C, packed)]
struct FuStructLxsTouchVersion {
    boot_ver: u16le,
    core_ver: u16le,
    app_ver: u16le,
    param_ver: u16le,
}

#[repr(C, packed)]
struct FuStructLxsTouchCrc {
    boot_crc: u32le,
    app_crc: u32le,
}

#[derive(New, Parse)]
#[repr(C, packed)]
struct FuStructLxsTouchSetter {
    mode: FuLxsTouchMode,
    event_trigger_type: u8,
}

#[derive(Parse)]
#[repr(C, packed)]
struct FuStructLxsTouchGetter {
    ready_status: FuLxsTouchReadyStatus,
    event_ready: u8,
}

#[derive(New, Parse)]
#[repr(C, packed)]
struct FuStructLxsTouchFlashIapCmd {
    addr: u32le,
    size: u16le,
    status: u8,
    cmd: FuLxsTouchCmd,
}

/* LXSIP protocol register addresses */
enum FuLxsTouchLxsipReg {
    InfoVersion     = 0x0130,
    InfoInterface   = 0x0160,
    CtrlGetter      = 0x0202,
    CtrlSetter      = 0x0210,
    FlashIapCtrl    = 0x0602,
    ParameterBuffer = 0x6010,
}

// Protocol Modes, written to CtrlSetter
#[repr(u8)]
enum FuLxsTouchLxsipMode {
    Normal = 0x00,
    Diag = 0x01,
    Dfup = 0x02,
    Parameter = 0x03,
    WatchdogReset = 0x04,
}

// Flash IAP Commands
#[repr(u8)]
enum FuLxsTouchLxsipCmd {
    EnterIap = 0x05,
    ExitIap = 0x06,
    Flash_4kbUpdate = 0x07,
}

// Flash IAP status codes, the result of the last command is read back from FlashIapCtrl
#[derive(ToString)]
#[repr(u8)]
enum FuLxsTouchLxsipStatus {
    IapEnterSuccess = 0x11,
    Iap_4kWriteSuccess = 0x13,
    IapTotalCodeSuccess = 0x16,
    Iap_1stAppConfigSuccess = 0x17,
    Iap_1stConfigOnlySuccess = 0x18,
    Iap_2ndAppConfigSuccess = 0x19,
    Iap_2ndConfigOnlySuccess = 0x1A,
    IapMagicCodeFail = 0x21,
    IapBootUpdateFail = 0x22,
    Iap_1stAppUpdateFail = 0x23,
    Iap_1stConfigUpdateFail = 0x24,
    Iap_2ndAppUpdateFail = 0x25,
    Iap_2ndConfigUpdateFail = 0x26,
}

#[derive(Parse)]
#[repr(C, packed)]
struct FuStructLxsTouchLxsipInterface {
    protocol_name: [char; 8], // "LXSIP", or "DFUPA1", "DFUPA2" and "DFUPB" in the bootloader
    protocol_minor: u8,
    protocol_major: u8,
    i2c_vid: u16le,
    i2c_pid: u16le,
    hid_desc_addr: u16le,
}

#[derive(Parse)]
#[repr(C, packed)]
struct FuStructLxsTouchLxsipVersion {
    boot_minor: u8,
    boot_major: u8,
    app_minor: u8,
    app_major: u8,
    config_set_minor: u8,
    config_set_major: u8,
    config_minor: u8,
    config_major: u8,
}

#[derive(Parse)]
#[repr(C, packed)]
struct FuStructLxsTouchLxsipGetter {
    ready_status: FuLxsTouchReadyStatus,
    update_result_status: u8,
    fw_main_status: u8,
    fw_sub_status: u8,
    reserved: [u8; 10],
}

#[derive(New, Parse)]
#[repr(C, packed)]
struct FuStructLxsTouchLxsipIapCmd {
    addr: u32le,
    size: u16le,
    status: u8,
    cmd: FuLxsTouchLxsipCmd,
}
