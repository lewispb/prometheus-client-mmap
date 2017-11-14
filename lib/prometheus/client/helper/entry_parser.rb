module Prometheus
  module Client
    module Helper
      module EntryParser
        MINIMUM_SIZE = 8
        START_POSITION = 8

        def used
          slice(0..3).unpack('l')[0]
        end

        def empty?
          size < MINIMUM_SIZE || used.zero?
        end

        def entries
          return Enumerator.new {} if empty?

          Enumerator.new do |yielder|
            used_ = used # cache used to avoid unnecessary unpack operations

            pos = START_POSITION # pid + used + padding offset
            while pos < used_
              data = slice(pos..-1)
              encoded_len, = data.unpack('l')
              padding_len = 8 - (encoded_len + 4) % 8
              value_offset = 4 + encoded_len + padding_len
              pos += value_offset

              yielder.yield data, encoded_len, value_offset, pos

              pos += 8
            end
          end
        end
      end
    end
  end
end
