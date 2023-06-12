use smallvec::SmallVec;
use std::str;

/// String slices pointing to the fields of a borrowed `Entry`'s JSON data.
#[derive(PartialEq, Eq, Debug)]
pub struct MetricText<'a> {
    pub family_name: &'a str,
    pub metric_name: &'a str,
    pub labels: SmallVec<[&'a str; 4]>,
    pub values: SmallVec<[&'a str; 4]>,
}

#[derive(PartialEq, Eq, Debug)]
struct MetricNames<'a> {
    label_json: &'a str,
    family_name: &'a str,
    metric_name: &'a str,
}

#[derive(PartialEq, Eq, Debug)]
struct MetricLabelVals<'a> {
    labels: SmallVec<[&'a str; 4]>,
    values: SmallVec<[&'a str; 4]>,
}

/// Parse Prometheus metric data stored in the following format:
///
/// ["metric","name",["label_a","label_b"],["value_a","value_b"]]
///
/// There will be 1-8 trailing spaces to ensure at least a one-byte
/// gap between the json and value, and to pad to an 8-byte alignment.
/// We strip the surrounding double quotes from all items. Values may
/// or may not have surrounding double quotes, depending on their type.
pub fn parse_metrics(json: &str) -> Option<MetricText> {
    // It would be preferable to use `serde_json` here, but the values
    // may be strings, numbers, or null, and so don't parse easily to a
    // defined struct. Using `serde_json::Value` is an option, but since
    // we're just copying the literal values into a buffer this will be
    // inefficient and verbose.

    // Trim trailing spaces from string before processing. We use
    // `trim_end_matches()` instead of `trim_end()` because we know the
    // trailing bytes are always ASCII 0x20 bytes. `trim_end()` will also
    // check for unicode spaces and consume a few more CPU cycles.
    let trimmed = json.trim_end_matches(' ');

    let names = parse_names(trimmed)?;
    let label_json = names.label_json;

    let label_vals = parse_label_values(label_json)?;

    Some(MetricText {
        family_name: names.family_name,
        metric_name: names.metric_name,
        labels: label_vals.labels,
        values: label_vals.values,
    })
}

fn parse_names(json: &str) -> Option<MetricNames> {
    // Starting with: ["family_name","metric_name",[...
    if !json.starts_with("[\"") {
        return None;
    }

    // Captured: "family_name","metric_name",
    //            ^^^^^^^^^^^
    let (family_name, remainder) = scan_str(json.get(1..)?)?;

    //  Validate comma separated names
    // ["family_name","metric_name",[...
    //               ^
    if !remainder.starts_with("\",") {
        return None;
    }

    // Now: "metric_name",[...
    let remainder = remainder.get(2..)?;

    // Captured: "family_name","metric_name",
    //                          ^^^^^^^^^^^
    let (metric_name, remainder) = scan_str(remainder)?;

    //  Validate comma separated names
    // ["family_name","metric_name",[...
    //                            ^^
    if !remainder.starts_with("\",") {
        return None;
    }

    // Save the rest of the slice to parse for labels later.
    // Now: [...
    let label_json = remainder.get(2..)?;

    Some(MetricNames {
        label_json,
        family_name,
        metric_name,
    })
}

fn parse_label_values(json: &str) -> Option<MetricLabelVals> {
    // Starting with: ["label_a","label_b"],["value_a", "value_b"]]
    if !json.starts_with('[') {
        return None;
    }

    // Now: "label_a","label_b"],["value_a", "value_b"]]
    let mut remainder = json.get(1..)?;

    // Validate we either have the start of a label string or an
    // empty array, e.g. `["` or `[]`.
    if !matches!(json.as_bytes().get(1)?, b'"' | b']') {
        return None;
    }

    let mut labels = SmallVec::new();

    // Split on commas into:
    // "label_a","label_b"
    // ^^^one^^^ ^^^two^^^
    loop {
        let Some((label, label_rem)) = scan_str(remainder) else {
            // No further keys.
            break;
        };
        labels.push(label);

        // Advance past trailing quote.
        remainder = label_rem.get(1..)?;
        match remainder.as_bytes().first() {
            Some(b']') => break, // No further labels.
            Some(b',') => {}     // More labels expected.
            _ => return None,    // Invalid.
        };

        // Advance past comma.
        remainder = remainder.get(1..)?;
    }

    if !remainder.starts_with("],[") {
        return None;
    }
    // Now: "value_a", "value_b"]]
    remainder = remainder.get(3..)?;

    // Validate we don't have extra brackets.
    if remainder.starts_with('[') {
        return None;
    }

    let mut values = SmallVec::new();
    // Split on commas into:
    // "value_a","value_b"
    // ^^^one^^^ ^^^two^^^
    loop {
        if remainder.starts_with('"') {
            let (value, value_rem) = scan_str(remainder)?;
            values.push(value);

            // Advance past trailing quote.
            remainder = value_rem.get(1..)?;
        } else {
            // An unquoted value, such as `true` or `404`.
            let i = remainder.find(|c| c == ',' || c == ']')?;
            let value = &remainder[..i];

            match (value.is_empty(), is_valid_json_literal(value)) {
                (true, _) => {}                      // Empty string, do nothing.
                (false, true) => values.push(value), // Valid literal.
                (false, false) => return None,       // Invalid literal, fail.
            }

            remainder = &remainder[i..];
        }

        match remainder.as_bytes().first() {
            Some(b']') => break, // End of values.
            Some(b',') => {}     // More values expected.
            _ => return None,    // Invalid.
        };

        // Advance past comma.
        remainder = remainder.get(1..)?;
    }

    if values.len() != labels.len() {
        return None;
    }

    // Now: ]]
    if remainder != "]]" {
        return None;
    }

    Some(MetricLabelVals { labels, values })
}

// Read a JSON-encoded str that includes starting and ending double quotes.
// Returns the validated str with the double quotes trimmed and the remainder
// of the input str.
fn scan_str(json: &str) -> Option<(&str, &str)> {
    let mut escaping = false;

    if !json.starts_with('"') {
        return None;
    }

    // Trim leading double quote.
    let json = json.get(1..)?;

    for (i, &c) in json.as_bytes().iter().enumerate() {
        if c == b'\\' {
            escaping = true;
            continue;
        }

        if c == b'"' && !escaping {
            return Some((json.get(..i)?, json.get(i..)?));
        }

        escaping = false;
    }

    None
}

// Confirm an unquoted JSON literal is a boolean, null, or has a passing
// resemblance to a number. We do not confirm numeric formatting, only
// that all characters are valid. See https://www.json.org/json-en.html
// for details.
fn is_valid_json_literal(s: &str) -> bool {
    match s {
        "true" | "false" | "null" => true,
        _ => s.chars().all(|c| {
            c.is_ascii_digit() || c == '.' || c == '+' || c == '-' || c == 'e' || c == 'E'
        }),
    }
}

#[cfg(test)]
mod test {
    use smallvec::smallvec;

    use super::*;

    struct TestCase {
        name: &'static str,
        input: &'static str,
        expected: Option<MetricText<'static>>,
    }

    #[test]
    fn valid_json() {
        let tc = vec![
            TestCase {
                name: "basic",
                input: r#"["metric","name",["label_a","label_b"],["value_a","value_b"]]"#,
                expected: Some(MetricText {
                    family_name: "metric",
                    metric_name: "name",
                    labels: smallvec!["label_a", "label_b"],
                    values: smallvec!["value_a", "value_b"],
                }),
            },
            TestCase {
                name: "many labels",
                input: r#"["metric","name",["label_a","label_b","label_c","label_d","label_e"],["value_a","value_b","value_c","value_d","value_e"]]"#,

                expected: Some(MetricText {
                    family_name: "metric",
                    metric_name: "name",
                    labels: smallvec!["label_a", "label_b", "label_c", "label_d", "label_e"],
                    values: smallvec!["value_a", "value_b", "value_c", "value_d", "value_e"],
                }),
            },
            TestCase {
                name: "numeric value",
                input: r#"["metric","name",["label_a","label_b"],["value_a",403]]"#,
                expected: Some(MetricText {
                    family_name: "metric",
                    metric_name: "name",
                    labels: smallvec!["label_a", "label_b"],
                    values: smallvec!["value_a", "403"],
                }),
            },
            TestCase {
                name: "scientific notation literal",
                input: r#"["metric","name",["label_a"],[-2.0e-5]]"#,
                expected: Some(MetricText {
                    family_name: "metric",
                    metric_name: "name",
                    labels: smallvec!["label_a"],
                    values: smallvec!["-2.0e-5"],
                }),
            },
            TestCase {
                name: "null value",
                input: r#"["metric","name",["label_a","label_b"],[null,"value_b"]]"#,
                expected: Some(MetricText {
                    family_name: "metric",
                    metric_name: "name",
                    labels: smallvec!["label_a", "label_b"],
                    values: smallvec!["null", "value_b"],
                }),
            },
            TestCase {
                name: "no labels",
                input: r#"["metric","name",[],[]]"#,
                expected: Some(MetricText {
                    family_name: "metric",
                    metric_name: "name",
                    labels: smallvec![],
                    values: smallvec![],
                }),
            },
            TestCase {
                name: "comma in items",
                input: r#"["met,ric","na,me",["label,_a","label_b"],["value,_a","value_b"]]"#,
                expected: Some(MetricText {
                    family_name: "met,ric",
                    metric_name: "na,me",
                    labels: smallvec!["label,_a", "label_b"],
                    values: smallvec!["value,_a", "value_b"],
                }),
            },
            TestCase {
                name: "bracket in value",
                input: r#"["met[r]ic","na[m]e",["label[_]a","label_b"],["value_a","val[ue]_b"]]"#,
                expected: Some(MetricText {
                    family_name: "met[r]ic",
                    metric_name: "na[m]e",
                    labels: smallvec!["label[_]a", "label_b"],
                    values: smallvec!["value_a", "val[ue]_b"],
                }),
            },
            TestCase {
                name: "escaped quotes",
                input: r#"["met\"ric","na\"me",["label\"_a","label_b"],["value\"_a","value_b"]]"#,
                expected: Some(MetricText {
                    family_name: r#"met\"ric"#,
                    metric_name: r#"na\"me"#,
                    labels: smallvec![r#"label\"_a"#, "label_b"],
                    values: smallvec![r#"value\"_a"#, "value_b"],
                }),
            },
        ];

        for case in tc {
            assert_eq!(
                parse_metrics(case.input),
                case.expected,
                "test case: {}",
                case.name,
            );
        }
    }

    #[test]
    fn invalid_json() {
        let tc = vec![
            TestCase {
                name: "not json",
                input: "hello, world",
                expected: None,
            },
            TestCase {
                name: "no names",
                input: r#"[["label_a","label_b"],["value_a","value_b"]]"#,
                expected: None,
            },
            TestCase {
                name: "too many names",
                input: r#"["metric","name","unexpected_name",["label_a","label_b"],["value_a","value_b"]]"#,
                expected: None,
            },
            TestCase {
                name: "too many labels",
                input: r#"["metric","name","unexpected_name",["label_a","label_b","label_c"],["value_a","value_b"]]"#,
                expected: None,
            },
            TestCase {
                name: "too many values",
                input: r#"["metric","name",["label_a","label_b"],["value_a","value_b",null]]"#,
                expected: None,
            },
            TestCase {
                name: "no values",
                input: r#"["metric","name",["label_a","label_b"]"#,
                expected: None,
            },
            TestCase {
                name: "no arrays",
                input: r#"["metric","name","label_a","value_a"]"#,
                expected: None,
            },
            TestCase {
                name: "too many leading brackets",
                input: r#"[["metric","name",["label_a","label_b"],["value_a","value_b"]]"#,
                expected: None,
            },
            TestCase {
                name: "too many trailing brackets",
                input: r#"["metric","name",["label_a","label_b"],["value_a","value_b"]]]"#,
                expected: None,
            },
            TestCase {
                name: "too many leading label brackets",
                input: r#"["metric","name",[["label_a","label_b"],["value_a","value_b"]]"#,
                expected: None,
            },
            TestCase {
                name: "too many trailing label brackets",
                input: r#"["metric","name",["label_a","label_b"]],["value_a","value_b"]]"#,
                expected: None,
            },
            TestCase {
                name: "too many leading value brackets",
                input: r#"["metric","name",["label_a","label_b"],[["value_a","value_b"]]"#,
                expected: None,
            },
            TestCase {
                name: "misplaced bracket",
                input: r#"["metric","name",["label_a","label_b"],]["value_a","value_b"]]"#,
                expected: None,
            },
            TestCase {
                name: "comma in numeric value",
                input: r#"["metric","name",["label_a","label_b"],[400,0,"value_b"]]"#,
                expected: None,
            },
            TestCase {
                name: "non-e letter in numeric value",
                input: r#"["metric","name",["label_a","label_b"],[400x0,"value_b"]]"#,
                expected: None,
            },
        ];

        for case in tc {
            assert_eq!(
                case.expected,
                parse_metrics(case.input),
                "test case: {}",
                case.name,
            );
        }
    }
}
