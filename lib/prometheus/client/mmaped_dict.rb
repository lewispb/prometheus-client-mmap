require 'prometheus/client/helper/mmaped_file'
require 'prometheus/client/helper/plain_file'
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
      attr_reader :m, :used, :positions

      def self.read_all_values(f)
        Helper::PlainFile.new(f).entries.map do |data, encoded_len, value_offset, _|
          encoded, value = data.unpack(format('@4A%d@%dd', encoded_len, value_offset))
          [encoded, value]
        end
      end

      def initialize(m)
        @mutex = Mutex.new

        @m = m
        # @m.mlock # TODO: Ensure memory is locked to RAM

        @positions = {}
        read_all_positions.each do |key, pos|
          @positions[key] = pos
        end
      rescue StandardError => e
        raise ParsingError, "exception #{e} while processing metrics file #{path}"
      end

      def read_value(key)
        init_value(key) unless @positions.key?(key)

        @m.get_double(@positions[key])
      end

      def write_value(key, value)
        init_value(key) unless @positions.key?(key)

        pos = @positions[key]
        @m[pos..pos + 7] = [value].pack('d')
      end

      def path
        @m.filepath if @m
      end

      def close
        @m.sync
        @m.close
      rescue TypeError => e
        Prometheus::Client.logger.warn("munmap raised error #{e}")
      end

      private

      def ok(key)
        @m.add_entry(@positions, key, 0.0)
      rescue RuntimeError => e
        raise e if e.message.match /.*ugh.*/
        nil
      end

      def init_value(key)
        @mutex.synchronize do
          until ok(key)
            filepath = @m.filepath
            size = @m.size
            @m.close

            File.truncate(filepath, size * 2)
            @m = Helper::MmapedFile.open(filepath)
          end


        end
        # @m.add_entry(@positions, key, 0.0)
        # @mutex.synchronize do
        #   return if @positions.key?(key)
        #
        #   until @m.try_add_entry(key, 0.0) do
        #     filepath = @m.filepath
        #     size = @m.size
        #     @m.close
        #
        #     File.truncate(filepath, size * 2)
        #     @m = Helper::MmapedFile.open(filepath)
        #   end
        #
        #   # Update how much space we've used.
        #   @used = @m.used
        #
        #   @positions[key] = @used - 8
        # end
      end

      # Yield (key, pos). No locking is performed.
      def read_all_positions
        @m.entries.map do |data, encoded_len, _, absolute_pos|
          encoded, = data.unpack(format('@4A%d', encoded_len))
          [encoded, absolute_pos]
        end
      end
    end
  end
end
