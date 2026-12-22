#include <benchmark/benchmark.h>

#include <array>
#include <cassert>
#include <charconv>
#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "lib/buffers/abstract_buffer.hpp"
#include "lib/memory/align.h"
#include "lib/memory/copy/copy.h"
#include "lib/scenarios/scenarios.h"

namespace {

constexpr unsigned int benchDefaultSeed = 0;

// Get benchmark data seed from env variable (if specified)
unsigned int GetBenchmarkSeed() {
  const char *raw = std::getenv("MEMCOPY_BENCH_SEED");
  if (raw == nullptr) return benchDefaultSeed;

  unsigned seed = 0;
  const std::string_view text(raw);
  const char *last = text.data() + text.size();
  const auto [end, error] = std::from_chars(text.data(), last, seed);

  if (error != std::errc{} || end != last) {
    std::fputs("Error: MEMCOPY_BENCH_SEED must be an unsigned integer!!!\n",
               stderr);
    std::exit(EXIT_FAILURE);
  }

  return seed;
}

void MakeRandomInput(std::byte *input, std::size_t size, unsigned int seed) {
  std::srand(seed);
  for (std::size_t i = 0; i < size; i++) {
    input[i] = static_cast<std::byte>(std::rand());
  }
}

template <std::size_t SourceLen, std::size_t PadX, std::size_t DestLen,
          std::size_t Alignment>
struct BenchmarkArrays {
  alignas(Alignment) std::byte source[SourceLen + PadX];
  alignas(Alignment) std::byte dest[DestLen];
};

struct ScenarioConfig {
  std::size_t headerLength;
  std::int32_t align;
  std::size_t padding;
  std::size_t payloadLength;

  std::string buildConfigName(std::string name) const {
    // Names follow BM_PacketScenario/<name>/h<H>/a<A>/p<P>/pad<X>.
    return std::string("BM_PacketScenario/") + name + "/h" +
           std::to_string(headerLength) + "/a" + std::to_string(align) + "/p" +
           std::to_string(payloadLength) + "/pad" + std::to_string(padding);
  }
};

// Shift by a 64-byte cache line, a 4 KiB page, or both.
static constexpr std::size_t paddings[] = {0, 64, 4096, 4160};
// Header sizes cover common telecom cases up to 128 B.
static constexpr std::size_t headerLengths[] = {8, 16, 32, 64, 128};
// Payload sizes span cache levels, jumbo frames, and L2/ERMS.
static constexpr std::size_t payloadLengths[] = {
    64, 128, 512, 1500, 4096, 9000, 262144};
// Use byte alignment (0) or require 16, 32, or 64-byte alignment for better
// AVX/SSE perfomance.
static constexpr std::int32_t aligns[] = {0, 16, 32, 64};

// All possible configurations.
static constexpr auto configs = [] {
  constexpr std::size_t count = std::size(headerLengths) * std::size(aligns) *
                                std::size(paddings) * std::size(payloadLengths);

  std::array<ScenarioConfig, count> configs{};
  std::size_t index = 0;

  for (const auto headerLength : headerLengths) {
    for (const auto align : aligns) {
      for (const auto padding : paddings) {
        for (const auto payloadLength : payloadLengths) {
          configs[index++] = {headerLength, align, padding, payloadLength};
        }
      }
    }
  }

  return configs;
}();

template <class Scenario, std::size_t HeaderLen, std::size_t PayloadLen,
          std::int32_t align, std::size_t Padding>
void BM_PacketScenario(benchmark::State &state) {
  static_assert((align >= 0) && ((align & (align - 1)) == 0),
                "requested alignment is not a positive power of 2");
  constexpr std::size_t copyDataAlign = align == 0 ? alignof(std::byte) : align;
  constexpr std::size_t packetSize = HeaderLen + PayloadLen;

  // Shift the start of the packet so the payload begins at an aligned address
  constexpr std::size_t packetOffset =
      (copyDataAlign - HeaderLen % copyDataAlign) % copyDataAlign;
  constexpr std::size_t sourceLen = packetSize + packetOffset;

  auto benchArrs = std::make_unique<
      BenchmarkArrays<sourceLen, Padding, PayloadLen, copyDataAlign>>();
  auto *source = benchArrs->source + packetOffset;
  auto *destination = benchArrs->dest;

  assert(reinterpret_cast<std::uintptr_t>(destination) % copyDataAlign == 0);
  assert(reinterpret_cast<std::uintptr_t>(source + HeaderLen) % copyDataAlign ==
         0);

  MakeRandomInput(source, packetSize, GetBenchmarkSeed());

  // Header
  using Packet =
      buffers::abstract_buffer::AbstractPacket<HeaderLen, PayloadLen>;
  typename Packet::AbstractHeader header;

  // Bench
  for (auto _ : state) {
    const auto *payload = Packet::stripHeader(source, packetSize, header);

    if (payload == nullptr) {
      state.SkipWithError("Failed to strip the packet header");
      return;
    }

    Scenario::copy(
        memcopy_bench::memory::AssumeAligned<copyDataAlign>(destination),
        memcopy_bench::memory::AssumeAligned<copyDataAlign>(payload),
        PayloadLen);
    benchmark::DoNotOptimize(header);
    benchmark::DoNotOptimize(destination);
    benchmark::ClobberMemory();
  }

  state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                          static_cast<std::int64_t>(HeaderLen + PayloadLen));
}

