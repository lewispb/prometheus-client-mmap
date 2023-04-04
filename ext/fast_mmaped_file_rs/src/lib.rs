use magnus::exception::*;
use magnus::prelude::*;
use magnus::value::{Lazy, LazyId};
use magnus::{define_class, exception, Ruby};
use std::mem::size_of;

const MAP_SHARED: i64 = libc::MAP_SHARED as i64;
const HEADER_SIZE: usize = 2 * size_of::<u32>();

static SYM_GAUGE: LazyId = LazyId::new("gauge");
static SYM_MIN: LazyId = LazyId::new("min");
static SYM_MAX: LazyId = LazyId::new("max");
static SYM_LIVESUM: LazyId = LazyId::new("livesum");
static SYM_PID: LazyId = LazyId::new("pid");
static SYM_SAMPLES: LazyId = LazyId::new("samples");

static PROM_EPARSING_ERROR: Lazy<ExceptionClass> = Lazy::new(|_| {
    let prom_err = define_class(
        "PrometheusParsingError",
        exception::runtime_error().as_r_class(),
    )
    .expect("failed to create class `PrometheusParsingError`");
    ExceptionClass::from_value(prom_err.as_value())
        .expect("failed to create exception class from `PrometheusParsingError`")
});

#[magnus::init]
fn init(ruby: &Ruby) -> magnus::error::Result<()> {
    // Initialize the static symbols
    LazyId::force(&SYM_GAUGE, ruby);
    LazyId::force(&SYM_MIN, ruby);
    LazyId::force(&SYM_MAX, ruby);
    LazyId::force(&SYM_LIVESUM, ruby);
    LazyId::force(&SYM_PID, ruby);
    LazyId::force(&SYM_SAMPLES, ruby);

    // Initialize `PrometheusParsingError` class.
    Lazy::force(&PROM_EPARSING_ERROR, ruby);

    Ok(())
}
