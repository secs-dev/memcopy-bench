#ifndef MEMCP_BENCH_BUFFERS_COLD_BUFFER_HPP
#define MEMCP_BENCH_BUFFERS_COLD_BUFFER_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <new>

namespace buffers::cold_buffer {
    /// @brief Выравнивает значение вверх до границы @p alignment.
    ///
    /// @details При @p alignment == 0 возвращает @p value без изменений.
    /// Значение @p alignment не обязано быть степенью двойки.
    ///
    /// @param value     Исходное значение.
    /// @param alignment Граница выравнивания в байтах.
    /// @return Наименьшее значение, не меньшее @p value и кратное
    ///         @p alignment.
    inline std::size_t AlignUp(std::size_t value, std::size_t alignment) {
        if (alignment == 0) {
            return value;
        }
        const std::size_t remainder = value % alignment;
        return remainder == 0 ? value : value + (alignment - remainder);
    }

    /// @brief Кольцевой буфер с последовательным обходом слотов.
    ///
    /// @details Буфер хранит непрерывный массив байт, выровненный на 64
    ///          байта, и заполняет его детерминированной
    ///          последовательностью, зависящей от seed. Метод @c Next
    ///          возвращает указатель на очередной слот и сдвигает
    ///          внутреннее смещение на заданный шаг. Когда очередной слот
    ///          не помещается в оставшуюся часть буфера, смещение
    ///          сбрасывается в ноль, и обход начинается заново.
    ///
    /// @details Память выделяется при первом вызове @c EnsureCapacity или
    ///          при увеличении требуемого размера. Повторный вызов с тем же
    ///          или меньшим размером и тем же seed не перераспределяет
    ///          память и не заполняет буфер заново.
    ///
    /// @note Класс не является потокобезопасным: одновременные вызовы
    ///       @c Next из нескольких потоков приводят к гонке за внутреннее
    ///       смещение.
    /// @note Буфер не освобождает память при @c Reset; @c Reset меняет
    ///       только текущее смещение.
    class ColdBuffer {
    public:
        ColdBuffer() = default;

        ~ColdBuffer() { Release(); }

        ColdBuffer(const ColdBuffer &) = delete;

        ColdBuffer &operator=(const ColdBuffer &) = delete;

        /// @brief Гарантирует наличие буфера не меньше @p bytes байт.
        ///
        /// @details Если текущая ёмкость меньше @p bytes или изменился
        ///          @p seed, старая память освобождается, выделяется новая
        ///          ёмкость, округлённая вверх до 64 байт, и заполняется
        ///          детерминированным паттерном. После выделения текущее
        ///          смещение сбрасывается в ноль.
        ///
        /// @param bytes Требуемый размер буфера в байтах.
        /// @param seed  Начальное состояние генератора заполнения.
        void EnsureCapacity(std::size_t bytes, std::uint64_t seed) {
            const std::size_t capacity = AlignUp(bytes, kAlignment);
            if (data_ != nullptr && capacity_ >= capacity && seed_ == seed) {
                return;
            }
            Release();
            if (capacity == 0) {
                return;
            }
            data_ = static_cast<std::byte *>(
                ::operator new(capacity, std::align_val_t{kAlignment}));
            capacity_ = capacity;
            seed_ = seed;
            Fill();
            offset_ = 0;
        }

        /// @brief Возвращает указатель на очередной слот и сдвигает смещение.
        ///
        /// @details Шаг округляется вверх до 64 байт. Если очередной слот не
        ///          помещается в буфер, смещение сбрасывается в ноль и слот
        ///          возвращается с начала буфера.
        ///
        /// @param stride Шаг между началами соседних слотов в байтах.
        /// @return Указатель на начало слота или @c nullptr, если буфер не
        ///         выделен.
        std::byte *Next(std::size_t stride) {
            if (data_ == nullptr || capacity_ == 0) {
                return nullptr;
            }
            stride = AlignUp(std::max<std::size_t>(stride, 1), kAlignment);
            if (offset_ + stride > capacity_) {
                offset_ = 0;
            }
            std::byte *slot = data_ + offset_;
            offset_ += stride;
            return slot;
        }

        /// @brief Сбрасывает текущее смещение обхода в ноль.
        void Reset() { offset_ = 0; }

        /// @brief Возвращает фактическую ёмкость буфера в байтах.
        std::size_t capacity() const { return capacity_; }

        /// @brief Возвращает seed, использованный при заполнении.
        std::uint64_t seed() const { return seed_; }

    private:
        static constexpr std::size_t kAlignment = 64;

        void Release() {
            if (data_ != nullptr) {
                ::operator delete(data_, std::align_val_t{kAlignment});
                data_ = nullptr;
            }
            capacity_ = 0;
            offset_ = 0;
        }

        void Fill() {
            std::uint64_t state = seed_ == 0 ? 0x9E3779B97F4A7C15ull : seed_;
            for (std::size_t i = 0; i < capacity_; ++i) {
                state ^= state >> 12;
                state ^= state << 25;
                state ^= state >> 27;
                const std::uint64_t value = state * 2685821657736338717ull;
                data_[i] = static_cast<std::byte>(value >> 56);
            }
        }

        std::byte *data_ = nullptr;
        std::size_t capacity_ = 0;
        std::size_t offset_ = 0;
        std::uint64_t seed_ = 0;
    };

    /// @brief Возвращает общий для процесса кольцевой буфер.
    ///
    /// @details Объект создаётся при первом обращении и живёт до завершения
    ///          процесса. Разные бенчмарки используют один и тот же объект,
    ///          поэтому память не растёт с числом зарегистрированных
    ///          бенчмарков.
    ///
    /// @note Общий объект не является потокобезопасным.
    inline ColdBuffer &GlobalColdBuffer() {
        static ColdBuffer buffer;
        return buffer;
    }
} // namespace buffers::cold_buffer

#endif // MEMCP_BENCH_BUFFERS_COLD_BUFFER_HPP
