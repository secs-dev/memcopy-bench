#pragma once

#include <algorithm>
#include <cstddef>
#include <limits>

namespace buffers::abstract_buffer {

/// @brief Fixed-size packet layout.
/// @tparam N header bytes
/// @tparam M payload (user data) bytes
template <std::size_t HeaderLen, std::size_t PayloadLen>
class AbstractPacket {
    static_assert(HeaderLen > 0, "Header length must be greater than 0");
    static_assert(PayloadLen > 0, "Payload length must be greater than 0");

 public:
  struct AbstractHeader {
    std::byte data[HeaderLen] { std::byte(0) };
  };

  /// Parses the header and returns a pointer to the payload in the buffer.
  /// @param rawPtr Start of the input buffer.
  /// @param rawSize Number of readable bytes starting at rawPtr.
  /// @param header Packet header.
  /// @return Pointer to packet payload on success or nullptr otherwise.
  static const std::byte* stripHeader(const std::byte* rawPtr,
                                      std::size_t rawSize,
                                      AbstractHeader& header) {
    if (rawPtr == nullptr || rawSize < HeaderLen + PayloadLen) {
      return nullptr;
    }

    for (std::size_t i = 0; i < HeaderLen; i++) {
        header.data[i] = rawPtr[i];
    }

    return rawPtr + HeaderLen;
  }
};

class AbstractPacketGenerator {
public:
    template <std::size_t HeaderLen, std::size_t PayloadLen> const std::byte* GenerateRandomPacket();
};

} // namespace buffers::abstract_buffer
