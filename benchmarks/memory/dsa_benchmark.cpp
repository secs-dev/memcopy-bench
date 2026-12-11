#include <benchmark/benchmark.h>

#if defined(__linux__) && defined(__x86_64__)

#include <cpuid.h>
#include <fcntl.h>
#include <immintrin.h>
#include <linux/idxd.h>
#include <sys/mman.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <string>
#include <system_error>
#include <vector>

namespace {

constexpr auto kTimeout = std::chrono::seconds(2);

static_assert(sizeof(dsa_hw_desc) == 64);
static_assert(sizeof(dsa_completion_record) == 32);

bool HasEnqcmd() {
  unsigned int eax = 0;
  unsigned int ebx = 0;
  unsigned int ecx = 0;
  unsigned int edx = 0;
  return __get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx) &&
         (ecx & (1u << 29)) != 0;
}

__attribute__((target("enqcmd"))) int Enqueue(void *portal,
                                              const dsa_hw_desc *descriptor) {
  return _enqcmd(portal, descriptor);
}

std::string QueuePath() {
  if (const char *selected = std::getenv("MEMCOPY_DSA_WQ")) {
    return selected;
  }
  std::error_code error;
  for (const auto &entry :
       std::filesystem::directory_iterator("/dev/dsa", error)) {
    if (entry.path().filename().string().rfind("wq", 0) == 0) {
      return entry.path().string();
    }
  }
  return {};
}

class DsaQueue {
public:
  DsaQueue() = default;
  DsaQueue(const DsaQueue &) = delete;
  DsaQueue &operator=(const DsaQueue &) = delete;

  ~DsaQueue() {
    if (portal_ != MAP_FAILED) {
      munmap(portal_, page_size_);
    }
    if (fd_ >= 0) {
      close(fd_);
    }
  }

  bool Open(std::string &error) {
    const std::string path = QueuePath();
    if (path.empty()) {
      error = "no DSA user work queue found in /dev/dsa";
      return false;
    }
    if (!HasEnqcmd()) {
      error = "CPU does not support ENQCMD";
      return false;
    }
    fd_ = open(path.c_str(), O_RDWR | O_CLOEXEC);
    if (fd_ < 0) {
      error = "cannot open " + path + ": " + std::strerror(errno);
      return false;
    }
    const long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0) {
      error = "cannot determine page size";
      return false;
    }
    page_size_ = static_cast<std::size_t>(page_size);
    portal_ = mmap(nullptr, page_size_, PROT_WRITE, MAP_SHARED, fd_, 0);
    if (portal_ == MAP_FAILED) {
      error = "cannot map " + path + ": " + std::strerror(errno);
      return false;
    }
    return true;
  }

  bool Copy(void *destination, const void *source, std::size_t size,
            std::string &error) {
    if (size > std::numeric_limits<std::uint32_t>::max()) {
      error = "copy exceeds the DSA descriptor length field";
      return false;
    }

    // DSA requires a 32-byte aligned completion record and a 64-byte aligned
    // descriptor. The shared work queue accepts descriptors through ENQCMD.
    alignas(32) dsa_completion_record completion{};
    alignas(64) dsa_hw_desc descriptor{};
    descriptor.flags = IDXD_OP_FLAG_CRAV | IDXD_OP_FLAG_RCR | IDXD_OP_FLAG_BOF;
    descriptor.opcode = DSA_OPCODE_MEMMOVE;
    descriptor.completion_addr = reinterpret_cast<std::uintptr_t>(&completion);
    descriptor.src_addr = reinterpret_cast<std::uintptr_t>(source);
    descriptor.dst_addr = reinterpret_cast<std::uintptr_t>(destination);
    descriptor.xfer_size = static_cast<std::uint32_t>(size);

    std::atomic_thread_fence(std::memory_order_release);
    const auto deadline = std::chrono::steady_clock::now() + kTimeout;
    std::uint32_t spins = 0;
    while (Enqueue(portal_, &descriptor) != 0) {
      if ((++spins & 1023u) == 0 &&
          std::chrono::steady_clock::now() >= deadline) {
        error = "DSA work queue remained full";
        return false;
      }
      _mm_pause();
    }
    spins = 0;
    while (completion.status == DSA_COMP_NONE) {
      if ((++spins & 1023u) == 0 &&
          std::chrono::steady_clock::now() >= deadline) {
        // The device may still write into the caller's buffers or this stack
        // record. Exiting the process is safer than returning to their owners.
        std::fputs("DSA completion timed out; terminating benchmark\n", stderr);
        std::abort();
      }
      _mm_pause();
    }
    std::atomic_thread_fence(std::memory_order_acquire);
    if (DSA_COMP_STATUS(completion.status) != DSA_COMP_SUCCESS) {
      error = "DSA completion status " +
              std::to_string(DSA_COMP_STATUS(completion.status));
      return false;
    }
    return true;
  }

private:
  int fd_ = -1;
  void *portal_ = MAP_FAILED;
  std::size_t page_size_ = 0;
};

std::vector<std::byte> MakeInput(std::size_t size) {
  std::vector<std::byte> input(size);
  std::uint32_t state = 0xC0FFEEu;
  for (std::byte &value : input) {
    state = state * 1664525u + 1013904223u;
    value = static_cast<std::byte>(state >> 24);
  }
  return input;
}

void BM_DsaCopy(benchmark::State &state) {
  DsaQueue queue;
  std::string error;
  if (!queue.Open(error)) {
    state.SkipWithError(error.c_str());
    return;
  }

  const auto size = static_cast<std::size_t>(state.range(0));
  const std::vector<std::byte> source = MakeInput(size);
  std::vector<std::byte> destination(size);
  for (auto _ : state) {
    if (!queue.Copy(destination.data(), source.data(), size, error)) {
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

} // namespace

BENCHMARK(BM_DsaCopy)
    ->Name("BM_DsaCopy")
    ->RangeMultiplier(4)
    ->Range(64, 64 << 20);

#else

namespace {
void BM_DsaUnavailable(benchmark::State &state) {
  state.SkipWithError("Intel DSA benchmark requires x86-64 Linux");
}
} // namespace
BENCHMARK(BM_DsaUnavailable)->Name("BM_DsaCopy");

#endif

BENCHMARK_MAIN();
