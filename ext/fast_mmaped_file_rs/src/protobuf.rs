//! Renders aggregated entries as the Prometheus protobuf exposition format
//! (varint-length-delimited `io.prometheus.client.MetricFamily` messages).
//!
//! This is the only format Prometheus ingests native histograms through.
//! Counters and gauges are rendered too, so one endpoint can serve everything.
//! Doing this in Rust rather than Ruby avoids parsing each entry's JSON and
//! building protobuf objects on the Ruby heap, which dominates scrape time
//! when a native histogram expands into tens of sparse-bucket entries per
//! label set.

use std::collections::BTreeMap;

use serde::Deserialize;
use smallvec::SmallVec;

use crate::error::MmapError;
use crate::file_entry::FileEntry;
use crate::Result;

// io.prometheus.client MetricType enum values.
const TYPE_COUNTER: u64 = 0;
const TYPE_GAUGE: u64 = 1;
const TYPE_HISTOGRAM: u64 = 4;

/// One entry's parsed JSON key: `[family, name, [label keys], [label values]]`.
#[derive(Deserialize)]
struct Parsed<'a> {
    family: &'a str,
    name: &'a str,
    #[serde(borrow)]
    keys: SmallVec<[&'a str; 8]>,
    values: SmallVec<[serde_json::Value; 8]>,
}

enum Sign {
    Positive,
    Negative,
    Zero,
}

/// Accumulated native histogram state for one (family, label set), keyed while
/// merging entries across processes.
#[derive(Default)]
struct NativeHistogram {
    labels: Vec<(String, String)>,
    sample_sum: f64,
    sample_count: u64,
    zero_count: u64,
    // schema => (bucket index => count); kept per-schema so mixed schemas
    // (config changed between deploys) can be downscaled to the coarsest.
    positive: BTreeMap<i32, BTreeMap<i32, i64>>,
    negative: BTreeMap<i32, BTreeMap<i32, i64>>,
}

/// A simple metric (counter or gauge): its label pairs and value.
struct SimpleMetric {
    labels: Vec<(String, String)>,
    value: f64,
}

#[derive(Default)]
struct Family {
    counters: Vec<SimpleMetric>,
    gauges: Vec<SimpleMetric>,
    histograms: BTreeMap<String, NativeHistogram>,
}

/// Render aggregated entries to the protobuf exposition format.
pub fn entries_to_protobuf(entries: Vec<FileEntry>, zero_threshold: f64) -> Result<Vec<u8>> {
    let mut families: BTreeMap<String, Family> = BTreeMap::new();

    for entry in &entries {
        let type_name = entry.meta.type_.name().map_err(|e| {
            MmapError::Other(format!("failed to read metric type symbol: {e}"))
        })?;

        let parsed: Parsed = match serde_json::from_str(&entry.data.json) {
            Ok(p) => p,
            Err(_) => continue,
        };
        if parsed.keys.len() != parsed.values.len() {
            continue;
        }

        match type_name.as_ref() {
            "nativehistogram" => accumulate_native(&mut families, &parsed, entry.meta.value),
            "counter" => families
                .entry(parsed.family.to_owned())
                .or_default()
                .counters
                .push(SimpleMetric {
                    labels: label_pairs(&parsed, None),
                    value: entry.meta.value,
                }),
            "gauge" => families
                .entry(parsed.family.to_owned())
                .or_default()
                .gauges
                .push(SimpleMetric {
                    labels: label_pairs(&parsed, entry.data.pid.as_deref()),
                    value: entry.meta.value,
                }),
            // Classic histograms and summaries are served by the text format.
            _ => continue,
        }
    }

    let mut out = Vec::new();
    for (name, family) in families {
        // In io.prometheus.client.Metric, gauge is field 2 and counter is field 3.
        if !family.counters.is_empty() {
            write_delimited(&mut out, &simple_family(&name, TYPE_COUNTER, &family.counters, 3));
        }
        if !family.gauges.is_empty() {
            write_delimited(&mut out, &simple_family(&name, TYPE_GAUGE, &family.gauges, 2));
        }
        if !family.histograms.is_empty() {
            write_delimited(&mut out, &histogram_family(&name, &family.histograms, zero_threshold));
        }
    }

    Ok(out)
}

