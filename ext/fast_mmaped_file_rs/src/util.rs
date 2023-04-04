use nix::errno::Errno;
use nix::libc::c_long;
use std::fmt::Display;
use std::io;

use crate::error::MmapError;
use crate::Result;

/// Wrapper around `checked_add()` that converts failures
/// to `MmapError::Overflow`.
pub trait CheckedOps: Sized {
    fn add_chk(self, rhs: Self) -> Result<Self>;
    fn mul_chk(self, rhs: Self) -> Result<Self>;
}

impl CheckedOps for usize {
    fn add_chk(self, rhs: Self) -> Result<Self> {
        self.checked_add(rhs)
            .ok_or_else(|| MmapError::overflowed(self, rhs, "adding"))
    }

    fn mul_chk(self, rhs: Self) -> Result<Self> {
        self.checked_mul(rhs)
            .ok_or_else(|| MmapError::overflowed(self, rhs, "multiplying"))
    }
}

impl CheckedOps for c_long {
    fn add_chk(self, rhs: Self) -> Result<Self> {
        self.checked_add(rhs)
            .ok_or_else(|| MmapError::overflowed(self, rhs, "adding"))
    }

    fn mul_chk(self, rhs: Self) -> Result<Self> {
        self.checked_mul(rhs)
            .ok_or_else(|| MmapError::overflowed(self, rhs, "multiplying"))
    }
}

/// A wrapper around `TryFrom`, returning `MmapError::FailedCast` on error.
pub fn cast_chk<T, U>(val: T, name: &str) -> Result<U>
where
    T: Copy + Display,
    U: std::convert::TryFrom<T>,
{
    U::try_from(val).map_err(|_| MmapError::failed_cast::<T, U>(val, name))
}

/// Retrieve errno(3).
pub fn errno() -> i32 {
    // UNWRAP: This will always return `Some` when called from `last_os_error()`.
    io::Error::last_os_error().raw_os_error().unwrap()
}

/// Get the error string associated with errno(3).
/// Equivalent to strerror(3).
pub fn strerror(errno: i32) -> &'static str {
    Errno::from_i32(errno).desc()
}
