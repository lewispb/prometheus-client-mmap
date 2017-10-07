require 'prometheus/client/helper/mmaped_file'
require 'prometheus/client'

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
      MINIMUM_SIZE = 8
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
        m = Helper::MmapedFile.open(f)

        m.entries.map do |data, encoded_len, _padding_len, value_offset|
          encoded, value = data.unpack(format('@4A%d@%dd', encoded_len, value_offset))
          [encoded, value]
        end
      ensure
        m.munmap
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
        @m = Helper::MmapedFile.open(@f.path)
        @capacity = @m.capacity
        # @m.mlock # TODO: Ensure memory is locked to RAM

        @m.used = 12 if @m.used.zero?

        @used = @m.used

        @positions = {}
        read_all_positions.each do |key, _, pos|
          @positions[key] = pos
        end
      end

      # Initialize a value. Lock must be held by caller.
      def init_value(key)
        # Pad to be 8-byte aligned.
        padded = key + (' ' * (8 - (key.length + 4) % 8))
        value = [key.length, padded, 0.0].pack("lA#{padded.length}d")

        while @used + value.length > @m.capacity
          File.truncate(@m.filepath, @m.capacity * 2)

          @m.unmap
          @m = Helper::MmapedFile.open(@m.filepath)
        end

        @m[@used..@used + value.length] = value

        # Update how much space we've used.
        @used += value.length
        @m.used = @used
        # @m[4..7] = [@used].pack('l')
        @positions[key] = @used - 8
      end

      # Yield (key, value, pos). No locking is performed.
      def read_all_positions
        @m.entries.map do |data, encoded_len, _padding_len, value_offset|
          encoded, = data.unpack(format('@4A%d', encoded_len))
          [encoded, value_offset]
        end
      end
    end
  end
end
