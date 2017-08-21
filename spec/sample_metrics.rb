module SampleMetrics
  def add_simple_metrics(registry)
    counter = registry.counter(:counter, 'counter', {})
    counter.increment(a: 1)
    counter.increment(a: 2)
    gauge = registry.gauge(:gauge, 'gauge', {}, :all)
    gauge.set({ b: 1 }, 1)
    gauge.set({ b: 2 }, 1)
    registry.histogram(:histogram, 'histogram', {}).observe({ a: 1 }, 1)
    registry.summary(:summary, 'summary', {}).observe({ b: 1 }, 1)
  end
end