#pragma once

#include <benchmark/benchmark.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "harness/register.hpp"

namespace violet_bench::workloads::memset {

template <std::size_t Size, std::size_t Align, std::size_t Padding,
          std::uint8_t Value>
struct Params {
  static constexpr std::size_t size = Size;
  static constexpr std::size_t align = Align;
  static constexpr std::size_t padding = Padding;
  static constexpr std::uint8_t value = Value;

  // Generic key=value format:
  // BM_Memset/<impl>/size=<S>/align=<A>/padding=<Pad>/value=<V>.
  static std::string name(const char *impl) {
    return std::string("BM_Memset/") + impl +
           "/size=" + std::to_string(size) +
           "/align=" + std::to_string(align) +
           "/padding=" + std::to_string(padding) +
           "/value=" + std::to_string(value);
  }
};

struct Workload {
  template <class Impl, class P>
  static void Run(benchmark::State &state) {
    static_assert(P::size > 0, "size must be positive");
    static_assert(P::align > 0 && (P::align & (P::align - 1)) == 0,
                  "align must be a power of 2");

    struct alignas(P::align) Buffer {
      std::byte data[P::size + P::padding];
    };

    auto buf = std::make_unique<Buffer>();
    auto *dst = buf->data + P::padding;

    for (auto _ : state) {
      Impl::fill(dst, P::value, P::size);
      benchmark::DoNotOptimize(dst);
      benchmark::ClobberMemory();
    }

    state.SetBytesProcessed(
        static_cast<std::int64_t>(state.iterations()) *
        static_cast<std::int64_t>(P::size));
  }
};

}  // namespace violet_bench::workloads::memset
