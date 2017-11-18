module Prometheus
  module Client
    module Helper
      module MetricsRepresentation
        def self.format_labels(set)
          return if set.empty?

          strings = set.each_with_object([]) do |(key, value), memo|
            memo << format(LABEL, key, escape(value, :label))
          end

          "{#{strings.join(SEPARATOR)}}"
        end
      end
    end
  end
end
