use libc::off_t;
use memmap2::{MmapMut, MmapOptions};
use nix::libc::c_long;
use std::fs::File;
use std::mem::size_of;
use std::ops::Range;
use std::os::unix::prelude::{AsRawFd, RawFd};
use std::path::PathBuf;

use crate::error::{MmapError, RubyError};
use crate::util::CheckedOps;
use crate::util::{self, errno};
use crate::Result;
use crate::HEADER_SIZE;

/// A mmapped file and its metadata. Ruby never directly interfaces
/// with this struct.
#[derive(Debug)]
pub(super) struct InnerMmap {
    /// The handle of the file being mmapped. When resizing the
    /// file we must drop the `InnerMmap` while keeping this open,
    /// truncate/extend the file, and establish a new `InnerMmap` to
    /// re-map it.
    file: File,
    /// The path of the file.
    path: PathBuf,
    /// The mmap itself. When initializing a new entry the length of
    /// the mmap is used for bounds checking.
    map: MmapMut,
    /// The length of data written to the file, used to validate
    /// whether a `load/save_value` call is in bounds and the length
    /// we truncate the file to when unmapping.
    ///
    /// Equivalent to `i_mm->t->real` in the C implementation.
    len: usize,
}

impl InnerMmap {
    /// Constructs a new `InnerMmap`, mmapping `path`.
    /// Use when mmapping a file for the first time. When re-mapping a file
    /// after expanding it the `reestablish` function should be used.
    pub fn new(path: PathBuf, file: File) -> Result<Self> {
        let stat = file.metadata().map_err(|e| {
            MmapError::legacy(
                format!("Can't stat {}: {e}", path.display()),
                RubyError::Arg,
            )
        })?;

        let file_size = util::cast_chk::<_, usize>(stat.len(), "file length")?;

        // We need to ensure the underlying file descriptor is at least a page size.
        // Otherwise, we could get a SIGBUS error if mmap() attempts to read or write
        // past the file.
        let reserve_size = Self::next_page_boundary(file_size)?;

        // Cast: no-op.
        Self::reserve_mmap_file_bytes(file.as_raw_fd(), reserve_size as off_t).map_err(|e| {
            MmapError::legacy(
                format!(
                    "Can't reserve {reserve_size} bytes for memory-mapped file in {}: {e}",
                    path.display()
                ),
                RubyError::Io,
            )
        })?;

        // Ensure we always have space for the header.
        let map_len = file_size.max(HEADER_SIZE);

        // SAFETY: There is the possibility of UB if the file is modified outside of
        // this program.
        let map = unsafe { MmapOptions::new().len(map_len).map_mut(&file) }.map_err(|e| {
            MmapError::legacy(format!("mmap failed ({}): {e}", errno()), RubyError::Arg)
        })?;

        let len = file_size;

        Ok(Self {
            file,
            path,
            map,
            len,
        })
    }

    /// Re-mmap a file that was previously mapped.
    pub fn reestablish(path: PathBuf, file: File, map_len: usize) -> Result<Self> {
        // SAFETY: There is the possibility of UB if the file is modified outside of
        // this program.
        let map = unsafe { MmapOptions::new().len(map_len).map_mut(&file) }.map_err(|e| {
            MmapError::legacy(format!("mmap failed ({}): {e}", errno()), RubyError::Arg)
        })?;

        // TODO should we keep this as the old len? We'd want to be able to truncate
        // to the old length at this point if closing the file. Matching C implementation
        // for now.
        let len = map_len;

        Ok(Self {
            file,
            path,
            map,
            len,
        })
    }
    // From https://stackoverflow.com/a/22820221: The difference with
    // ftruncate(2) is that (on file systems supporting it, e.g. Ext4)
    // disk space is indeed reserved by posix_fallocate but ftruncate
    // extends the file by adding holes (and without reserving disk
    // space).
    #[cfg(target_os = "linux")]
    fn reserve_mmap_file_bytes(fd: RawFd, len: off_t) -> nix::Result<()> {
        nix::fcntl::posix_fallocate(fd, 0, len)
    }

