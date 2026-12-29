// Copyright 2026 Aaron Ye <aaron_ye@ilitek.com>
// SPDX-License-Identifier: LGPL-2.1-or-later

// flash areas listed in the hex file; the index is the last byte of each block record
#[derive(ToString)]
#[repr(u8)]
enum FuIlitekTddiBlock {
    Ap = 1,
    Data = 2,
    Tuning = 3,
    Gesture = 4,
    Mp = 5,
    Ddi = 6,
    Tag = 7,
    ParaBackup = 8,
    Bootloader = 9,
    Pen = 10,
    Reserve5 = 11, // the reserve blocks are named as in the daemon
    Reserve6 = 12,
    Reserve7 = 13,
    Reserve8 = 14,
    Reserve9 = 15,
    Reserve10 = 16,
}

// nonstandard ihex record types written by the ILITEK tools
#[repr(u8)]
enum FuIlitekTddiHexRecordType {
    BlockInfo = 0xAF,
}

// payload of a BlockInfo record: first and last flash address, then the block index;
// the last 4 bytes of every block are the CRC-32/MPEG-2 of the rest, big endian
#[derive(New, Parse)]
#[repr(C, packed)]
struct FuStructIlitekTddiBlockInfo {
    start: u24be,
    end: u24be,
    idx: u8,
}

// HID packet identifier, the second byte of every command
#[repr(u8)]
enum FuIlitekTddiPacketId {
    ShortCmd = 0xA3,       // 8 bit lengths, no cascade byte
    LongCmd = 0xA4,        // 16 bit lengths, no cascade byte
    CascadeShortCmd = 0xB3, // 8 bit lengths, followed by a cascade byte
    CascadeLongCmd = 0xB4,  // 16 bit lengths, followed by a cascade byte
}

// which IC of a cascaded pair the command is for; the flash is attached to
// the master IC, so firmware updates only use Master
#[repr(u8)]
enum FuIlitekTddiCascade {
    Master = 0x01,
    Secondary = 0x02,
    Both = 0x03,
}

#[repr(u8)]
enum FuIlitekTddiCmd {
    HidReportCtrl = 0x01,      // followed by a FuIlitekTddiCtrl and a FuIlitekTddiCtrlState
    GetTpInformation = 0x20,
    GetFirmwareVersion = 0x21,
    GetProtocolVersion = 0x22,
    GetCoreVersion = 0x23,     // also used to detect bootloader mode, returns zero there
    GetCoreVersionNew = 0x24,
    Ice = 0x25,                // direct register access, followed by a 24 bit address
    GetAllInformation = 0x2F,
    ProgramPrepare = 0x80,
    GetBootloaderVersion = 0x81,
    ProgramData = 0x82,
    SpiPassthrough = 0x84,     // bootloader forwards the next bytes to the SPI flash
    SetBootloaderMode = 0x8E,
    ReadDataCtrl = 0xF6,
}

// what is switched by HidReportCtrl
#[repr(u8)]
enum FuIlitekTddiCtrl {
    HidReport = 0x24,
}

#[repr(u8)]
enum FuIlitekTddiCtrlState {
    Disable = 0x00,
    Enable = 0x01,
}

#[repr(u8)]
enum FuIlitekTddiReportId {
    Cmd = 0x03,     // commands and replies to short commands
    Long = 0x05,    // program pages, and the replies to long commands
}

// registers reached with the ICE command
#[repr(u32)]
enum FuIlitekTddiReg {
    ChipResetKey = 0x00019878,   // value written to ChipReset
    ChipReset = 0x40050,
    Pid2 = 0x40098,              // when Pid[31:28] is 0xF
    Pid = 0x4009C,
    FlashCs = 0x41000,           // 0: select the SPI flash
    FlashDual = 0x41003,         // 1: dual SPI reads
    FlashKey = 0x41004,
    FlashTx = 0x41008,           // byte sent to the SPI flash
    CrcLen = 0x4100C,
    FlashRx = 0x41010,           // byte received from the SPI flash
    CrcEnable = 0x41016,
    CrcResult = 0x4101C,
    CrcStatus = 0x48007,
}

