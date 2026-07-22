require 'prometheus/client/registry'
require 'prometheus/client/mmaped_value'
require 'prometheus/client/page_size'
require 'logger'
require 'tmpdir'

module Prometheus
  module Client
    class Configuration
      attr_accessor :value_class, :multiprocess_files_dir, :initial_mmap_file_size, :logger, :pid_provider
      attr_accessor :enable_native_histograms, :native_histogram_schema, :native_histogram_zero_threshold

      def initialize
        @value_class = ::Prometheus::Client::MmapedValue
        @initial_mmap_file_size = ::Prometheus::Client::PageSize.page_size(fallback_page_size: 4096)
        @logger = Logger.new($stdout)
        @pid_provider = Process.method(:pid)
        @multiprocess_files_dir = ENV.fetch('prometheus_multiproc_dir') do
          Dir.mktmpdir("prometheus-mmap")
        end

        # When enabled, histograms store sparse exponential buckets instead of
        # classic `le` buckets and are exposed via Formats::Protobuf -- the
        # only format Prometheus ingests native histograms through.
        @enable_native_histograms = false
        @native_histogram_schema = 3 # ~9% bucket width
        @native_histogram_zero_threshold = 2.938735877055719e-39 # 2^-128
      end
    end
  end
end