    // We simplify the reference implementation since we generally
    // don't need to reserve more than a page size.
    #[cfg(not(target_os = "linux"))]
    fn reserve_mmap_file_bytes(fd: RawFd, len: off_t) -> nix::Result<()> {
        nix::unistd::ftruncate(fd, len)
    }

    fn next_page_boundary(len: usize) -> Result<c_long> {
        use nix::unistd::{self, SysconfVar};

        let len = c_long::try_from(len)
            .map_err(|_| MmapError::failed_cast::<_, c_long>(len, "file len"))?;

        let mut page_size = match unistd::sysconf(SysconfVar::PAGE_SIZE) {
            Ok(Some(p)) if p > 0 => p,
            Ok(Some(p)) => {
                return Err(MmapError::legacy(
                    format!("Invalid page size {p}"),
                    RubyError::Io,
                ))
            }
            Ok(None) => {
                return Err(MmapError::legacy(
                    "No system page size found",
                    RubyError::Io,
                ))
            }
            Err(_) => {
                return Err(MmapError::legacy(
                    "Failed to get system page size: {e}",
                    RubyError::Io,
                ))
            }
        };

        while page_size < len {
            page_size = page_size.mul_chk(2)?;
        }

        Ok(page_size)
    }
}

#[cfg(test)]
mod test {
    use nix::unistd::{self, SysconfVar};

    use super::*;
    use crate::testhelper::{self, TestEntry, TestFile};
    use crate::HEADER_SIZE;

    #[test]
    fn test_new() {
        struct TestCase {
            name: &'static str,
            existing: bool,
            expected_len: usize,
        }

        let page_size = unistd::sysconf(SysconfVar::PAGE_SIZE).unwrap().unwrap();

        let json = r#"["first_family","first_name",["label_a","label_b"],["value_a","value_b"]]"#;
        let value = 1.0;
        let entry_len = TestEntry::new(json, value).as_bytes().len();

        let tc = vec![
            TestCase {
                name: "empty file",
                existing: false,
                expected_len: 0,
            },
            TestCase {
                name: "existing file",
                existing: true,
                expected_len: HEADER_SIZE + entry_len,
            },
        ];

        for case in tc {
            let name = case.name;

            let data = match case.existing {
                true => testhelper::entries_to_db(&[json], &[1.0], None),
                false => Vec::new(),
            };

            let TestFile {
                file: original_file,
                path,
                dir: _dir,
            } = TestFile::new(&data);

            let original_stat = original_file.metadata().unwrap();

            let inner = InnerMmap::new(path.clone(), original_file).unwrap();

            let updated_file = File::open(&path).unwrap();
            let updated_stat = updated_file.metadata().unwrap();

            assert!(
                updated_stat.len() > original_stat.len(),
                "test case: {name} - file has been extended"
            );

            assert_eq!(
                updated_stat.len(),
                page_size as u64,
                "test case: {name} - file extended to page size"
            );

            assert_eq!(
                inner.capacity() as u64,
                original_stat.len().max(HEADER_SIZE as u64),
                "test case: {name} - mmap capacity matches original file len, unless smaller than HEADER_SIZE"
            );

            assert_eq!(
                case.expected_len,
                inner.len(),
                "test case: {name} - len set"
            );
        }
    }

    #[test]
    fn test_reestablish() {
        struct TestCase {
            name: &'static str,
            target_len: usize,
            expected_len: usize,
        }

        let json = r#"["first_family","first_name",["label_a","label_b"],["value_a","value_b"]]"#;

        let tc = vec![TestCase {
            name: "ok",
            target_len: 4096,
            expected_len: 4096,
        }];

        for case in tc {
            let name = case.name;

            let data = testhelper::entries_to_db(&[json], &[1.0], None);

            let TestFile {
                file: original_file,
                path,
                dir: _dir,
            } = TestFile::new(&data);

            let inner =
                InnerMmap::reestablish(path.clone(), original_file, case.target_len).unwrap();

            assert_eq!(
                case.target_len,
                inner.capacity(),
                "test case: {name} - mmap capacity set to target len",
            );

            assert_eq!(
                case.expected_len,
                inner.len(),
                "test case: {name} - len set"
            );
        }
    }
}
