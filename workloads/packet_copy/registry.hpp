#pragma once

#include "lib/memory/copy/copy.h"
#include "lib/scenarios/scenarios.h"

namespace violet_bench::workloads::packet_copy::registry {

namespace sc = memcopy_bench::scenarios;

using Naive = sc::SimpleScenario<memory_bench::copy_naive>;
using Memcpy = sc::SimpleScenario<memory_bench::copy_memcpy>;
using Small = sc::SimpleScenario<memory_bench::copy_small_overlapping>;
using Words64 = sc::SimpleScenario<memory_bench::copy_words64>;

#if defined(__x86_64__) || defined(_M_X64)
using SSE2 = sc::SimpleScenario<memory_bench::copy_sse2>;
using Prefetch = sc::AVX2PrefetchAbove<1024>;
using Stream = sc::SimpleScenario<memory_bench::copy_avx2_stream>;
using VioletCopy = sc::VioletCopy;

using MemcpyEdgesSSEBody = sc::AlignTarget<Memcpy, SSE2, Memcpy, 16>;
using MemcpyEdgesAVXBody = sc::AlignTarget<Memcpy, Prefetch, Memcpy, 32>;
using SSEEdgesMemcpyBody = sc::AlignTarget<SSE2, Memcpy, SSE2, 16>;
using AVXEdgesMemcpyBody = sc::AlignTarget<Prefetch, Memcpy, Prefetch, 32>;

using ComposedPrefetch =
    sc::ShortFallback<Memcpy, 256,
                      sc::AlignTarget<Memcpy, Prefetch, Memcpy, 32>>;
using ComposedStream =
    sc::ShortFallback<Memcpy, 256,
                      sc::AlignTarget<Memcpy, Stream, Memcpy, 32>>;
using ComposedSSE =
    sc::ShortFallback<Memcpy, 64,
                      sc::AlignTarget<Memcpy, SSE2, Memcpy, 16>>;
#endif

}  // namespace violet_bench::workloads::packet_copy::registry
