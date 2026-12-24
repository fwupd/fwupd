// Copyright 2026 Harsha Muttavarapu <harshams@google.com>
// SPDX-License-Identifier: LGPL-2.1-or-later

#[derive(ToString)]
enum FuAndroidBluetoothOpKind {
    None,
    RegisterClient,
    Connect,
    DiscoverServices,
    ReadChar,
    WriteChar,
    WriteDesc,
}

// AIDL transaction codes tracking AOSP packages/modules/Bluetooth internal
// interfaces (FIRST_CALL_TRANSACTION (1) + method ordinal)
enum FuAndroidBluetoothManagerTx {
    RegisterAdapter = 1,
    UnregisterAdapter = 2,
    GetState = 3,
}

enum FuAndroidBluetoothManagerCbTx {
    OnServiceUp = 1,
    OnServiceDown = 2,
    OnBtOn = 3,
    OnBtOff = 4,
}

enum FuAndroidBluetoothAdapterTx {
    GetBondedDevices = 15,
    GetBondState = 20,
    GetConnectionState = 23,
    GetRemoteName = 25,
    GetRemoteType = 26,
    GetRemoteAlias = 27,
    GetBatteryLevel = 35,
    RegisterConnectionCb = 79,
    UnregisterConnectionCb = 80,
    GetBluetoothGatt = 103,
    IsConnected = 118,
}

enum FuAndroidBluetoothConnCbTx {
    OnConnected = 1,
    OnDisconnected = 2,
}

enum FuAndroidBluetoothGattTx {
    RegisterClient = 2,
    UnregisterClient = 3,
    ClientConnect = 4,
    ClientDisconnect = 5,
    DiscoverServices = 9,
    ReadCharacteristic = 11,
    WriteCharacteristic = 13,
    ReadDescriptor = 14,
    WriteDescriptor = 15,
    RegisterNotification = 16,
    ConfigureMtu = 20,
}

enum FuAndroidBluetoothGattCbTx {
    OnClientRegistered = 1,
    OnConnectionState = 2,
    OnSearchComplete = 5,
    OnCharRead = 6,
    OnCharWrite = 7,
    OnDescRead = 9,
    OnDescWrite = 10,
    OnNotify = 11,
    OnConfigureMtu = 13,
}

enum FuAndroidBluetoothAdapterState {
    Off = 10,
    TurningOn = 11,
    On = 12,
    TurningOff = 13,
    BleTurningOn = 14,
    BleOn = 15,
    BleTurningOff = 16,
}

enum FuAndroidBluetoothBondState {
    None = 10,
    Bonding = 11,
    Bonded = 12,
}

enum FuAndroidBluetoothDeviceType {
    Unknown,
    Classic,
    Le,
    Dual,
}

enum FuAndroidBluetoothAddressType {
    Public = 0x00,
    Random = 0x01,
    Anonymous = 0xff,
    Unknown = 0xffff,
}

enum FuAndroidBluetoothTransport {
    Auto,
    Bredr,
    Le,
}

enum FuAndroidBluetoothConnState {
    Disconnected = 0,
    Connected = 1,
    EncryptedBredr = 2,
    EncryptedLe = 4,
}

enum FuAndroidBluetoothGattStatus {
    Success = 0x00,
    ReadNotPermitted = 0x02,
    WriteNotPermitted = 0x03,
    InsufficientAuthentication = 0x05,
    RequestNotSupported = 0x06,
    InvalidOffset = 0x07,
    InsufficientAuthorization = 0x08,
    InvalidAttributeLength = 0x0d,
    InsufficientEncryption = 0x0f,
    ConnectionCongested = 0x8f,
    ConnectionTimeout = 0x93,
    Failure = 0x101,
}

enum FuAndroidBluetoothGattAuth {
    None,
    NoMitm,
    Mitm,
}

enum FuAndroidBluetoothGattWriteType {
    NoResponse = 1,
    Default = 2,
    Signed = 4,
}

enum FuAndroidBluetoothGattProp {
    Broadcast = 0x01,
    Read = 0x02,
    WriteNoResponse = 0x04,
    Write = 0x08,
    Notify = 0x10,
    Indicate = 0x20,
    SignedWrite = 0x40,
    ExtendedProps = 0x80,
}

enum FuAndroidBluetoothPnpVendorSource {
    Bluetooth = 0x01,
    Usb = 0x02,
}

#[derive(Parse)]
#[repr(C, packed)]
struct FuStructAndroidBluetoothPnpId {
    vendor_id_source: u8,
    vendor_id: u16le,
    product_id: u16le,
    product_version: u16le,
}