// SPI flash opcodes, sent either through SpiPassthrough or through ICE registers
#[repr(u8)]
enum FuIlitekTddiSpiCmd {
    WriteStatus = 0x01,
    ReadData = 0x03,
    ReadStatus = 0x05,
    WriteEnable = 0x06,
    WriteStatus3 = 0x11,
    ReadStatus3 = 0x15,
    SectorErase = 0x20,
    WriteStatus2 = 0x31,
    ReadStatus2 = 0x35,
    FastReadDual = 0x3B,
    ReadSfdp = 0x5A,
    ReadJedecId = 0x9F,
}

// 03 B3 wlen rlen cascade, then wlen bytes of payload starting with a FuIlitekTddiCmd;
// the whole report is padded to at least 16 bytes
#[derive(New, Getters, Default)]
#[repr(C, packed)]
struct FuStructIlitekTddiHidCmd {
    report_id: u8 == 0x03,
    packet_id: FuIlitekTddiPacketId == CascadeShortCmd,
    write_len: u8,
    read_len: u8,
    cascade: FuIlitekTddiCascade = Master,
}

// 03 B4 wlen rlen cascade, used when the read length is larger than 93 bytes
#[derive(New, Getters, Default)]
#[repr(C, packed)]
struct FuStructIlitekTddiHidLongCmd {
    report_id: u8 == 0x03,
    packet_id: FuIlitekTddiPacketId == CascadeLongCmd,
    write_len: u16le,
    read_len: u16le,
    cascade: FuIlitekTddiCascade = Master,
}

// 03 A3 wlen rlen without a cascade byte; only HidReportCtrl uses this form
#[derive(New, Getters, Default)]
#[repr(C, packed)]
struct FuStructIlitekTddiHidLegacyCmd {
    report_id: u8 == 0x03,
    packet_id: FuIlitekTddiPacketId == ShortCmd,
    write_len: u8,
    read_len: u8,
}

// reply to a short command: 03 A3|B3 len cmd, then the data; read as rlen + 3 bytes
#[derive(Parse, Default)]
#[repr(C, packed)]
struct FuStructIlitekTddiHidRes {
    report_id: u8 == 0x03,
    packet_id: u8,
    read_len: u8,
    cmd: u8,
}

// replies to long commands are fetched with HIDIOCGFEATURE on report 0x05 (300 bytes);
// this is the start of the GetAllInformation reply: the replies of the single
// commands, each after its command byte. The AP does not answer GetFirmwareVersion
// itself over HID, so this is the only way to read the version.
#[derive(Parse, Default)]
#[repr(C, packed)]
struct FuStructIlitekTddiAllInfo {
    report_id: FuIlitekTddiReportId == Long,
    cmd: FuIlitekTddiCmd == GetAllInformation,
    tp_info: [u8; 14],
    fw_version_cmd: FuIlitekTddiCmd == GetFirmwareVersion,
    fw_version: u32be,
    mp_version: u32be,
    core_version_cmd: FuIlitekTddiCmd == GetCoreVersionNew,
    core_version: u32be,
}

// ICE payload: 25 addr[3], then 1-4 data bytes (little endian) for a write
#[derive(New, Getters, Default)]
#[repr(C, packed)]
struct FuStructIlitekTddiIceCmd {
    cmd: FuIlitekTddiCmd == Ice,
    addr: u24le,
}

// payload sent once before programming: 80 08 80 00
#[derive(New, Default)]
#[repr(C, packed)]
struct FuStructIlitekTddiProgramPrepare {
    cmd: FuIlitekTddiCmd == ProgramPrepare,
    part_size: u8 = 0x08, // 0x08: 8K, 0x01: 256 bytes, 0x02: 512 bytes
    index: u16le = 0x0080, // unused by the bootloader
}

// one 2 KiB page, sent as a single feature report:
// 05 B4 len len 00 00 cascade 82 08 00 addr[3] data[2048] checksum;
// checksum is the two's complement of the sum of the first (size - 2) bytes
#[derive(New, Getters, Default)]
#[repr(C, packed)]
struct FuStructIlitekTddiProgramPage {
    report_id: FuIlitekTddiReportId == Long,
    packet_id: FuIlitekTddiPacketId == CascadeLongCmd,
    write_len: u16le = $struct_size,
    read_len: u16le = 0x0,
    cascade: FuIlitekTddiCascade = Master,
    cmd: FuIlitekTddiCmd == ProgramData,
    index: u16le = 0x0008, // unused by the bootloader
    addr: u24le,
    data: [u8; 2048],
    checksum: u8,
}
