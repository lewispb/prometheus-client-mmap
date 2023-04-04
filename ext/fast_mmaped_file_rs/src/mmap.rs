use magnus::exception::*;
use magnus::prelude::*;
use magnus::typed_data::Obj;
use magnus::value::Fixnum;
use magnus::{eval, scan_args, Error, Integer, RArray, RClass, RHash, RString, Value};
use std::cell::RefCell;
use std::fs::File;

use crate::err;
use crate::error::MmapError;
use crate::file_entry::FileEntry;
use crate::map::EntryMap;
use crate::Result;
use inner::InnerMmap;

mod inner;

/// A Rust struct wrapped in a Ruby object, providing access to a memory-mapped
/// file used to store, update, and read out Prometheus metrics.
///
/// - File format:
///     - Header:
///         - 4 bytes: u32 - total size of metrics in file.
///         - 4 bytes: NUL byte padding.
///     - Repeating metrics entries:
///         - 4 bytes: u32 - entry JSON string size.
///         - `N` bytes: UTF-8 encoded JSON string used as entry key.
///         - (8 - (4 + `N`) % 8) bytes: 1 to 8 padding space (0x20) bytes to
///           reach 8-byte alignment.
///         - 8 bytes: f64 - entry value.
///
/// All numbers are saved in native-endian format.
///
/// Generated via [luismartingarcia/protocol](https://github.com/luismartingarcia/protocol):
///
///
/// ```
/// protocol "Used:4,Pad:4,K1 Size:4,K1 Name:4,K1 Value:8,K2 Size:4,K2 Name:4,K2 Value:8"
///
/// 0                   1                   2                   3
/// 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
/// +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
/// |  Used |  Pad  |K1 Size|K1 Name|   K1 Value    |K2 Size|K2 Name|
/// +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
/// |  K2 Value   |
/// +-+-+-+-+-+-+-+
/// ```
//
// The API imposed by `magnus` requires all methods to use shared borrows.
// This means we can't store any mutable state in the top-level struct,
// and must store the interior data behind a `RefCell`, which adds run-time
// checks that mutable operations have no concurrent read or writes.
//
// We are further limited by the need to support subclassing in Ruby, which
// requires us to define an allocation function for the class, the
// `magnus::class::define_alloc_func()` function. This needs a support the
// `Default` trait, so a `File` cannot directly help by the object being
// constructed. Having the `RefCell` hold an `Option` of the interior object
// resolves this.
#[derive(Debug, Default)]
#[magnus::wrap(class = "FastMmapedFileRs", free_immediately, size)]
pub struct MmapedFile(RefCell<Option<InnerMmap>>);

impl MmapedFile {
    /// call-seq:
    ///   new(file)
    ///
    /// create a new Mmap object
    ///
    /// * <em>file</em>
    ///
    ///
    ///     Creates a mapping that's shared with all other processes
    ///     mapping the same area of the file.
    pub fn new(klass: RClass, args: &[Value]) -> magnus::error::Result<Obj<Self>> {
        let args = scan_args::scan_args::<(RString,), (), (), (), (), ()>(args)?;
        let path = args.required.0;

        let refc = MmapedFile(RefCell::new(None));
        let obj = Obj::wrap_as(refc, klass);

        let _: Value = obj.funcall("initialize", (path,))?;

        Ok(obj)
    }

    /// Initialize a new `FastMmapedFileRs` object. This must be defined in
    /// order for inheritance to work.
    pub fn initialize(rb_self: Obj<Self>, fname: String) -> magnus::error::Result<()> {
        let file = File::options()
            .read(true)
            .write(true)
            .open(&fname)
            .map_err(|_| err!(arg_error(), "Can't open {}", fname))?;

        let inner = InnerMmap::new(fname.into(), file)?;
        rb_self.insert_inner(inner);

        let weak_klass = RClass::from_value(eval("ObjectSpace::WeakMap")?)
            .ok_or_else(|| err!(no_method_error(), "unable to create WeakMap"))?;
        let weak_obj_tracker = weak_klass.new_instance(())?;

        // We will need to iterate over strings backed by the mmapped file, but
        // don't want to prevent the GC from reaping them when the Ruby code
        // has finished with them. `ObjectSpace::WeakMap` allows us to track
        // them without extending their lifetime.
        //
        // https://ruby-doc.org/core-3.0.0/ObjectSpace/WeakMap.html
        rb_self.ivar_set("@weak_obj_tracker", weak_obj_tracker)?;

        Ok(())
    }

