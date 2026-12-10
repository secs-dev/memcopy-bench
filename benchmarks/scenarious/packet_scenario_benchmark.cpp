#include "lib/buffers/abstract_buffer.hpp"
#include "lib/memory/copy/copy.h"
#include "lib/scenarious/scenarios.h"

#include <cstddef>
#include <cstdlib>
#include <cstdint>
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

// Compile-time composition of Scenario, header size, payload size and data align.
// Scenario::copy is inlined down to the concrete memory method because all
// three are compile-time parameters.
template <class Scenario, std::size_t HeaderLen, std::size_t PayloadLen, std::int32_t align>
void BM_PacketScenario(benchmark::State &state) {
  static_assert((align >= 0) && ((align & (align - 1)) == 0), "requested alignment is not a positive power of 2");
  constexpr std::int32_t copyDataAlign = (align == 0) ? alignof(std::byte) : align;
  constexpr std::size_t packetSize = HeaderLen + PayloadLen;

  // We have to offset buffer start address due to the header len
  // (align is applied for payload only)
  constexpr std::size_t packetOffset = (copyDataAlign - HeaderLen % copyDataAlign) % copyDataAlign;

  using Packet = buf::AbstractPacket<HeaderLen, PayloadLen>;
  typename Packet::AbstractHeader header;

  alignas(copyDataAlign) std::byte sourceStorage[packetSize + packetOffset];
  auto* source = sourceStorage + packetOffset;
  alignas(copyDataAlign) std::byte destination[PayloadLen];

  MakeRandomInput(source, packetSize, GetBenchmarkSeed());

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

// Registers one benchmark per payload size. Name layout
// BM_PacketScenario/<name>/h<H>/a<A>/p<P> is a stable contract for
// --benchmark_filter and for the Python orchestration layer.
template <class Scenario, std::size_t HeaderLen, std::int32_t align, std::size_t... PayloadLens>
void RegisterScenario(const char *name) {
  const std::string prefix = std::string("BM_PacketScenario/") + name + "/h" +
                             std::to_string(HeaderLen) + "/a" + std::to_string(align) +"/p";
  (benchmark::RegisterBenchmark(
       (prefix + std::to_string(PayloadLens)).c_str(),
       BM_PacketScenario<Scenario, HeaderLen, PayloadLens, align>),
   ...);
}

// Two header sizes cover common telecom cases (GTP-U basic, plus room for an
// extension header). Payload sizes span cache levels and jumbo frames.
template <class Scenario> void RegisterScenario(const char *name) {
  RegisterScenario<Scenario, 8, 0, 64, 128, 512, 1500, 4096, 9000>(name);
  RegisterScenario<Scenario, 16, 0, 64, 128, 512, 1500, 4096, 9000>(name);

  RegisterScenario<Scenario, 8, 16, 64, 128, 512, 1500, 4096, 9000>(name);
  RegisterScenario<Scenario, 16, 16, 64, 128, 512, 1500, 4096, 9000>(name);

  RegisterScenario<Scenario, 8, 32, 64, 128, 512, 1500, 4096, 9000>(name);
  RegisterScenario<Scenario, 16, 32, 64, 128, 512, 1500, 4096, 9000>(name);
}

// Scenario whitelist. Extend as new combinations are studied. Each entry adds
// |H| * |P| benchmarks.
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