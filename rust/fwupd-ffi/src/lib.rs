/*
 * Copyright 2026 Red Hat
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

// All public functions in this crate are unsafe extern "C" FFI wrappers.
// The safety contract is uniform: callers must pass valid C pointers as
// documented in the corresponding C header files.
#![allow(clippy::missing_safety_doc)]

//! C-compatible FFI bindings for the fwupd Rust implementations.
//!
//! This crate provides `#[no_mangle] extern "C"` wrappers around the pure-Rust
//! `fwupd` crate, producing a static library that can be linked into other
//! components of fwupd.

#[macro_use]
#[allow(unused)]
pub(crate) mod glib;
pub mod cab;
pub mod compressor;
pub mod cstream;
pub mod json;
pub mod streams;

/// Create a mutable byte slice over a C output buffer that may be uninitialized.
///
/// C callers often pass stack or heap buffers that have not been written to, e.g. ones marked with
/// `G_GNUC_UNINITIALIZED`, and creating a `&mut [u8]` over uninitialized memory is undefined
/// behavior in Rust. Zero the requested range first; this only costs `count` bytes.
///
/// # Safety
/// `buf` must be non-NULL and point to at least `count` writable bytes, and must not be aliased
/// for the lifetime of the returned slice.
pub(crate) unsafe fn slice_from_out_buf<'a>(buf: *mut u8, count: usize) -> &'a mut [u8] {
    unsafe {
        std::ptr::write_bytes(buf, 0, count);
        std::slice::from_raw_parts_mut(buf, count)
    }
}
