#pragma once

#include <benchmark/benchmark.h>

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "harness/register.hpp"
#include "lib/buffers/abstract_buffer.hpp"

namespace violet_bench::workloads::packet_copy {

// Get benchmark data seed from MEMCOPY_BENCH_SEED (defaults to 0).
unsigned int GetBenchmarkSeed();

// Fill input buffer with pseudo-random bytes using seed.
void MakeRandomInput(std::byte *input, std::size_t size, unsigned int seed);

// Format benchmark name: BM_PacketScenario/<impl>/h<H>/a<A>/p<P>/pad<X>.
std::string FormatBenchmarkName(const char *impl, std::size_t header_len,
                                std::int32_t align, std::size_t payload_len,
                                std::size_t padding);

template <std::size_t HeaderLen, std::size_t PayloadLen, std::int32_t Align,
          std::size_t Padding>
struct Params {
  static constexpr std::size_t header_len = HeaderLen;
  static constexpr std::size_t payload_len = PayloadLen;
  static constexpr std::int32_t align = Align;
  static constexpr std::size_t padding = Padding;

  static std::string name(const char *impl) {
    return FormatBenchmarkName(impl, header_len, align, payload_len, padding);
  }
};

template <std::size_t SourceLen, std::size_t PadX, std::size_t DestLen,
          std::size_t Alignment>
struct BenchmarkArrays {
  alignas(Alignment) std::byte source[SourceLen + PadX];
  alignas(Alignment) std::byte dest[DestLen];
};

struct Workload {
  template <class Scenario, class P>
  static void Run(benchmark::State &state) {
    static_assert((P::align >= 0) && ((P::align & (P::align - 1)) == 0),
                  "requested alignment is not a positive power of 2");
    constexpr std::size_t copy_data_align =
        P::align == 0 ? alignof(std::byte) : P::align;
    constexpr std::size_t packet_size = P::header_len + P::payload_len;

    // Shift packet start so the payload begins at an aligned address.
    constexpr std::size_t packet_offset =
        (copy_data_align - P::header_len % copy_data_align) % copy_data_align;
    constexpr std::size_t source_len = packet_size + packet_offset;

    auto bench_arrs = std::make_unique<
        BenchmarkArrays<source_len, P::padding, P::payload_len,
                        copy_data_align>>();
    auto *source = bench_arrs->source + packet_offset;
    auto *destination = bench_arrs->dest;

    assert(reinterpret_cast<std::uintptr_t>(destination) % copy_data_align ==
           0);
    assert(reinterpret_cast<std::uintptr_t>(source + P::header_len) %
               copy_data_align ==
           0);

    MakeRandomInput(source, packet_size, GetBenchmarkSeed());

    using Packet =
        buffers::abstract_buffer::AbstractPacket<P::header_len, P::payload_len>;
    typename Packet::AbstractHeader header;

    for (auto _ : state) {
      const auto *payload = Packet::stripHeader(source, packet_size, header);

      if (payload == nullptr) {
        state.SkipWithError("Failed to strip the packet header");
        return;
      }

      Scenario::copy(destination, payload, P::payload_len);
      benchmark::DoNotOptimize(header);
      benchmark::DoNotOptimize(destination);
      benchmark::ClobberMemory();
    }

    state.SetBytesProcessed(
        static_cast<std::int64_t>(state.iterations()) *
        static_cast<std::int64_t>(P::header_len + P::payload_len));
  }
};

}  // namespace violet_bench::workloads::packet_copy
