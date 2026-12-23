#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace violet_bench::workloads::memset::registry {

struct StdMemset {
  static void fill(void *dst, std::uint8_t value, std::size_t n) {
    std::memset(dst, value, n);
  }
};

struct ByteLoop {
  static void fill(void *dst, std::uint8_t value, std::size_t n) {
    auto *p = static_cast<std::uint8_t *>(dst);
    for (std::size_t i = 0; i < n; ++i) {
      p[i] = value;
    }
  }
};

}  // namespace violet_bench::workloads::memset::registry
