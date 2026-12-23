#pragma once

#include <benchmark/benchmark.h>

namespace violet_bench::harness {

// Register a single (Workload, Impl, Params) instantiation.
template <class Workload, class Impl, class Params>
void RegisterOne(const char *impl_name) {
  benchmark::RegisterBenchmark(Params::name(impl_name).c_str(),
                               &Workload::template Run<Impl, Params>);
}

// Register a list of Params types for one (Workload, Impl).
template <class Workload, class Impl, class... ParamsList>
void RegisterMany(const char *impl_name) {
  (RegisterOne<Workload, Impl, ParamsList>(impl_name), ...);
}

}  // namespace violet_bench::harness
