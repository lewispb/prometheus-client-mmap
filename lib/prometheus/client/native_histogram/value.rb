require 'prometheus/client/uses_value_type'
require 'prometheus/client/native_histogram/bucket_calculator'

module Prometheus
  module Client
    module NativeHistogram
      # Mmap-backed native histogram state for one label set, stored in the
      # standard multiprocess file format so the existing aggregation
      # machinery applies unchanged.
      #
      # The running sum and observation count are one entry each; every
      # populated sparse bucket is its own lazily-created entry, keyed by an
      # "nh" label carrying schema, sign, and bucket index -- e.g.
      # {nh: "s3p-21"} -- so bucket counts merge correctly across processes
      # (summed, pid-insignificant) and remain self-describing at exposition
      # time. The zero bucket is {nh: "s3z"}.
      class Value < Hash
        include UsesValueType

        # Storage type: keeps native histogram entries in their own
        # nativehistogram_*.db files, excluded from the text format.
        TYPE = :nativehistogram

        def initialize(name, labels, schema:, zero_threshold:)
          @name = name
          @labels = labels
          @schema = schema
          @zero_threshold = zero_threshold
          @calculator = BucketCalculator.new(schema)

          @sum = value_object(TYPE, name, "#{name}_sum", labels)
          @count = value_object(TYPE, name, "#{name}_count", labels)
        end

        def observe(value)
          @count.increment
          @sum.increment(value)

          if value.abs <= @zero_threshold
            bucket('z').increment
          else
            sign, index = @calculator.bucket_index(value)
            bucket("#{sign == :negative ? 'n' : 'p'}#{index}").increment if index
          end
        end

        def get
          buckets = transform_values(&:get)
          buckets.merge(sum: @sum.get, count: @count.get)
        end

        private

        def bucket(key)
          self[key] ||= value_object(TYPE, @name, "#{@name}_bucket", @labels.merge(nh: "s#{@schema}#{key}"))
        end
      end
    end
  end
end
