// Copyright 2026 Richard Hughes <richard@hughsie.com>
// SPDX-License-Identifier: LGPL-2.1-or-later

// The forced DRM connector status, as written to the `status` sysfs attribute.
#[derive(ToString)]
enum FuDrmConnectorStatus {
    Unknown,
    Detect,                 // Use the real connector state
    On,                     // Force the connector on
    OnDigital,              // Force the connector on, using the digital output
    Off,                    // Force the connector off
}
