require 'mmap'

module Prometheus
  module Client
    module Helper
      class MmapedFile < Mmap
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

        class << self
          def open_readonly(filepath)
            MmapedFile.new(filepath, 'r', Mmap::MAP_PRIVATE)
          end
          def open(filepath)
            MmapedFile.new(filepath, 'rw', Mmap::MAP_SHARED)
          end
        end
      end
    end
  end
end
