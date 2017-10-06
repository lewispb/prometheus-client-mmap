require 'prometheus/client'
require 'mmap'

module Prometheus
  module Client
    class ParsingError < StandardError
    end

    # A dict of doubles, backed by an mmapped file.
    #
    # The file starts with a 4 byte int, indicating how much of it is used.
    # Then 4 bytes of padding.
    # There's then a number of entries, consisting of a 4 byte int which is the
    # size of the next field, a utf-8 encoded string key, padding to an 8 byte
    # alignment, and then a 8 byte float which is the value.
    class MmapedDict
      MINIMUM_SIZE = 8.freeze
      attr_reader :m, :capacity, :used, :positions

      def initialize(filename)
        @mutex = Mutex.new
        @f = File.open(filename, 'a+b')
        process_file
      rescue StandardError => e
        raise ParsingError, "exception #{e} while processing metrics file #{@f.path}"
      end

      # Yield (key, value). No locking is performed.
      def self.read_all_values(f)
        m = Mmap.new(f, 'rw', Mmap::MAP_SHARED)

        used, = m[0..7].unpack('@4l')

        pos = 12 # pid + used + padding offset
        values = []
        while pos < used
          data = m.slice(pos..-1)
          encoded_len, = data.unpack('l')

          value_offset = 4 + encoded_len + (8 - (encoded_len + 4) % 8)

          encoded, value = data.unpack(format('@4A%d@%dd', encoded_len, value_offset))
          values << [encoded, value]
          pos += value_offset + 8
        end
        values
      ensure
        m.munmap
      end

      def self.each_entry(m)
        used, = m[0..7].unpack('@4l')
        pos = 12 # pid + used + padding offset
        while pos < used
          data = m.slice(pos..-1)
          encoded_len, = data.unpack('l')
          padding_len = 8 - (encoded_len + 4) % 8
          value_offset = 4 + encoded_len + padding_len

          yield data, encoded_len, padding_len, value_offset

          pos += value_offset + 8
        end
      end

      def read_value(key)
        @mutex.synchronize do
          init_value(key) unless @positions.key?(key)
        end
        pos = @positions[key]
        # We assume that reading from an 8 byte aligned value is atomic.
        @m[pos..pos + 7].unpack('d')[0]
      end

      def write_value(key, value)
        @mutex.synchronize do
          init_value(key) unless @positions.key?(key)
        end
        pos = @positions[key]
        # We assume that writing to an 8 byte aligned value is atomic.
        @m[pos..pos + 7] = [value].pack('d')
      end

      def path
        @f.path unless @f.nil?
      end

      def close
        @m.munmap
      rescue TypeError => e
        Prometheus::Client.logger.warn("munmap raised error #{e}")
      ensure
        @f.close
      end

      def initial_mmap_file_size
        Prometheus::Client.configuration.initial_mmap_file_size
      end

      private

      def process_file
        @f.truncate(initial_mmap_file_size) if @f.size < MINIMUM_SIZE

        @capacity = @f.size
        @m = Mmap.new(@f.path, 'rw', Mmap::MAP_SHARED)
        # @m.mlock # TODO: Why does this raise an error?

        @positions = {}
        @used, = @m[0..7].unpack('@4l')
        if @used == 0
          @used = 12
          @m[4..7] = [@used].pack('l')
        else
          read_all_positions.each do |key, _, pos|
            @positions[key] = pos
          end
        end
      end

      # Initialize a value. Lock must be held by caller.
      def init_value(key)
        # Pad to be 8-byte aligned.
        padded = key + (' ' * (8 - (key.length + 4) % 8))
        value = [key.length, padded, 0.0].pack("lA#{padded.length}d")
        while @used + value.length > @capacity
          @capacity *= 2
          @f.truncate(@capacity)
          @m.unmap
          @m = Mmap.new(@f.path, 'rw', Mmap::MAP_SHARED)
        end
        @m[@used..@used + value.length] = value

        # Update how much space we've used.
        @used += value.length
        @m[4..7] = [@used].pack('l')
        @positions[key] = @used - 8
      end

      # Yield (key, value, pos). No locking is performed.
      def read_all_positions
        pos = 12
        values = []
        while pos < @used
          data = @m.slice(pos..-1)
          encoded_len = data.unpack('l')[0]
          padding_len = 8 - (encoded_len + 4) % 8
          encoded = data.unpack(format('@4A%d', encoded_len))
          pos += 4 + encoded_len + padding_len
          values << [encoded, pos]
          pos += 8
        end
        values
      end
    end
  end
end
