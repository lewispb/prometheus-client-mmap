use std::mem::size_of;

use crate::error::MmapError;
use crate::util;
use crate::util::CheckedOps;
use crate::Result;

/// The logic to save a `MetricsEntry`, or parse one from a byte slice.
#[derive(PartialEq, Clone, Debug)]
pub struct RawEntry<'a> {
    bytes: &'a [u8],
    encoded_len: usize,
}

impl<'a> RawEntry<'a> {
    /// Save an entry to the mmap, returning the value offset in the newly created entry.
    pub fn save(bytes: &'a mut [u8], key: &[u8], value: f64) -> Result<usize> {
        let total_len = Self::calc_total_len(key.len())?;

        if total_len > bytes.len() {
            return Err(MmapError::Other(format!(
                "entry length {total_len} larger than slice length {}",
                bytes.len()
            )));
        }

        // CAST: `calc_len` runs `check_encoded_len`, we know the key len
        // is less than i32::MAX. No risk of overflows or failed casts.
        let key_len: u32 = key.len() as u32;

        // Write the key length to the mmap.
        bytes[..size_of::<u32>()].copy_from_slice(&key_len.to_ne_bytes());

        // Advance slice past the size.
        let bytes = &mut bytes[size_of::<u32>()..];

        bytes[..key.len()].copy_from_slice(key);

        // Advance to end of key.
        let bytes = &mut bytes[key.len()..];

        let pad_len = Self::padding_len(key.len());
        bytes[..pad_len].fill(b' ');
        let bytes = &mut bytes[pad_len..];

        bytes[..size_of::<f64>()].copy_from_slice(&value.to_ne_bytes());

        Self::calc_value_offset(key.len())
    }

    /// Parse a byte slice starting into an `MmapEntry`.
    pub fn from_slice(bytes: &'a [u8]) -> Result<Self> {
        // CAST: no-op on 32-bit, widening on 64-bit.
        let encoded_len = util::read_u32(bytes, 0)? as usize;

        let total_len = Self::calc_total_len(encoded_len)?;

        // Confirm the value is in bounds of the slice provided.
        if total_len > bytes.len() {
            return Err(MmapError::out_of_bounds(total_len, bytes.len()));
        }

        // Advance slice past length int and cut at end of entry.
        let bytes = &bytes[size_of::<u32>()..total_len];

        Ok(Self { bytes, encoded_len })
    }

    /// Read the `f64` value of an entry from memory.
    #[inline]
    pub fn value(&self) -> f64 {
        // We've stripped off the leading u32, don't include that here.
        let offset = self.encoded_len + Self::padding_len(self.encoded_len);

        // UNWRAP: We confirm in the constructor that the value offset
        // is in-range for the slice.
        util::read_f64(self.bytes, offset).unwrap()
    }

    /// The length of the entry key without padding.
    #[inline]
    pub fn encoded_len(&self) -> usize {
        self.encoded_len
    }

    /// Returns a slice with the JSON string in the entry, excluding padding.
    #[inline]
    pub fn json(&self) -> &[u8] {
        &self.bytes[..self.encoded_len]
    }

    /// Calculate the total length of an `MmapEntry`, including the string length,
    /// string, padding, and value.
    #[inline]
    pub fn total_len(&self) -> usize {
        // UNWRAP:: We confirmed in the constructor that this doesn't overflow.
        Self::calc_total_len(self.encoded_len).unwrap()
    }

    /// Calculate the total length of an `MmapEntry`, including the string length,
    /// string, padding, and value. Validates encoding_len is within expected bounds.
    #[inline]
    pub fn calc_total_len(encoded_len: usize) -> Result<usize> {
        Self::calc_value_offset(encoded_len)?.add_chk(size_of::<f64>())
    }

    /// Calculate the value offset of an `MmapEntry`, including the string length,
    /// string, padding. Validates encoding_len is within expected bounds.
    #[inline]
    pub fn calc_value_offset(encoded_len: usize) -> Result<usize> {
        Self::check_encoded_len(encoded_len)?;

        Ok(size_of::<u32>() + encoded_len + Self::padding_len(encoded_len))
    }

    /// Calculate the number of padding bytes to add to the value key to reach
    /// 8-byte alignment. Does not validate key length.
    #[inline]
    pub fn padding_len(encoded_len: usize) -> usize {
        8 - (size_of::<u32>() + encoded_len) % 8
    }

    #[inline]
    fn check_encoded_len(encoded_len: usize) -> Result<()> {
        if encoded_len as u64 > i32::MAX as u64 {
            return Err(MmapError::KeyLength);
        }
        Ok(())
    }
}
