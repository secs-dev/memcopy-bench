#include "lib/buffers/abstract_buffer.hpp"
#include "lib/memory/copy/copy.h"
#include "lib/scenarious/scenarios.h"

#include <cassert>
#include <cstddef>
#include <cstdlib>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

#include <charconv>
#include <cstdio>
#include <string_view>
#include <system_error>
#include <cinttypes>

#include <benchmark/benchmark.h>

namespace {

namespace sc = memcopy_bench::scenarios;
namespace buf = buffers::abstract_buffer;

constexpr unsigned int benchDefaultSeed = 0;

// Get benchmark data seed from env variable (if specified)
unsigned int GetBenchmarkSeed() {
  const char* raw = std::getenv("MEMCOPY_BENCH_SEED");
  if (raw == nullptr) return benchDefaultSeed;

  unsigned seed = 0;
  const std::string_view text(raw);
  const char* last = text.data() + text.size();
  const auto [end, error] = std::from_chars(text.data(), last, seed);

  if (error != std::errc{} || end != last) {
      std::fputs("Error: MEMCOPY_BENCH_SEED must be an unsigned integer!!!\n", stderr);
      std::exit(EXIT_FAILURE);
  }

  return seed;
}

void MakeRandomInput(std::byte* input, std::size_t size, unsigned int seed) {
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

template <class Scenario, std::size_t HeaderLen, std::size_t PayloadLen,
          std::int32_t align, std::size_t Padding>
void BM_PacketScenario(benchmark::State &state) {
  static_assert((align >= 0) && ((align & (align - 1)) == 0),
                "requested alignment is not a positive power of 2");
  constexpr std::size_t copyDataAlign = align == 0 ? alignof(std::byte) : align;
  constexpr std::size_t packetSize = HeaderLen + PayloadLen;

  // Shift the start of the packet so the payload begins at an aligned address
  constexpr std::size_t packetOffset = (copyDataAlign - HeaderLen % copyDataAlign) % copyDataAlign;
  constexpr std::size_t sourceLen = packetSize + packetOffset;

  BenchmarkArrays<sourceLen, Padding, PayloadLen, copyDataAlign> benchArrs;
  auto *source = benchArrs.source + packetOffset;
  auto *destination = benchArrs.dest;

  assert(reinterpret_cast<std::uintptr_t>(destination) % copyDataAlign == 0);
  assert(reinterpret_cast<std::uintptr_t>(source + HeaderLen) % copyDataAlign == 0);

  MakeRandomInput(source, packetSize, GetBenchmarkSeed());

  // Header
  using Packet = buf::AbstractPacket<HeaderLen, PayloadLen>;
  typename Packet::AbstractHeader header;

  // Bench
  for (auto _ : state) {
    const auto *payload =
        Packet::stripHeader(source, packetSize, header);

    if (payload == nullptr) {
      state.SkipWithError("Failed to strip the packet header");
      return;
    }

    Scenario::copy(destination, payload, PayloadLen);
    benchmark::DoNotOptimize(header);
    benchmark::DoNotOptimize(destination);
    benchmark::ClobberMemory();
  }

  state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                          static_cast<std::int64_t>(HeaderLen + PayloadLen));
}

// Names follow BM_PacketScenario/<name>/h<H>/a<A>/p<P>/pad<X>.
template <class Scenario, std::size_t HeaderLen, std::int32_t align,
          std::size_t PadX, std::size_t... PayloadLens>
void RegisterScenario(const char *name) {
  const std::string prefix = std::string("BM_PacketScenario/") + name + "/h" +
                             std::to_string(HeaderLen) + "/a" +
                             std::to_string(align) + "/p";
  const std::string suffix = "/pad" + std::to_string(PadX);
  (benchmark::RegisterBenchmark(
       (prefix + std::to_string(PayloadLens) + suffix).c_str(),
       BM_PacketScenario<Scenario, HeaderLen, PayloadLens, align, PadX>),
   ...);
}


// Two header sizes cover common telecom cases (GTP-U basic, plus room for an
// extension header). Payload sizes span cache levels and jumbo frames.
template <class Scenario>
void RegisterScenario(const char *name) {
  // Shift by a 64-byte cache line, a 4 KiB page, or both.
  for (const auto registerCases : {
    &RegisterScenario<Scenario, 8, 0,    0, 64, 128, 512, 1500, 4096, 9000>,
    &RegisterScenario<Scenario, 8, 0,   64, 64, 128, 512, 1500, 4096, 9000>,
    &RegisterScenario<Scenario, 8, 0, 4096, 64, 128, 512, 1500, 4096, 9000>,
    &RegisterScenario<Scenario, 8, 0, 4160, 64, 128, 512, 1500, 4096, 9000>,
}) {
  registerCases(name);
}
}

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
using ComposedPrefetch = sc::ShortFallback<Baseline, 256, sc::AlignTarget<Baseline, Prefetch, Baseline, 32>>;
using ComposedStream = sc::ShortFallback<Baseline, 256, sc::AlignTarget<Baseline, Stream, Baseline, 32>>;
using ComposedSSE = sc::ShortFallback<Baseline, 64, sc::AlignTarget<Baseline, SSE2, Baseline, 16>>;
#endif

} // namespace

static const bool RegisteredScenarios = [] {
  RegisterScenario<Naive>("Naive");
  RegisterScenario<Baseline>("Memcpy");
  RegisterScenario<Small>("Small");
  RegisterScenario<Words64>("Words64");

#if ((defined(__x86_64__) || defined(_M_X64)) && (defined(__GNUC__) || defined(__clang__)))
  // Safety guard only. The full CPU feature registry (with "skipped" records in
  // the report) is a separate follow-up. Without this check, running on a host
  // that lacks AVX2 would SIGILL inside AVX2PrefetchAbove.
  if (__builtin_cpu_supports("avx2")) {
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