fn accumulate_native(families: &mut BTreeMap<String, Family>, parsed: &Parsed, value: f64) {
    // Only bucket entries carry the "nh" label; sum and count entries don't.
    let nh_pos = parsed.keys.iter().position(|&k| k == "nh");

    let labels = match nh_pos {
        Some(pos) => label_pairs_excluding(parsed, pos),
        None => label_pairs(parsed, None),
    };
    let group_key = labels
        .iter()
        .map(|(k, v)| format!("{k}\x00{v}"))
        .collect::<Vec<_>>()
        .join("\x01");

    let acc = families
        .entry(parsed.family.to_owned())
        .or_default()
        .histograms
        .entry(group_key)
        .or_default();

    if acc.labels.is_empty() && !labels.is_empty() {
        acc.labels = labels;
    }

    if parsed.name.ends_with("_sum") {
        acc.sample_sum += value;
    } else if parsed.name.ends_with("_count") {
        acc.sample_count += value as u64;
    } else if parsed.name.ends_with("_bucket") {
        let Some(nh) = nh_pos.and_then(|pos| parsed.values[pos].as_str()) else {
            return;
        };
        let Some((schema, sign, index)) = parse_nh(nh) else {
            return;
        };
        match sign {
            Sign::Zero => acc.zero_count += value as u64,
            Sign::Positive => {
                *acc.positive.entry(schema).or_default().entry(index).or_insert(0) += value as i64
            }
            Sign::Negative => {
                *acc.negative.entry(schema).or_default().entry(index).or_insert(0) += value as i64
            }
        }
    }
}

/// Parse an "nh" label value, "s{schema}{p|n|z}{index}", e.g. "s3p-21", "s-1n4",
/// "s3z".
fn parse_nh(nh: &str) -> Option<(i32, Sign, i32)> {
    let rest = nh.strip_prefix('s')?;

    let sign_pos = rest.find(['p', 'n', 'z'])?;
    let schema: i32 = rest[..sign_pos].parse().ok()?;
    let sign = match &rest[sign_pos..sign_pos + 1] {
        "p" => Sign::Positive,
        "n" => Sign::Negative,
        "z" => return Some((schema, Sign::Zero, 0)),
        _ => return None,
    };
    let index: i32 = rest[sign_pos + 1..].parse().ok()?;

    Some((schema, sign, index))
}

fn label_pairs(parsed: &Parsed, pid: Option<&str>) -> Vec<(String, String)> {
    let mut labels = Vec::with_capacity(parsed.keys.len() + pid.is_some() as usize);
    for (key, value) in parsed.keys.iter().zip(parsed.values.iter()) {
        labels.push((key.to_string(), value_to_string(value)));
    }
    if let Some(pid) = pid {
        labels.push(("pid".to_string(), pid.to_string()));
    }
    labels
}

fn label_pairs_excluding(parsed: &Parsed, skip: usize) -> Vec<(String, String)> {
    let mut labels = Vec::with_capacity(parsed.keys.len().saturating_sub(1));
    for (i, (key, value)) in parsed.keys.iter().zip(parsed.values.iter()).enumerate() {
        if i == skip {
            continue;
        }
        labels.push((key.to_string(), value_to_string(value)));
    }
    labels
}

fn value_to_string(value: &serde_json::Value) -> String {
    match value {
        serde_json::Value::String(s) => s.clone(),
        serde_json::Value::Null => String::new(),
        other => other.to_string(),
    }
}

// --- Native histogram bucket math (mirrors the Ruby SparseBuckets codec) ---

/// When the schema drops by one, buckets (2k-1, 2k) merge into bucket k:
/// ceil(i/2), which must hold for indices <= 0 too.
fn merge_index(index: i32) -> i32 {
    (index + 1).div_euclid(2)
}

/// Downscale a schema => (index => count) map to the coarsest schema present,
/// merging into a single sorted bucket map. Returns (target schema, buckets).
fn downscale(by_schema: &BTreeMap<i32, BTreeMap<i32, i64>>) -> (i32, BTreeMap<i32, i64>) {
    let target = by_schema.keys().copied().min().unwrap_or(0);
    let mut merged: BTreeMap<i32, i64> = BTreeMap::new();

    for (&schema, buckets) in by_schema {
        for (&index, &count) in buckets {
            let mut idx = index;
            for _ in 0..(schema - target) {
                idx = merge_index(idx);
            }
            *merged.entry(idx).or_insert(0) += count;
        }
    }

    (target, merged)
}

/// Encode a sorted bucket map as spans (contiguous index runs) and
/// delta-encoded counts, per the native histogram spec.
fn encode_spans(buckets: &BTreeMap<i32, i64>) -> (Vec<(i32, u32)>, Vec<i64>) {
    let mut spans = Vec::new();
    let mut deltas = Vec::new();

    let indices: Vec<i32> = buckets.keys().copied().collect();
    let mut previous_count = 0i64;
    let mut previous_span_end = 0i32;
    let mut i = 0;

    while i < indices.len() {
        let start = indices[i];
        let mut length = 1usize;
        while i + length < indices.len() && indices[i + length] == start + length as i32 {
            length += 1;
        }

        spans.push((start - previous_span_end, length as u32));
        previous_span_end = start + length as i32;

        for j in 0..length {
            let count = buckets[&indices[i + j]];
            deltas.push(count - previous_count);
            previous_count = count;
        }

        i += length;
    }

    (spans, deltas)
}

