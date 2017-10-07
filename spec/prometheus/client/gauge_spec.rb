# encoding: UTF-8

require 'prometheus/client/gauge'
require 'examples/metric_example'

describe Prometheus::Client::Gauge do
  let(:gauge) { Prometheus::Client::Gauge.new(:foo, 'foo description', test: nil) }

  it_behaves_like Prometheus::Client::Metric do
    let(:type) { Fixnum }
  end

  describe '#set' do
    it 'sets a metric value' do
      expect do
        gauge.set({}, 42)
      end.to change { gauge.get }.from(0).to(42)
    end

    it 'sets a metric value for a given label set' do
      expect do
        expect do
          gauge.set({ test: 'value' }, 42)
        end.to change { gauge.get(test: 'value') }.from(0).to(42)
      end.to_not change { gauge.get }
    end
  end
end
