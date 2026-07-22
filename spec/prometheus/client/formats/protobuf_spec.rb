require 'spec_helper'
require 'prometheus/client'
require 'prometheus/client/formats/protobuf'
require 'prometheus/client/formats/metrics_pb' # decoder for assertions
require 'prometheus/client/formats/text'
require 'prometheus/client/histogram'
require 'prometheus/client/counter'
require 'prometheus/client/gauge'
require 'prometheus/client/mmaped_value'

describe Prometheus::Client::Formats::Protobuf, :temp_metrics_dir do
  before do
    allow(Prometheus::Client.configuration).to receive_messages(
      multiprocess_files_dir: temp_metrics_dir,
      enable_native_histograms: true,
      pid_provider: -> { worker }
    )
    Prometheus::Client::MmapedValue.reset_and_reinitialize
  end

  let(:worker) { 'worker_0' }

  def decode_families(data)
    families = []
    pos = 0

    while pos < data.bytesize
      length = 0
      shift = 0
      loop do
        byte = data.getbyte(pos)
        pos += 1
        length |= (byte & 0x7F) << shift
        break if (byte & 0x80).zero?

        shift += 7
      end

      families << Io::Prometheus::Client::MetricFamily.decode(data.byteslice(pos, length))
      pos += length
    end

    families
  end

  def observe_in_worker(worker_id, histogram, labels, values)
    # Simulate another process by switching the pid provider and forcing all
    # values to reopen their files
    original = worker
    switch_worker(worker_id)
    values.each {|value| histogram.observe(labels, value) }
  ensure
    switch_worker(original)
  end

  def switch_worker(worker_id)
    allow(Prometheus::Client.configuration).to receive(:pid_provider).and_return(-> { worker_id })
    allow(Process).to receive(:pid).and_return(worker_id.hash.abs % 100_000)
    Prometheus::Client::MmapedValue.reset_and_reinitialize
  end

  it 'marshals a native histogram with correct count, sum, and sparse buckets' do
    histogram = Prometheus::Client::Histogram.new(:request_duration_seconds, 'request duration')
    histogram.observe({ code: '200' }, 0.5)
    histogram.observe({ code: '200' }, 0.5)
    histogram.observe({ code: '200' }, 2.0)
    histogram.observe({ code: '200' }, 0.0)

    families = decode_families(described_class.marshal_multiprocess(temp_metrics_dir))
    family = families.find {|f| f.name == 'request_duration_seconds' }

    expect(family.type).to eq(:HISTOGRAM)
    expect(family.metric.size).to eq(1)

    metric = family.metric.first
    expect(metric.label.map {|l| [l.name, l.value] }).to eq([%w[code 200]])

    data = metric.histogram
    expect(data.sample_count).to eq(4)
    expect(data.sample_sum).to eq(3.0)
    expect(data.schema).to eq(3)
    expect(data.zero_count).to eq(1)

    # 0.5 = 2^-1 is the upper bound of bucket -8 at schema 3; 2.0 of bucket 8
    buckets = expand(data.positive_span, data.positive_delta)
    expect(buckets).to eq(-8 => 2, 8 => 1)
    expect(data.negative_span).to be_empty
  end

  it 'sums native histogram buckets across worker processes' do
    histogram = Prometheus::Client::Histogram.new(:cross_process_seconds, 'cross process')
    histogram.observe({ code: '200' }, 0.5)
    observe_in_worker('worker_1', histogram, { code: '200' }, [0.5, 2.0])

    families = decode_families(described_class.marshal_multiprocess(temp_metrics_dir))
    data = families.find {|f| f.name == 'cross_process_seconds' }.metric.first.histogram

    expect(data.sample_count).to eq(3)
    expect(data.sample_sum).to eq(3.0)
    expect(expand(data.positive_span, data.positive_delta)).to eq(-8 => 2, 8 => 1)
  end

  it 'includes counters and gauges in the same exposition' do
    counter = Prometheus::Client::Counter.new(:requests_total, 'requests')
    counter.increment({ code: '200' }, 3)

    gauge = Prometheus::Client::Gauge.new(:queue_size, 'queue size', {}, :livesum)
    gauge.set({}, 42)

    families = decode_families(described_class.marshal_multiprocess(temp_metrics_dir))

    counter_family = families.find {|f| f.name == 'requests_total' }
    expect(counter_family.type).to eq(:COUNTER)
    expect(counter_family.metric.first.counter.value).to eq(3.0)

    gauge_family = families.find {|f| f.name == 'queue_size' }
    expect(gauge_family.type).to eq(:GAUGE)
    expect(gauge_family.metric.first.gauge.value).to eq(42.0)
  end

  it 'excludes native histogram files from the text format' do
    histogram = Prometheus::Client::Histogram.new(:native_only_seconds, 'native')
    histogram.observe({}, 1.0)

    counter = Prometheus::Client::Counter.new(:visible_total, 'visible')
    counter.increment({}, 1)

    text = Prometheus::Client::Formats::Text.marshal_multiprocess(temp_metrics_dir)

    expect(text).to include('visible_total')
    expect(text).not_to include('native_only_seconds')
  end

  def expand(spans, deltas)
    buckets = {}
    index = 0
    count = 0
    delta_index = 0

    spans.each do |span|
      index += span.offset
      span.length.times do
        count += deltas[delta_index]
        buckets[index] = count
        delta_index += 1
        index += 1
      end
    end

    buckets
  end
end
