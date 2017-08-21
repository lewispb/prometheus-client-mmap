require 'simplecov'
require 'coveralls'
require 'sample_metrics'
require 'temp_metrics_dir'

SimpleCov.formatter =
  if ENV['CI']
    Coveralls::SimpleCov::Formatter
  else
    SimpleCov::Formatter::HTMLFormatter
  end

SimpleCov.start

RSpec.configure do |config|
  config.include SampleMetrics, :sample_metrics
  config.include TempMetricsDir, :temp_metrics_dir
  config.after(:all) do
    TempMetricsDir.cleanup_temp_metrics_dir
  end
end