template <class Scenario, std::size_t Index = 0>
void RegisterScenario(const char *name) {
  // Register scenario with every possible configuration.
  if constexpr (Index < configs.size()) {
    constexpr auto config = configs[Index];

    benchmark::RegisterBenchmark(
        config.buildConfigName(name).c_str(),
        BM_PacketScenario<Scenario, config.headerLength, config.payloadLength,
                          config.align, config.padding>);

    RegisterScenario<Scenario, Index + 1>(name);
  }
}

namespace sc = memcopy_bench::scenarios;

// Scenario whitelist. Extend as new combinations are studied. Each entry adds
// one benchmark per combination of header size, alignment, payload size,
// and padding.
using Naive = sc::SimpleScenario<memory_bench::copy_naive>;
using Baseline = sc::SimpleScenario<memory_bench::copy_memcpy>;
using Small = sc::SimpleScenario<memory_bench::copy_small_overlapping>;
using Words64 = sc::SimpleScenario<memory_bench::copy_words64>;

#if defined(__x86_64__) || defined(_M_X64)
using SSE2 = sc::SimpleScenario<memory_bench::copy_sse2>;
using Prefetch = sc::AVX2PrefetchAbove<1024>;
using Stream = sc::SimpleScenario<memory_bench::copy_avx2_stream>;
using MemcpyEdgesSSEBody = sc::AlignTarget<Baseline, SSE2, Baseline, 16>;
using MemcpyEdgesAVXBody = sc::AlignTarget<Baseline, Prefetch, Baseline, 32>;
using SSEEdgesMemcpyBody = sc::AlignTarget<SSE2, Baseline, SSE2, 16>;
using AVXEdgesMemcpyBody = sc::AlignTarget<Prefetch, Baseline, Prefetch, 32>;
using ComposedPrefetch =
    sc::ShortFallback<Baseline, 256,
                      sc::AlignTarget<Baseline, Prefetch, Baseline, 32>>;
using ComposedStream =
    sc::ShortFallback<Baseline, 256,
                      sc::AlignTarget<Baseline, Stream, Baseline, 32>>;
using ComposedSSE =
    sc::ShortFallback<Baseline, 64,
                      sc::AlignTarget<Baseline, SSE2, Baseline, 16>>;
#endif

}  // namespace

static const bool RegisteredScenarios = [] {
  RegisterScenario<Naive>("Naive");
  RegisterScenario<Baseline>("Memcpy");
  RegisterScenario<Small>("Small");
  RegisterScenario<Words64>("Words64");

#if ((defined(__x86_64__) || defined(_M_X64)) && \
     (defined(__GNUC__) || defined(__clang__)))
  // Safety guard only. The full CPU feature registry (with "skipped" records in
  // the report) is a separate follow-up. Without this check, running on a host
  // that lacks AVX2 would SIGILL inside AVX2PrefetchAbove.
  if (__builtin_cpu_supports("avx2")) {
    RegisterScenario<sc::VioletCopy>("VioletCopy");
    RegisterScenario<ComposedPrefetch>("ComposedPrefetch");
    RegisterScenario<ComposedStream>("ComposedStream");
    RegisterScenario<MemcpyEdgesAVXBody>("MemcpyEdgesAVXBody");
    RegisterScenario<AVXEdgesMemcpyBody>("AVXEdgesMemcpyBody");
  }
  if (__builtin_cpu_supports("sse2")) {
    RegisterScenario<SSEEdgesMemcpyBody>("SSEEdgesMemcpyBody");
    RegisterScenario<ComposedSSE>("ComposedSSE");
    RegisterScenario<MemcpyEdgesSSEBody>("MemcpyEdgesSSEBody");
  }
#endif

  return true;
}();

BENCHMARK_MAIN();