// --- protobuf message construction ---

fn simple_family(name: &str, type_: u64, metrics: &[SimpleMetric], value_field: u32) -> Vec<u8> {
    let mut buf = Vec::new();
    wire::string_field(&mut buf, 1, name);
    wire::string_field(&mut buf, 2, "Multiprocess metric");
    wire::enum_field(&mut buf, 3, type_);

    for metric in metrics {
        let mut m = Vec::new();
        for (key, value) in &metric.labels {
            wire::message_field(&mut m, 1, &label_pair(key, value));
        }
        // Counter and Gauge messages both carry a single double `value = 1`.
        let mut v = Vec::new();
        wire::double_field(&mut v, 1, metric.value);
        wire::message_field(&mut m, value_field, &v);

        wire::message_field(&mut buf, 4, &m);
    }

    buf
}

fn histogram_family(name: &str, histograms: &BTreeMap<String, NativeHistogram>, zero_threshold: f64) -> Vec<u8> {
    let mut buf = Vec::new();
    wire::string_field(&mut buf, 1, name);
    wire::string_field(&mut buf, 2, "Multiprocess metric");
    wire::enum_field(&mut buf, 3, TYPE_HISTOGRAM);

    for hist in histograms.values() {
        let mut m = Vec::new();
        for (key, value) in &hist.labels {
            wire::message_field(&mut m, 1, &label_pair(key, value));
        }
        wire::message_field(&mut m, 7, &histogram_message(hist, zero_threshold));

        wire::message_field(&mut buf, 4, &m);
    }

    buf
}

fn histogram_message(hist: &NativeHistogram, zero_threshold: f64) -> Vec<u8> {
    let (positive_schema, positive) = downscale(&hist.positive);
    let (negative_schema, negative) = downscale(&hist.negative);

    // Both sides must share a schema; take the coarsest of the two.
    let schema = match (hist.positive.is_empty(), hist.negative.is_empty()) {
        (false, false) => positive_schema.min(negative_schema),
        (false, true) => positive_schema,
        (true, false) => negative_schema,
        (true, true) => 0,
    };
    let positive = redownscale(positive, positive_schema, schema);
    let negative = redownscale(negative, negative_schema, schema);

    let (positive_spans, positive_deltas) = encode_spans(&positive);
    let (negative_spans, negative_deltas) = encode_spans(&negative);

    let mut buf = Vec::new();
    wire::uint64_field(&mut buf, 1, hist.sample_count);
    wire::double_field(&mut buf, 2, hist.sample_sum);
    wire::sint32_field(&mut buf, 5, schema);
    wire::double_field(&mut buf, 6, zero_threshold);
    wire::uint64_field(&mut buf, 7, hist.zero_count);

    for (offset, length) in &negative_spans {
        wire::message_field(&mut buf, 9, &bucket_span(*offset, *length));
    }
    for delta in &negative_deltas {
        wire::sint64_field(&mut buf, 10, *delta);
    }
    for (offset, length) in &positive_spans {
        wire::message_field(&mut buf, 12, &bucket_span(*offset, *length));
    }
    for delta in &positive_deltas {
        wire::sint64_field(&mut buf, 13, *delta);
    }

    buf
}

/// Downscale an already-merged bucket map by a further (from - to) steps.
fn redownscale(buckets: BTreeMap<i32, i64>, from: i32, to: i32) -> BTreeMap<i32, i64> {
    if from <= to {
        return buckets;
    }

    let mut merged: BTreeMap<i32, i64> = BTreeMap::new();
    for (index, count) in buckets {
        let mut idx = index;
        for _ in 0..(from - to) {
            idx = merge_index(idx);
        }
        *merged.entry(idx).or_insert(0) += count;
    }
    merged
}

fn bucket_span(offset: i32, length: u32) -> Vec<u8> {
    let mut buf = Vec::new();
    wire::sint32_field(&mut buf, 1, offset);
    wire::uint32_field(&mut buf, 2, length as u64);
    buf
}

fn label_pair(name: &str, value: &str) -> Vec<u8> {
    let mut buf = Vec::new();
    wire::string_field(&mut buf, 1, name);
    wire::string_field(&mut buf, 2, value);
    buf
}

fn write_delimited(out: &mut Vec<u8>, message: &[u8]) {
    wire::varint(out, message.len() as u64);
    out.extend_from_slice(message);
}

/// Minimal protobuf wire encoder. Follows proto3 semantics: zero-valued
/// scalars are omitted (the reader's default equals the zero value, so this is
/// lossless), while every repeated element and sub-message is always written.
mod wire {
    fn tag(buf: &mut Vec<u8>, field: u32, wire_type: u32) {
        varint(buf, ((field << 3) | wire_type) as u64);
    }

