#pragma once

#include <cstddef>
#include <memory>

namespace memcopy_bench::memory {

// C++17-compatible wrapper around std::assume_aligned (C++20).
// Calling this with a pointer not aligned to Alignment bytes is undefined
// behavior.
template <std::size_t Alignment, class T>
constexpr T *AssumeAligned(T *ptr) noexcept {
#if defined(__cpp_lib_assume_aligned) && __cpp_lib_assume_aligned >= 201811L
  return std::assume_aligned<Alignment>(ptr);
#elif defined(__GNUC__) || defined(__clang__)
  return static_cast<T *>(__builtin_assume_aligned(ptr, Alignment));
#else
  return ptr;
#endif
}

} // namespace memcopy_bench::memory
