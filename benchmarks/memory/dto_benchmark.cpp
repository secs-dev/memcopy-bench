#include <benchmark/benchmark.h>
#include <dto.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

std::vector<std::byte> MakeInput(std::size_t size) {
  std::vector<std::byte> input(size);
  std::uint32_t state = 0xC0FFEEu;
  for (std::byte& value : input) {
    state = state * 1664525u + 1013904223u;
    value = static_cast<std::byte>(state >> 24);
  }
  return input;
}

bool Copy(void* destination, const void* source, std::size_t size,
          std::string& error) {
  dto_async_op operation{};
  if (dto_submit_memcpy(&operation, destination, source, size, DTO_SUBMIT_BOF) !=
      DTO_ASYNC_SUBMITTED) {
    error = "DTO could not submit to a DSA work queue";
    return false;
  }
  dto_async_wait(&operation);
  if (dto_async_poll(&operation) != DTO_ASYNC_DONE) {
    error = "DSA completion status " + std::to_string(dto_async_status(&operation));
    return false;
  }
  return true;
}

void BM_DsaCopy(benchmark::State& state) {
  if (std::getenv("DTO_WQ_LIST") == nullptr) {
    state.SkipWithError("set DTO_WQ_LIST to an accessible DSA work queue, e.g. wq0.0");
    return;
  }
  const auto size = static_cast<std::size_t>(state.range(0));
  const std::vector<std::byte> source = MakeInput(size);
  std::vector<std::byte> destination(size);
  std::string error;
  if (!Copy(destination.data(), source.data(), size, error)) {
    state.SkipWithError(error.c_str());
    return;
  }
  if (destination != source) {
    state.SkipWithError("DSA copy produced incorrect data");
    return;
  }

  for (auto _ : state) {
    if (!Copy(destination.data(), source.data(), size, error)) {
      state.SkipWithError(error.c_str());
      break;
    }
    benchmark::DoNotOptimize(destination.data());
    benchmark::ClobberMemory();
  }
  if (error.empty() && destination != source) {
    error = "DSA copy produced incorrect data";
    state.SkipWithError(error.c_str());
  }
  if (error.empty()) {
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(size));
  }
}

}  // namespace

BENCHMARK(BM_DsaCopy)->RangeMultiplier(4)->Range(64, 64 << 20);
BENCHMARK_MAIN();