    pub fn varint(buf: &mut Vec<u8>, mut value: u64) {
        while value >= 0x80 {
            buf.push((value as u8 & 0x7F) | 0x80);
            value >>= 7;
        }
        buf.push(value as u8);
    }

    fn zigzag32(value: i32) -> u64 {
        ((value << 1) ^ (value >> 31)) as u32 as u64
    }

    fn zigzag64(value: i64) -> u64 {
        ((value << 1) ^ (value >> 63)) as u64
    }

    pub fn string_field(buf: &mut Vec<u8>, field: u32, value: &str) {
        if value.is_empty() {
            return;
        }
        tag(buf, field, 2);
        varint(buf, value.len() as u64);
        buf.extend_from_slice(value.as_bytes());
    }

    pub fn message_field(buf: &mut Vec<u8>, field: u32, message: &[u8]) {
        tag(buf, field, 2);
        varint(buf, message.len() as u64);
        buf.extend_from_slice(message);
    }

    pub fn double_field(buf: &mut Vec<u8>, field: u32, value: f64) {
        if value == 0.0 {
            return;
        }
        tag(buf, field, 1);
        buf.extend_from_slice(&value.to_le_bytes());
    }

    pub fn uint64_field(buf: &mut Vec<u8>, field: u32, value: u64) {
        if value == 0 {
            return;
        }
        tag(buf, field, 0);
        varint(buf, value);
    }

    pub fn uint32_field(buf: &mut Vec<u8>, field: u32, value: u64) {
        if value == 0 {
            return;
        }
        tag(buf, field, 0);
        varint(buf, value);
    }

    pub fn enum_field(buf: &mut Vec<u8>, field: u32, value: u64) {
        if value == 0 {
            return;
        }
        tag(buf, field, 0);
        varint(buf, value);
    }

    pub fn sint32_field(buf: &mut Vec<u8>, field: u32, value: i32) {
        if value == 0 {
            return;
        }
        tag(buf, field, 0);
        varint(buf, zigzag32(value));
    }

    pub fn sint64_field(buf: &mut Vec<u8>, field: u32, value: i64) {
        // Repeated element: always written, even when zero.
        tag(buf, field, 0);
        varint(buf, zigzag64(value));
    }
}

#[cfg(test)]
mod test {
    use super::*;

    #[test]
    fn merge_index_matches_ceil_half() {
        // ceil(i/2), valid for indices <= 0 too
        assert_eq!(merge_index(4), 2);
        assert_eq!(merge_index(3), 2);
        assert_eq!(merge_index(1), 1);
        assert_eq!(merge_index(0), 0);
        assert_eq!(merge_index(-1), 0);
        assert_eq!(merge_index(-2), -1);
        assert_eq!(merge_index(-3), -1);
    }

    #[test]
    fn parse_nh_reads_schema_sign_index() {
        assert!(matches!(parse_nh("s3p-21"), Some((3, Sign::Positive, -21))));
        assert!(matches!(parse_nh("s-1n4"), Some((-1, Sign::Negative, 4))));
        assert!(matches!(parse_nh("s3z"), Some((3, Sign::Zero, 0))));
        assert!(parse_nh("garbage").is_none());
    }

    #[test]
    fn encode_spans_matches_spec_example() {
        // Two runs: index 0 (count 2), then indices 4,5 (counts 1,3).
        let mut buckets = BTreeMap::new();
        buckets.insert(0, 2);
        buckets.insert(4, 1);
        buckets.insert(5, 3);

        let (spans, deltas) = encode_spans(&buckets);

        // First span at absolute offset 0 length 1; second span gaps by
        // 4 - (0 + 1) = 3, length 2.
        assert_eq!(spans, vec![(0, 1), (3, 2)]);
        // Deltas relative to previous count, carried across spans: 2, -1, +2.
        assert_eq!(deltas, vec![2, -1, 2]);
    }

    #[test]
    fn downscale_merges_adjacent_pairs() {
        let mut by_schema = BTreeMap::new();
        let mut fine = BTreeMap::new();
        fine.insert(1, 5); // -> merge_index(1) = 1
        fine.insert(2, 7); // -> merge_index(2) = 1
        fine.insert(3, 2); // -> merge_index(3) = 2
        by_schema.insert(3, fine);

        // Also a bucket already at the coarse schema.
        let mut coarse = BTreeMap::new();
        coarse.insert(1, 4);
        by_schema.insert(2, coarse);

        let (target, merged) = downscale(&by_schema);

        assert_eq!(target, 2);
        assert_eq!(merged.get(&1), Some(&16)); // 5 + 7 + 4
        assert_eq!(merged.get(&2), Some(&2));
    }

    #[test]
    fn varint_round_trips_multibyte() {
        let mut buf = Vec::new();
        wire::varint(&mut buf, 300);
        assert_eq!(buf, vec![0xAC, 0x02]);
    }
}
