module Prometheus
  module Client
    module NativeHistogram
      # Exponential bucket boundary math per the Prometheus native histogram
      # spec: base = 2^(2^-schema), bucket i covers (base^(i-1), base^i].
      # Higher schema means narrower buckets.
      #
      # https://prometheus.io/docs/specs/native_histograms/
      class BucketCalculator
        VALID_SCHEMAS = (-4..8)

        attr_reader :schema

        # When the schema drops by 1, buckets (2k-1, 2k) merge into bucket k:
        # ceil(i/2), which must hold for indices <= 0 too -- bucket 0 covers
        # (1/base, 1] and merges with bucket -1 into coarser bucket 0.
        def self.merge_index(old_index)
          # Ceiling division via floor division, correct for negative indices
          (old_index + 1) / 2
        end

        def initialize(schema)
          raise ArgumentError, "schema must be between -4 and 8, got #{schema}" unless VALID_SCHEMAS.cover?(schema)

          @schema = schema
        end

        # Returns [:positive | :negative, index] for a value, nil for zero and
        # NaN (handled by the zero bucket / plain count). +/-Inf lands in the
        # overflow bucket above Float::MAX, per the spec.
        def bucket_index(value)
          return nil if value.zero? || value.nan?

          index = value.infinite? ? index_for(Float::MAX) + 1 : index_for(value.abs)

          [value.negative? ? :negative : :positive, index]
        end

        private

        # Uses Math.frexp so values that are exact powers of two -- the only
        # bucket boundaries exactly representable as floats -- land in the
        # bucket they are the (inclusive) upper bound of, instead of one
        # bucket higher due to Math.log rounding.
        def index_for(abs_value)
          fraction, exponent = Math.frexp(abs_value)

          if fraction == 0.5
            # Exact power of two: value = 2^(exponent - 1), so the index is
            # ceil((exponent - 1) * 2^schema), computed with integer math
            power = exponent - 1
            schema >= 0 ? power * (1 << schema) : -((-power).div(1 << -schema))
          elsif schema >= 0
            # Split log2 into the exact integer exponent part and the
            # in-bucket fraction, so only the fraction is subject to float
            # rounding
            factor = 1 << schema
            (exponent * factor) + (Math.log2(fraction) * factor).ceil
          else
            # Not a boundary: boundaries at schema < 0 are all powers of two
            (Math.log2(abs_value) / (1 << -schema)).ceil
          end
        end
      end
    end
  end
end
