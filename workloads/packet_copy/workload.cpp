#include "workloads/packet_copy/workload.hpp"

#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <system_error>

namespace violet_bench::workloads::packet_copy {

namespace {

constexpr unsigned int kBenchDefaultSeed = 0;

}  // namespace

unsigned int GetBenchmarkSeed() {
  const char *raw = std::getenv("MEMCOPY_BENCH_SEED");
  if (raw == nullptr) return kBenchDefaultSeed;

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

std::string FormatBenchmarkName(const char *impl, std::size_t header_len,
                                std::int32_t align, std::size_t payload_len,
                                std::size_t padding) {
  return std::string("BM_PacketScenario/") + impl +
         "/header=" + std::to_string(header_len) +
         "/align=" + std::to_string(align) +
         "/payload=" + std::to_string(payload_len) +
         "/padding=" + std::to_string(padding);
}

}  // namespace violet_bench::workloads::packet_copy
