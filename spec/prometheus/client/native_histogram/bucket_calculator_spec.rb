require 'spec_helper'
require 'prometheus/client/native_histogram/bucket_calculator'

describe Prometheus::Client::NativeHistogram::BucketCalculator do
  describe '.merge_index' do
    it 'maps every index with ceil(i/2), including indices <= 0' do
      expect(described_class.merge_index(4)).to eq(2)
      expect(described_class.merge_index(3)).to eq(2)
      expect(described_class.merge_index(2)).to eq(1)
      expect(described_class.merge_index(1)).to eq(1)
      expect(described_class.merge_index(0)).to eq(0)
      expect(described_class.merge_index(-1)).to eq(0)
      expect(described_class.merge_index(-2)).to eq(-1)
      expect(described_class.merge_index(-3)).to eq(-1)
    end
  end

  describe '#bucket_index' do
    let(:calculator) { described_class.new(3) }

    it 'rejects schemas outside -4..8' do
      expect { described_class.new(9) }.to raise_error(ArgumentError)
      expect { described_class.new(-5) }.to raise_error(ArgumentError)
    end

    it 'returns nil for zero and NaN' do
      expect(calculator.bucket_index(0.0)).to be_nil
      expect(calculator.bucket_index(Float::NAN)).to be_nil
    end

    it 'places values in the bucket whose upper bound they do not exceed' do
      # Schema 3: base = 2^(1/8), bucket i covers (base^(i-1), base^i]
      sign, index = calculator.bucket_index(1.0)
      expect(sign).to eq(:positive)
      expect(index).to eq(0)

      base = 2**(1.0 / 8)
      sign, index = calculator.bucket_index(0.005)
      expect(sign).to eq(:positive)
      expect(base**index).to be >= 0.005
      expect(base**(index - 1)).to be < 0.005
    end

    it 'places exact powers of two in the bucket they are the upper bound of' do
      expect(described_class.new(2).bucket_index(2.0)).to eq([:positive, 4])
      expect(described_class.new(3).bucket_index(0.25)).to eq([:positive, -16])
      expect(described_class.new(0).bucket_index(2.0)).to eq([:positive, 1])
      expect(described_class.new(-1).bucket_index(4.0)).to eq([:positive, 1])
    end

    it 'mirrors negative values into negative buckets' do
      expect(calculator.bucket_index(-1.0)).to eq([:negative, 0])
    end

    it 'places infinities in the overflow bucket above Float::MAX' do
      _, max_index = calculator.bucket_index(Float::MAX)

      expect(calculator.bucket_index(Float::INFINITY)).to eq([:positive, max_index + 1])
      expect(calculator.bucket_index(-Float::INFINITY)).to eq([:negative, max_index + 1])
    end
  end
end
