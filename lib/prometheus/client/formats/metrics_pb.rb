require 'google/protobuf'
require 'google/protobuf/descriptor_pb'

# Message classes for the io.prometheus.client protobuf exposition model,
# loaded from a compiled FileDescriptorSet (see metrics.pb).
module Io
  module Prometheus
    module Client
      DESCRIPTOR_DATA = File.binread(File.expand_path('metrics.pb', __dir__)).freeze

      DESCRIPTOR_POOL = Google::Protobuf::DescriptorPool.new
      Google::Protobuf::FileDescriptorSet.decode(DESCRIPTOR_DATA).file.each do |file_proto|
        DESCRIPTOR_POOL.add_serialized_file(file_proto.to_proto)
      end

      LabelPair = DESCRIPTOR_POOL.lookup('io.prometheus.client.LabelPair').msgclass
      Gauge = DESCRIPTOR_POOL.lookup('io.prometheus.client.Gauge').msgclass
      Counter = DESCRIPTOR_POOL.lookup('io.prometheus.client.Counter').msgclass
      Quantile = DESCRIPTOR_POOL.lookup('io.prometheus.client.Quantile').msgclass
      Summary = DESCRIPTOR_POOL.lookup('io.prometheus.client.Summary').msgclass
      Untyped = DESCRIPTOR_POOL.lookup('io.prometheus.client.Untyped').msgclass
      BucketSpan = DESCRIPTOR_POOL.lookup('io.prometheus.client.BucketSpan').msgclass
      Bucket = DESCRIPTOR_POOL.lookup('io.prometheus.client.Bucket').msgclass
      Histogram = DESCRIPTOR_POOL.lookup('io.prometheus.client.Histogram').msgclass
      Metric = DESCRIPTOR_POOL.lookup('io.prometheus.client.Metric').msgclass
      MetricFamily = DESCRIPTOR_POOL.lookup('io.prometheus.client.MetricFamily').msgclass
      MetricType = DESCRIPTOR_POOL.lookup('io.prometheus.client.MetricType').enummodule
    end
  end
end
