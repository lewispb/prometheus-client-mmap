require 'prometheus/client/helper/entry_parser'

module Prometheus
  module Client
    module Helper
      class PlainFile
        include EntryParser

        def initialize(filepath)
          @data = File.read(filepath, mode: 'rb')
        end

        def slice(*args)
          @data.slice(*args)
        end

        def size
          @data.length
        end
      end
    end
  end
end
