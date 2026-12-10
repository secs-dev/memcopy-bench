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

#include <benchmark/benchmark.h>

namespace {

namespace sc = memcopy_bench::scenarios;
namespace buf = buffers::abstract_buffer;

constexpr unsigned int benchDefaultSeed = 0;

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

void MakeRandomInput(std::vector<std::byte>& input, unsigned int seed) {
  std::srand(seed);
  for (std::byte& value : input) {
    value = static_cast<std::byte>(std::rand());
  }
}

// Compile-time composition of Scenario, header size, and payload size.
// Scenario::copy is inlined down to the concrete memory method because all
// three are compile-time parameters.
template <class Scenario, std::size_t HeaderLen, std::size_t PayloadLen>
void BM_PacketScenario(benchmark::State &state) {
  using Packet = buf::AbstractPacket<HeaderLen, PayloadLen>;
  typename Packet::AbstractHeader header;

  std::vector<std::byte> source(HeaderLen + PayloadLen); 
  std::vector<std::byte> destination(PayloadLen);

  MakeRandomInput(source, GetBenchmarkSeed());

  for (auto _ : state) {
    const auto *payload =
        Packet::stripHeader(source.data(), source.size(), header);

    if (payload == nullptr) {
      state.SkipWithError("Failed to strip the packet header");
      return;
    }

    Scenario::copy(destination.data(), payload, PayloadLen);
    benchmark::DoNotOptimize(header);
    benchmark::DoNotOptimize(destination.data());
    benchmark::ClobberMemory();
  }

  state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                          static_cast<std::int64_t>(HeaderLen + PayloadLen));
}

// Registers one benchmark per payload size. Name layout
// BM_PacketScenario/<name>/h<H>/p<P> is a stable contract for
// --benchmark_filter and for the Python orchestration layer.
template <class Scenario, std::size_t HeaderLen, std::size_t... PayloadLens>
void RegisterScenario(const char *name) {
  const std::string prefix = std::string("BM_PacketScenario/") + name + "/h" +
                             std::to_string(HeaderLen) + "/p";
  (benchmark::RegisterBenchmark(
       (prefix + std::to_string(PayloadLens)).c_str(),
       BM_PacketScenario<Scenario, HeaderLen, PayloadLens>),
   ...);
}

// Two header sizes cover common telecom cases (GTP-U basic, plus room for an
// extension header). Payload sizes span cache levels and jumbo frames.
template <class Scenario> void RegisterScenarioBothH(const char *name) {
  RegisterScenario<Scenario, 8, 64, 128, 512, 1500, 4096, 9000>(name);
  RegisterScenario<Scenario, 16, 64, 128, 512, 1500, 4096, 9000>(name);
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
  RegisterScenarioBothH<Naive>("Naive");
  RegisterScenarioBothH<Baseline>("Memcpy");
  RegisterScenarioBothH<Small>("Small");
  RegisterScenarioBothH<Words64>("Words64");

#if ((defined(__x86_64__) || defined(_M_X64)) && (defined(__GNUC__) || defined(__clang__)))
  // Safety guard only. The full CPU feature registry (with "skipped" records in
  // the report) is a separate follow-up. Without this check, running on a host
  // that lacks AVX2 would SIGILL inside AVX2PrefetchAbove.
  if (__builtin_cpu_supports("avx2")) {
    RegisterScenarioBothH<ComposedPrefetch>("ComposedPrefetch");
    RegisterScenarioBothH<ComposedStream>("ComposedStream");
    RegisterScenarioBothH<MemcpyEdgesAVXBody>("MemcpyEdgesAVXBody");
    RegisterScenarioBothH<AVXEdgesMemcpyBody>("AVXEdgesMemcpyBody");
}
  if (__builtin_cpu_supports("sse2")) {
    RegisterScenarioBothH<SSEEdgesMemcpyBody>("SSEEdgesMemcpyBody");
    RegisterScenarioBothH<ComposedSSE>("ComposedSSE");
    RegisterScenarioBothH<MemcpyEdgesSSEBody>("MemcpyEdgesSSEBody");
}
#endif

  return true;
}();

BENCHMARK_MAIN();