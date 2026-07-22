require 'prometheus/client/native_histogram/bucket_calculator'

module Prometheus
  module Client
    module NativeHistogram
      # Codec for the sparse bucket representation used by native histograms.
      # Populated buckets are handled as an { index => count } hash and
      # exposed to Prometheus as spans (contiguous runs of indices) plus
      # delta-encoded counts.
      module SparseBuckets
        extend self

        # Returns [spans, deltas] for a bucket hash. The first span offset is
        # the absolute start index; subsequent offsets are gaps relative to
        # one past the end of the previous span. Deltas are relative to the
        # previous bucket's count, carried across span boundaries.
        def encode(buckets)
          return [[], []] if buckets.empty?

          sorted_indices = buckets.keys.sort
          spans = []
          deltas = []
          previous_count = 0
          previous_span_end = 0
          i = 0

          while i < sorted_indices.length
            start_index = sorted_indices[i]
            length = 1

            length += 1 while i + length < sorted_indices.length && sorted_indices[i + length] == start_index + length

            spans << { offset: start_index - previous_span_end, length: length }
            previous_span_end = start_index + length

            length.times do |j|
              count = buckets[sorted_indices[i + j]]
              deltas << (count - previous_count)
              previous_count = count
            end

            i += length
          end

          [spans, deltas]
        end

        # Downscale a bucket hash from a finer schema to a coarser one by
        # repeatedly merging adjacent bucket pairs.
        def downscale(buckets, from, to)
          return buckets if from <= to || buckets.empty?

          (from - to).times do
            buckets = buckets.each_with_object(Hash.new(0)) do |(index, count), merged|
              merged[BucketCalculator.merge_index(index)] += count
            end
          end

          buckets
        end
      end
    end
  end
end
