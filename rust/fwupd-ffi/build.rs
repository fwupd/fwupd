/*
 * Copyright 2026 Advanced Micro Devices, Inc.
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

fn main() {
    println!("cargo:rerun-if-env-changed=FWUPD_GLIB_LIBDIR");
    if let Ok(libdir) = std::env::var("FWUPD_GLIB_LIBDIR") {
        if !libdir.is_empty() {
            println!("cargo:rustc-link-search=native={libdir}");
        }
    }
}
