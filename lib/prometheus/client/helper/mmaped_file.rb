require 'prometheus/client'
require 'mmap'

module Prometheus
  module Client
    module Helper
      class MmapedFile < Mmap
        MINIMUM_SIZE = 8
        attr_reader :filepath, :capacity

        def initialize(filepath, mode = 'r', protection = Mmap::MAP_SHARED, options = {})
          @filepath = filepath

          File.open(filepath, 'a+b') do |file|
            file.truncate(initial_mmap_file_size) if file.size < MINIMUM_SIZE
            @capacity = file.size
          end

          super(filepath, mode, protection, options)
        end

        def pid
          self[0..3].unpack('l')[0]
        end

        def pid=(value)
          self[0..3] = [value].pack('l')
        end

        def used
          self[4..7].unpack('l')[0]
        end

        def used=(value)
          self[4..7] = [value].pack('l')
        end

        def locked?
          pid > 0
        end

        def lock
          self.pid = Process.pid

          # check if PID was correctly written
          pid == Process.pid
        end

        def initial_mmap_file_size
          Prometheus::Client.configuration.initial_mmap_file_size
        end

        class << self
          def open_readonly(filepath)
            MmapedFile.new(filepath, 'r', Mmap::MAP_PRIVATE)
          end

          def open(filepath)
            MmapedFile.new(filepath, 'rw', Mmap::MAP_SHARED)
          end

          def try_exclusive_open(filepath)
            m = open(filepath)
            if locked? && lock

            end
          end
        end
      end
    end
  end
end
