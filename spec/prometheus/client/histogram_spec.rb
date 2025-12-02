# encoding: UTF-8
require 'prometheus/client'
require 'prometheus/client/histogram'
require 'examples/metric_example'

describe Prometheus::Client::Histogram do
  before do
    allow(Prometheus::Client.configuration).to receive(:multiprocess_files_dir).and_return('tmp/')
  end

  let(:histogram) do
    described_class.new(:bar, 'bar description', {}, [2.5, 5, 10])
  end

  it_behaves_like Prometheus::Client::Metric do
    let(:type) { Hash }
  end

  describe '#initialization' do
    it 'raise error for unsorted buckets' do
      expect do
        described_class.new(:bar, 'bar description', {}, [5, 2.5, 10])
      end.to raise_error ArgumentError
    end

    it 'raise error for accidentally missing out an argument' do
      expect do
        described_class.new(:bar, 'bar description', [5, 2.5, 10])
      end.to raise_error Prometheus::Client::LabelSetValidator::InvalidLabelSetError
    end
  end

  describe '#observe' do
    def with_value_class(value_class)
      original_value_class = Prometheus::Client.configuration.value_class
      Prometheus::Client.configuration.value_class = value_class
      yield
    ensure
      Prometheus::Client.configuration.value_class = original_value_class
    end

    def with_recording_value_class
      recording_value_class = Class.new do
        class << self
          attr_accessor :increments
        end

        self.increments = []

        def self.reset!
          self.increments = []
        end

        def initialize(_type, _metric_name, _name, labels, *_args)
          @labels = labels
          @value = 0
        end

        def increment(by = 1)
          @value += by
          self.class.increments << @labels[:le] if @labels.key?(:le)
          @value
        end

        def set(value)
          @value = value
        end

        def get
          @value
        end
      end

      with_value_class(recording_value_class) do
        recording_value_class.reset!
        yield(recording_value_class)
      ensure
        recording_value_class.reset!
      end
    end

    it 'records the given value' do
      expect do
        histogram.observe({}, 5)
      end.to change { histogram.get }
    end

    it 'produces cumulative buckets for representative values' do
      with_value_class(Prometheus::Client::SimpleValue) do
        cases = [
          { value: 0.1, expected: { 0.5 => 1, 1 => 1, 2.5 => 1 } },
          { value: 0.6, expected: { 0.5 => 0, 1 => 1, 2.5 => 1 } },
          { value: 1.5, expected: { 0.5 => 0, 1 => 0, 2.5 => 1 } },
          { value: 5.0, expected: { 0.5 => 0, 1 => 0, 2.5 => 0 } },
        ]

        cases.each do |tc|
          h = described_class.new(:bar, 'bar description', {}, [0.5, 1, 2.5])
          h.observe({}, tc[:value])
          expect(h.get({})).to eq(tc[:expected])
        end
      end
    end

    it 'maintains monotonic buckets around bucket boundaries' do
      with_value_class(Prometheus::Client::SimpleValue) do
        h = described_class.new(:bar, 'bar description', {}, [0.5, 1, 2.5])
        [0.5, 1.0, 2.5].each do |edge|
          h.observe({}, edge - 0.001)
          h.observe({}, edge)
          h.observe({}, edge + 0.001)
        end

        values = h.get({}).values
        expect(values).to eq(values.sort), "non-monotonic buckets: #{values.inspect}"
      end
    end

    it 'updates buckets from highest to lowest to preserve cumulative shape during concurrent reads' do
      with_recording_value_class do |recording_value_class|
        histogram = described_class.new(:bar, 'bar description', {}, [0.5, 1, 2.5])

        histogram.observe({}, 0.4)

        expect(recording_value_class.increments).to eq(['+Inf', '2.5', '1', '0.5'])
      end
    end

    it 'stops updating once the value exceeds the next lower bucket' do
      with_recording_value_class do |recording_value_class|
        histogram = described_class.new(:bar, 'bar description', {}, [0.5, 1, 2.5])

        histogram.observe({}, 0.6)

        expect(recording_value_class.increments).to eq(['+Inf', '2.5', '1'])
      end
    end

    xit 'raise error for le labels' do
      expect do
        histogram.observe({ le: 1 }, 5)
      end.to raise_error ArgumentError
    end
  end

  describe '#get' do
    before do
      histogram.observe({ foo: 'bar' }, 3)
      histogram.observe({ foo: 'bar' }, 5.2)
      histogram.observe({ foo: 'bar' }, 13)
      histogram.observe({ foo: 'bar' }, 4)
    end

    xit 'returns a set of buckets values' do
      expect(histogram.get(foo: 'bar')).to eql(2.5 => 0, 5 => 2, 10 => 3)
    end

    xit 'returns a value which responds to #sum and #total' do
      value = histogram.get(foo: 'bar')

      expect(value.sum).to eql(25.2)
      expect(value.total).to eql(4)
      expect(value.total_inf).to eql(4)
    end

    xit 'uses zero as default value' do
      expect(histogram.get({})).to eql(2.5 => 0, 5 => 0, 10 => 0)
    end
  end

  xdescribe '#values' do
    it 'returns a hash of all recorded summaries' do
      histogram.observe({ status: 'bar' }, 3)
      histogram.observe({ status: 'foo' }, 6)

      expect(histogram.values).to eql(
                                    { status: 'bar' } => { 2.5 => 0, 5 => 1, 10 => 1 },
                                    { status: 'foo' } => { 2.5 => 0, 5 => 0, 10 => 1 },
                                  )
    end
  end
end
