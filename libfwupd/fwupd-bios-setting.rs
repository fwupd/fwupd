// Copyright 2025 Richard Hughes <richard@hughsie.com>
// SPDX-License-Identifier: LGPL-2.1-or-later

// The type of BIOS setting.
// Since: 1.8.4
enum FwupdBiosSettingKind {
    // BIOS setting type is unknown.
    Unknown,
    // BIOS setting that has enumerated possible values.
    Enumeration,
    // BIOS setting that is an integer.
    Integer,
    // BIOS setting that accepts a string.
    String,
}

// Flags used to represent BIOS setting attributes.
// Since: 2027.0
#[derive(ToString(enum), FromString(enum))]
enum FwupdBiosSettingFlags {
    // No flags are set.
    None = 0,
    // The setting can be read.
    Readable = 1 << 0,
    // The setting can be written.
    Writable = 1 << 1,
    // The flag is unknown, typically caused by using mismatched client and daemon.
    Unknown = u64::MAX,
}
