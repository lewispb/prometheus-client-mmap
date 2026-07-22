require 'json'
require 'prometheus/client'
require 'prometheus/client/helper/plain_file'
require 'prometheus/client/native_histogram/sparse_buckets'

module Prometheus
  module Client
    module Formats
      # Protobuf exposition format: varint-length-delimited
      # io.prometheus.client.MetricFamily messages. This is the only format
      # Prometheus ingests native histograms through; counters and gauges
      # are included so a single endpoint can serve everything.
      #
      # Cross-process aggregation runs in the Rust extension
      # (FastMmapedFileRs.to_metrics_data); only rendering happens here.
      #
      # Requires the google-protobuf gem, which is not a dependency of this
      # library -- add it to your bundle to use this format.
      module Protobuf
        MEDIA_TYPE = 'application/vnd.google.protobuf'.freeze
        PROTO_PARAMS = 'proto=io.prometheus.client.MetricFamily; encoding=delimited'.freeze
        CONTENT_TYPE = "#{MEDIA_TYPE}; #{PROTO_PARAMS}".freeze

        HELP = 'Multiprocess metric'.freeze

        NH_LABEL = 'nh'.freeze
        NH_KEY = /\As(-?\d+)([pnz])(-?\d+)?\z/

        class << self
          def marshal_multiprocess(path = Prometheus::Client.configuration.multiprocess_files_dir)
            zero_threshold = Prometheus::Client.configuration.native_histogram_zero_threshold

            file_list = Dir.glob(File.join(path, '*.db')).sort
              .map {|f| Helper::PlainFile.new(f) }
              .map {|f| [f.filepath, f.multiprocess_mode.to_sym, f.type.to_sym, f.pid] }

            # Render in Rust when available: it aggregates and encodes without
            # parsing each entry's JSON or building protobuf objects on the
            # Ruby heap, which dominates scrape time for native histograms.
            if FastMmapedFileRs.respond_to?(:to_protobuf)
              return FastMmapedFileRs.to_protobuf(file_list, zero_threshold)
            end

            require_protobuf
            rows = FastMmapedFileRs.to_metrics_data(file_list)

            output = String.new(encoding: Encoding::BINARY)
            families(rows).each {|family| write_delimited(output, family) }
            output
          end

          private

          def require_protobuf
            require 'prometheus/client/formats/metrics_pb'
          rescue LoadError => e
            raise LoadError, "Formats::Protobuf fallback renderer requires the google-protobuf gem: #{e.message}"
          end

          def families(rows)
            simple = {} # family name => { type:, metrics: [] }
            native = {} # family name => { labels => aggregated data }

            rows.each do |json, pid, type, value|
              family, name, label_names, label_values = JSON.parse(json)

              case type
              when :nativehistogram
                accumulate_native(native, family, name, label_names, label_values, value)
              when :counter
                metric = Io::Prometheus::Client::Metric.new(
                  label: label_pairs(label_names.zip(label_values)),
                  counter: Io::Prometheus::Client::Counter.new(value: value)
                )
                (simple[family] ||= { type: :COUNTER, metrics: [] })[:metrics] << metric
              when :gauge
                labels = label_names.zip(label_values)
                labels << ['pid', pid] if pid

                metric = Io::Prometheus::Client::Metric.new(
                  label: label_pairs(labels),
                  gauge: Io::Prometheus::Client::Gauge.new(value: value)
                )
                (simple[family] ||= { type: :GAUGE, metrics: [] })[:metrics] << metric
              end
              # Classic histogram and summary entries have no protobuf
              # rendering here; the text format continues to serve those.
            end

            simple.map {|family_name, family| metric_family(family_name, family[:type], family[:metrics]) } +
              native.map {|family_name, metrics| native_family(family_name, metrics) }
          end

          def accumulate_native(native, family, name, label_names, label_values, value)
            nh = nil
            labels = []
            label_names.each_with_index do |label_name, i|
              if label_name == NH_LABEL
                nh = label_values[i]
              else
                labels << [label_name, label_values[i]]
              end
            end

            data = (native[family] ||= {})[labels] ||= {
              sum: 0.0, count: 0, zero: 0, positive: {}, negative: {}
            }

            case name
            when "#{family}_sum"
              data[:sum] += value
            when "#{family}_count"
              data[:count] += value.to_i
            when "#{family}_bucket"
              match = NH_KEY.match(nh.to_s)
              return unless match

              schema = match[1].to_i
              case match[2]
              when 'z'
                data[:zero] += value.to_i
              when 'p'
                (data[:positive][schema] ||= Hash.new(0))[match[3].to_i] += value.to_i
              when 'n'
                (data[:negative][schema] ||= Hash.new(0))[match[3].to_i] += value.to_i
              end
            end
          end

          def native_family(family_name, metrics)
            built = metrics.map do |labels, data|
              Io::Prometheus::Client::Metric.new(
                label: label_pairs(labels),
                histogram: native_histogram(data)
              )
            end

            metric_family(family_name, :HISTOGRAM, built)
          end

          def native_histogram(data)
            schema = target_schema(data)
            positive_spans, positive_deltas = NativeHistogram::SparseBuckets.encode(downscale_all(data[:positive], schema))
            negative_spans, negative_deltas = NativeHistogram::SparseBuckets.encode(downscale_all(data[:negative], schema))

            Io::Prometheus::Client::Histogram.new(
              sample_count: data[:count],
              sample_sum: data[:sum],
              schema: schema,
              zero_threshold: Prometheus::Client.configuration.native_histogram_zero_threshold,
              zero_count: data[:zero],
              positive_span: bucket_spans(positive_spans),
              positive_delta: positive_deltas,
              negative_span: bucket_spans(negative_spans),
              negative_delta: negative_deltas
            )
          end

          # Buckets can exist under several schemas if the configured schema
          # changed between deploys; merge into the coarsest one present.
          def target_schema(data)
            schemas = data[:positive].keys + data[:negative].keys
            schemas.min || Prometheus::Client.configuration.native_histogram_schema
          end

          def downscale_all(by_schema, target)
            by_schema.each_with_object({}) do |(schema, buckets), merged|
              NativeHistogram::SparseBuckets.downscale(buckets, schema, target).each do |index, count|
                merged[index] = (merged[index] || 0) + count
              end
            end
          end

          def bucket_spans(spans)
            spans.map {|span| Io::Prometheus::Client::BucketSpan.new(offset: span[:offset], length: span[:length]) }
          end

          def label_pairs(labels)
            labels.map {|name, value| Io::Prometheus::Client::LabelPair.new(name: name.to_s, value: value.to_s) }
          end

          def metric_family(name, type, metrics)
            Io::Prometheus::Client::MetricFamily.new(name: name, help: HELP, type: type, metric: metrics)
          end

          # varint(length) + message bytes
          def write_delimited(output, family)
            encoded = family.to_proto

            write_varint(output, encoded.bytesize)
            output << encoded
          end

          def write_varint(output, value)
            while value > 0x7F
              output << ((value & 0x7F) | 0x80).chr
              value >>= 7
            end
            output << (value & 0x7F).chr
          end
        end
      end
    end
  end
end