    /// Read the list of files provided from Ruby and convert them to a Prometheus
    /// metrics String.
    pub fn to_metrics(file_list: RArray) -> magnus::error::Result<String> {
        let mut map = EntryMap::new();
        map.aggregate_files(file_list)?;

        let sorted = map.into_sorted()?;

        FileEntry::entries_to_string(sorted).map_err(|e| e.into())
    }

    /// Document-method: []
    /// Document-method: slice
    ///
    /// call-seq: [](args)
    ///
    /// Element reference - with the following syntax:
    ///
    ///   self[nth]
    ///
    /// retrieve the <em>nth</em> character
    ///
    ///   self[start..last]
    ///
    /// return a substring from <em>start</em> to <em>last</em>
    ///
    ///   self[start, length]
    ///
    /// return a substring of <em>lenght</em> characters from <em>start</em>
    pub fn slice(_rb_self: Obj<Self>, _args: &[Value]) -> magnus::error::Result<RString> {
        unimplemented!();
    }

    /// Document-method: msync
    /// Document-method: sync
    /// Document-method: flush
    ///
    /// call-seq: msync
    ///
    /// flush the file
    pub fn sync(&self, _args: &[Value]) -> magnus::error::Result<()> {
        unimplemented!();
    }

    /// Document-method: munmap
    /// Document-method: unmap
    ///
    /// call-seq: munmap
    ///
    /// terminate the association
    pub fn munmap(_rb_self: Obj<Self>) -> magnus::error::Result<()> {
        unimplemented!();
    }

    /// Fetch the `used` header from the `.db` file, the length
    /// in bytes of the data written to the file.
    pub fn load_used(&self) -> magnus::error::Result<Integer> {
        unimplemented!();
    }

    /// Update the `used` header for the `.db` file, the length
    /// in bytes of the data written to the file.
    pub fn save_used(_rb_self: Obj<Self>, _used: Fixnum) -> magnus::error::Result<Fixnum> {
        unimplemented!();
    }

    /// Fetch the value associated with a key from the mmap.
    /// If no entry is present, initialize with the default
    /// value provided.
    pub fn fetch_entry(
        _rb_self: Obj<Self>,
        _positions: RHash,
        _key: RString,
        _default_value: f64,
    ) -> magnus::error::Result<f64> {
        unimplemented!();
    }

    /// Update the value of an existing entry, if present. Otherwise create a new entry
    /// for the key.
    pub fn upsert_entry(
        _rb_self: Obj<Self>,
        _positions: RHash,
        _key: RString,
        _value: f64,
    ) -> magnus::error::Result<f64> {
        unimplemented!();
    }

    /// Takes a closure with immutable access to InnerMmap. Will fail if the inner
    /// object has a mutable borrow or has been dropped.
    fn inner<F, T>(&self, func: F) -> Result<T>
    where
        F: FnOnce(&InnerMmap) -> Result<T>,
    {
        let inner_opt = self
            .0
            .try_borrow()
            .map_err(|_| MmapError::ConcurrentAccess)?;

        let inner = inner_opt.as_ref().ok_or(MmapError::UnmappedFile)?;

        func(inner)
    }

    /// Takes a closure with mutable access to InnerMmap. Will fail if the inner
    /// object has an existing mutable borrow, has been dropped, or it is
    /// frozen.
    fn inner_mut<F, T>(&self, func: F) -> Result<T>
    where
        F: FnOnce(&mut InnerMmap) -> Result<T>,
    {
        let mut inner_opt = self
            .0
            .try_borrow_mut()
            .map_err(|_| MmapError::ConcurrentAccess)?;

        let inner = inner_opt.as_mut().ok_or(MmapError::UnmappedFile)?;

        func(inner)
    }

    /// Take ownership of the `InnerMmap` from the `RefCell`.
    fn take_inner(&self) -> Result<InnerMmap> {
        // This will panic if a mutable borrow is already held.
        match self.0.take() {
            Some(i) => Ok(i),
            _ => Err(MmapError::UnmappedFile),
        }
    }

    /// Move `new_inner` into the `RefCell`.
    fn insert_inner(&self, new_inner: InnerMmap) {
        let new_refc = RefCell::new(Some(new_inner));
        self.0.swap(&new_refc)
    }
}
