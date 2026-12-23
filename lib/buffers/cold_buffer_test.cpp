#include "lib/buffers/cold_buffer.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

#include <gtest/gtest.h>

namespace {
    namespace cb = buffers::cold_buffer;

    TEST(ColdBufferTest, AlignUpRoundsUpToBoundary) {
        EXPECT_EQ(cb::AlignUp(0, 64), 0u);
        EXPECT_EQ(cb::AlignUp(1, 64), 64u);
        EXPECT_EQ(cb::AlignUp(64, 64), 64u);
        EXPECT_EQ(cb::AlignUp(65, 64), 128u);
        EXPECT_EQ(cb::AlignUp(7, 0), 7u);
    }

    TEST(ColdBufferTest, EnsureCapacityRoundsUpToCacheLine) {
        cb::ColdBuffer buffer;
        buffer.EnsureCapacity(100, 1);
        EXPECT_EQ(buffer.capacity(), 128u);
        EXPECT_EQ(buffer.seed(), 1u);
    }

    TEST(ColdBufferTest, NextReturnsAlignedNonOverlappingSlots) {
        cb::ColdBuffer buffer;
        buffer.EnsureCapacity(512, 1);
        buffer.Reset();

        const std::byte *first = buffer.Next(128);
        const std::byte *second = buffer.Next(128);
        ASSERT_NE(first, nullptr);
        ASSERT_NE(second, nullptr);
        EXPECT_EQ(reinterpret_cast<std::uintptr_t>(first) % 64, 0U);
        EXPECT_EQ(reinterpret_cast<std::uintptr_t>(second) % 64, 0U);
        EXPECT_EQ(second - first, 128);
    }

    TEST(ColdBufferTest, NextWrapsWhenSlotDoesNotFit) {
        cb::ColdBuffer buffer;
        buffer.EnsureCapacity(256, 1);
        buffer.Reset();

        const std::byte *first = buffer.Next(128);
        const std::byte *second = buffer.Next(128);
        const std::byte *wrapped = buffer.Next(128);
        EXPECT_EQ(wrapped, first);
        EXPECT_EQ(second - first, 128);
    }

    TEST(ColdBufferTest, FillIsDeterministicForSameSeed) {
        cb::ColdBuffer first;
        cb::ColdBuffer second;
        first.EnsureCapacity(256, 42);
        second.EnsureCapacity(256, 42);
        const std::byte *first_slot = first.Next(64);
        const std::byte *second_slot = second.Next(64);
        for (std::size_t i = 0; i < 64; ++i) {
            EXPECT_EQ(first_slot[i], second_slot[i]);
        }
    }

    TEST(ColdBufferTest, ChangingSeedRefillsBuffer) {
        cb::ColdBuffer buffer;
        buffer.EnsureCapacity(256, 1);
        const std::byte *first = buffer.Next(64);
        std::vector<std::byte> before(first, first + 64);
        buffer.EnsureCapacity(256, 2);
        const std::byte *after = buffer.Next(64);
        bool differs = false;
        for (std::size_t i = 0; i < 64; ++i) {
            differs = differs || before[i] != after[i];
        }
        EXPECT_TRUE(differs);
    }

    TEST(ColdBufferTest, EmptyBufferReturnsNull) {
        cb::ColdBuffer buffer;
        EXPECT_EQ(buffer.Next(64), nullptr);
        EXPECT_EQ(buffer.capacity(), 0u);
    }
} // namespace
