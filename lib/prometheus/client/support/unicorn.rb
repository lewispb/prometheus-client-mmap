module Prometheus
  module Client
    module Support
      module Unicorn
        def self.worker_pid_provider
          wid = worker_id
          wid = Process.pid if wid.nil?
          if wid.nil?
            "process_pid_#{Process.pid}"
          else
            "worker_id_#{wid}"
          end
        end

        def self.worker_id
          return unless defined?(::Unicorn::Worker)

          workers = ObjectSpace.each_object(::Unicorn::Worker)
          return if workers.nil?

          workers_first = workers.first
          workers_first.nr unless workers_first.nil?
        end
      end
    end
  end
end
