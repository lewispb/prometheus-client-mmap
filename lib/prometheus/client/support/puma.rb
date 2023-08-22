module Prometheus
  module Client
    module Support
      module Puma
        def self.worker_pid_provider
          wid = worker_id
          if wid.nil?
            "process_id_#{Process.pid}"
          else
            "worker_id_#{wid}"
          end
        end

        def self.worker_id
          match = $0.match(/worker (\d)+/)
          if match
            match[1]
          else
            object_based_worker_id
          end
        end

        def self.object_based_worker_id
          return unless defined?(::Puma::Cluster::Worker)

          workers = ObjectSpace.each_object(::Puma::Cluster::Worker)
          return if workers.nil?

          workers_first = workers.first
          workers_first.index unless workers_first.nil?
        end
      end
    end
  end
end
