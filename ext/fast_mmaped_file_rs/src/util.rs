use nix::errno::Errno;
use std::io;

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
