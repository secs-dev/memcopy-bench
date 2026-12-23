#include "lib/buffers/abstract_buffer.hpp"
#include "lib/buffers/cold_buffer.hpp"
#include "lib/memory/copy/copy.h"
#include "lib/scenarious/scenarios.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <benchmark/benchmark.h>

namespace {
    namespace sc = memcopy_bench::scenarios;

    /**
     * @brief Создает массив входных данных со случайными значениями.
     *
     * @details
     * Значения в создаваемом массиве одинаковы при каждом вызове
     * @param size Размер создаваемого массива.
     * @return Массив размера size заполненный случайными значениями
     */
    std::vector<std::byte> MakeInput(const std::size_t size) {
        std::vector<std::byte> input(size);
        std::uint32_t state = 0xC0FFEEu;
        for (std::byte &value: input) {
            state = state * 1664525u + 1013904223u;
            value = static_cast<std::byte>(state >> 24);
        }
        return input;
    }

    /// @brief Читает неотрицательное целое из переменной окружения.
    ///
    /// @details Значение интерпретируется как десятичное число. Пустая
    ///          строка, отсутствие переменной и символы, не являющиеся
    ///          цифрами в начале строки, дают @c 0.
    ///
    /// @param name Имя переменной окружения.
    /// @return Разобранное значение или @c 0, если переменная не задана
    ///         или не содержит числа.
    std::size_t EnvSize(const char *name) {
        const char *raw = std::getenv(name);
        if (raw == nullptr || *raw == '\0') {
            return 0;
        }
        char *end = nullptr;
        const unsigned long long value = std::strtoull(raw, &end, 10);
        return end == raw ? 0 : static_cast<std::size_t>(value);
    }

    /// @brief Читает положительное число с плавающей точкой из окружения.
    ///
    /// @details Значение интерпретируется как десятичное число. Пустая
    ///          строка, отсутствие переменной, нечисловое значение и
    ///          неположительный результат дают @p fallback.
    ///
    /// @param name     Имя переменной окружения.
    /// @param fallback Значение при отсутствии или ошибке разбора.
    /// @return Разобранное значение или @p fallback.
    double EnvPositiveDouble(const char *name, const double fallback) {
        const char *raw = std::getenv(name);
        if (raw == nullptr || *raw == '\0') {
            return fallback;
        }
        char *end = nullptr;
        const double value = std::strtod(raw, &end);
        return end == raw || value <= 0.0 ? fallback : value;
    }

    /// @brief Читает seed заполнения холодного буфера.
    ///
    /// @details При отсутствии переменной окружения или некорректном
    ///          значении возвращает @c 0xC0FFEEull.
    ///
    /// @return Начальное состояние генератора заполнения.
    std::uint64_t EnvSeed() {
        const char *raw = std::getenv("MEMCOPY_CACHE_SEED");
        if (raw == nullptr || *raw == '\0') {
            return 0xC0FFEEull;
        }
        char *end = nullptr;
        const unsigned long long value = std::strtoull(raw, &end, 10);
        return end == raw ? 0xC0FFEEull : static_cast<std::uint64_t>(value);
    }

    /// @brief Возвращает размер последнего уровня кэша в байтах.
    ///
    /// @details Использует сведения, собранные Google Benchmark при старте
    ///          процесса. Среди кэшей выбирается максимальный уровень,
    ///          исключая кэши инструкций. Если сведения недоступны,
    ///          возвращает @c 0.
    ///
    /// @return Размер кэша последнего уровня в байтах или @c 0.
    std::size_t LastLevelCacheBytes() {
        const auto &caches = benchmark::CPUInfo::Get().caches;
        int best_level = 0;
        std::size_t best_size = 0;
        for (const auto &cache: caches) {
            if (cache.type == "Instruction" || cache.size <= 0) {
                continue;
            }
            const auto size = static_cast<std::size_t>(cache.size);
            if (cache.level > best_level) {
                best_level = cache.level;
                best_size = size;
            } else if (cache.level == best_level && size > best_size) {
                best_size = size;
            }
        }
        return best_size;
    }

    /// @brief Вычисляет размер холодного буфера для заданного шага.
    ///
    /// @details Если задана переменная окружения
    ///          @c MEMCOPY_CACHE_BUFFER_BYTES, используется её значение.
    ///          Иначе размер равен произведению размера кэша последнего
    ///          уровня на @c MEMCOPY_CACHE_L3_MULTIPLIER (по умолчанию 4).
    ///          При отсутствии сведений о кэше используется 8 МиБ.
    ///          Итоговое значение округляется вверх до 64 байт и не может
    ///          быть меньше @p stride.
    ///
    /// @param stride Шаг обхода буфера в байтах.
    /// @return Размер буфера в байтах.
    std::size_t CacheBufferBytes(const std::size_t stride) {
        const std::size_t explicit_bytes =
                EnvSize("MEMCOPY_CACHE_BUFFER_BYTES");
        if (explicit_bytes != 0) {
            return buffers::cold_buffer::AlignUp(
                std::max(explicit_bytes, stride),
                std::max<std::size_t>(stride, 64));
        }

        const double multiplier =
                EnvPositiveDouble("MEMCOPY_CACHE_L3_MULTIPLIER", 4.0);

        std::size_t cache_bytes = LastLevelCacheBytes();
        if (cache_bytes == 0) {
            cache_bytes = 8u << 20;
        }
        const auto scaled = static_cast<std::size_t>(
            static_cast<double>(cache_bytes) * multiplier);
        const std::size_t target = std::max(
            {scaled, cache_bytes + 1, stride});
        return buffers::cold_buffer::AlignUp(
            target, std::max<std::size_t>(stride, 64));
    }

    /// @brief Вычисляет шаг обхода холодного буфера.
    ///
    /// @details Если задана переменная окружения
    ///          @c MEMCOPY_CACHE_STRIDE_BYTES, используется её значение.
    ///          Иначе шаг равен размеру слота, округлённому вверх до 64
    ///          байт. Итоговый шаг не может быть меньше размера слота.
    ///
    /// @param slot Размер одного слота в байтах.
    /// @return Шаг обхода в байтах.
    std::size_t CacheStrideBytes(const std::size_t slot) {
        const std::size_t explicit_stride = EnvSize("MEMCOPY_CACHE_STRIDE_BYTES");
        if (explicit_stride != 0) {
            return buffers::cold_buffer::AlignUp(
                std::max(explicit_stride, slot), 64);
        }
        return buffers::cold_buffer::AlignUp(slot, 64);
    }

    /// @brief Сообщает, запрошен ли холодный режим окружением.
    ///
    /// @return @c true, если @c MEMCOPY_CACHE_MODE равно @c "cold".
    bool ColdModeRequested() {
        const char *mode = std::getenv("MEMCOPY_CACHE_MODE");
        return mode != nullptr && std::strcmp(mode, "cold") == 0;
    }

    /**
     * @brief Выполняет копирование тела пакета в горячем или холодном режиме.
     *
     * @details
     * Строит синтетический пакет из @p HeaderLen байт заголовка и
     * @p PayloadLen байт тела пакета, извлекает заголовок через
     * @c AbstractPacket::stripHeader и копирует тело в отдельный буфер
     * через @c Scenario::copy. Все параметры заданы на этапе компиляции,
     * поэтому копирование инлайнится до конкретного метода.
     * @details
     * При @p Cold @c == @c false используется один и тот же заранее
     * подготовленный пакет, поэтому получаемые значения в большой степени
     * опираются на горячий кэш.
     * @details
     * При @p Cold @c == @c true источником служит общий кольцевой буфер,
     * заполненный детерминированным паттерном. Каждая итерация читает
     * пакет из очередного слота, шаг между слотами кратен 64 байтам, а
     * размер буфера превышает кэш последнего уровня. Когда очередной слот
     * не помещается в буфер, обход начинается с начала. Буфер назначения
     * остаётся общим для всех итераций.
     *
     * @note В холодном режиме размер буфера и шаг обхода могут быть заданы
     *       переменными окружения @c MEMCOPY_CACHE_BUFFER_BYTES,
     *       @c MEMCOPY_CACHE_L3_MULTIPLIER и
     *       @c MEMCOPY_CACHE_STRIDE_BYTES. При отсутствии переменных
     *       значения вычисляются из размера кэша последнего уровня.
     * @note Тайминг Google Benchmark не включает заполнение кольцевого
     *       буфера: оно выполняется до входа в цикл измерений и
     *       переиспользуется между вызовами функции.
     *
     * @tparam Scenario   Сценарий из @c memcopy_bench::scenarios со
     *                    статическим методом @c copy.
     * @tparam HeaderLen  Размер заголовка в байтах (> 0).
     * @tparam PayloadLen Размер тела пакета в байтах (> 0).
     * @tparam Cold       При @c true используется холодный кольцевой буфер.
     *
     * @param state Состояние Google Benchmark.
     */
    template<class Scenario, std::size_t HeaderLen, std::size_t PayloadLen,
        bool Cold>
    void BM_PacketScenarioMode(benchmark::State &state) {
        using Packet =
                buffers::abstract_buffer::AbstractPacket<HeaderLen, PayloadLen>;
        typename Packet::AbstractHeader header;
        std::vector<std::byte> destination(PayloadLen);

        if constexpr (Cold) {
            constexpr std::size_t slot = HeaderLen + PayloadLen;
            const std::size_t stride = CacheStrideBytes(slot);
            const std::size_t buffer_bytes = CacheBufferBytes(stride);
            auto &buffer = buffers::cold_buffer::GlobalColdBuffer();
            buffer.EnsureCapacity(buffer_bytes, EnvSeed());

            state.counters["cold_buffer_bytes"] =
                    static_cast<double>(buffer.capacity());
            state.counters["cold_stride_bytes"] =
                    static_cast<double>(stride);
            state.counters["cold_slots"] = static_cast<double>(
                buffer.capacity() / stride);

            for (auto _: state) {
                const std::byte *raw = buffer.Next(stride);
                const auto *payload =
                        Packet::stripHeader(raw, slot, header);

                if (payload == nullptr) {
                    state.SkipWithError("Failed to strip the packet header");
                    return;
                }

                Scenario::copy(destination.data(), payload, PayloadLen);
                benchmark::DoNotOptimize(header);
                benchmark::DoNotOptimize(destination.data());
                benchmark::ClobberMemory();
            }
        } else {
            const std::vector<std::byte> source =
                    MakeInput(HeaderLen + PayloadLen);

            for (auto _: state) {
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
        }

        state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                                static_cast<std::int64_t>(HeaderLen + PayloadLen));
    }

    /**
     * @brief Регистрирует по одному бенчмарку на каждый размер тела пакета.
     *
     * @details
     * Для каждого значения из @p PayloadLens создаёт отдельный бенчмарк
     * @code BM_PacketScenario<Scenario, HeaderLen, P>@endcode под именем
     * @code BM_PacketScenario/<name>/h<HeaderLen>/p<P>@endcode.
     * В холодном режиме к имени добавляется суффикс @c /cold:
     * @code BM_PacketScenario/<name>/h<HeaderLen>/p<P>/cold@endcode.
     * Имя — стабильный контракт
     * для @c --benchmark_filter и для Python-оркестратора.
     *
     * @tparam Scenario    Тип сценария из @c memcopy_bench::scenarios.
     * @tparam HeaderLen   Размер заголовка в байтах (> 0).
     * @tparam Cold        При @c true регистрируется холодный вариант.
     * @tparam PayloadLens Набор размеров тела запроса для регистрации (> 0).
     *
     * @param name Короткое имя сценария, попадающее в имя бенчмарка
     *             (например, @c "Memcpy", @c "ComposedPrefetch").
     */
    template<class Scenario, std::size_t HeaderLen, bool Cold,
        std::size_t... PayloadLens>
    void RegisterScenario(const char *name) {
        const std::string prefix = std::string("BM_PacketScenario/") + name + "/h" +
                                   std::to_string(HeaderLen) + "/p";
        const std::string suffix = Cold ? "/cold" : "";
        (benchmark::RegisterBenchmark(
                (prefix + std::to_string(PayloadLens) + suffix).c_str(),
                BM_PacketScenarioMode<Scenario, HeaderLen, PayloadLens, Cold>),
            ...);
    }

    /**
     * @brief Регистрирует сценарий для всех комбинаций размеров заголовка
     *        и тела пакета из фиксированного набора.
     *
     * @details
     * Вызывает @c RegisterScenario для заданного размера заголовка и
     * комбинируемых с ним размеров тела пакета. Вызовов @c RegisterScenario
     * может быть несколько. Имена бенчмарков имеют вид:
     * @code BM_PacketScenario/<name>/h<HeaderLen>/p<P>@endcode.
     * В холодном режиме к имени добавляется суффикс @c /cold.
     *
     * @tparam Scenario Тип сценария из @c memcopy_bench::scenarios.
     * @tparam Cold     При @c true регистрируются холодные варианты.
     *
     * @param name Короткое имя сценария, попадающее в имя бенчмарка
     *             (например, @c "Memcpy", @c "ComposedPrefetch").
     */
    template<class Scenario, bool Cold>
    void RegisterScenarioBothH(const char *name) {
        RegisterScenario<Scenario, 8, Cold, 64, 128, 256, 512, 1024, 2048, 4096, 8192,
            16384, 32768, 65536, 131072, 262144, 524288, 1048576, 2097152, 4194304, 8388608, 16777216, 33554432>(name);
        RegisterScenario<Scenario, 16, Cold, 64, 128, 256, 512, 1024, 2048, 4096, 8192,
            16384, 32768, 65536, 131072, 262144, 524288, 1048576, 2097152, 4194304, 8388608, 16777216, 33554432>(name);
        RegisterScenario<Scenario, 32, Cold, 64, 128, 256, 512, 1024, 2048, 4096, 8192,
            16384, 32768, 65536, 131072, 262144, 524288, 1048576, 2097152, 4194304, 8388608, 16777216, 33554432>(name);
        RegisterScenario<Scenario, 64, Cold, 64, 128, 256, 512, 1024, 2048, 4096, 8192,
            16384, 32768, 65536, 131072, 262144, 524288, 1048576, 2097152, 4194304, 8388608, 16777216, 33554432>(name);
        RegisterScenario<Scenario, 128, Cold, 64, 128, 256, 512, 1024, 2048, 4096, 8192,
            16384, 32768, 65536, 131072, 262144, 524288, 1048576, 2097152, 4194304, 8388608, 16777216, 33554432>(name);
        RegisterScenario<Scenario, 256, Cold, 64, 128, 256, 512, 1024, 2048, 4096, 8192,
            16384, 32768, 65536, 131072, 262144, 524288, 1048576, 2097152, 4194304, 8388608, 16777216, 33554432>(name);
        RegisterScenario<Scenario, 512, Cold, 64, 128, 256, 512, 1024, 2048, 4096, 8192,
            16384, 32768, 65536, 131072, 262144, 524288, 1048576, 2097152, 4194304, 8388608, 16777216, 33554432>(name);
        RegisterScenario<Scenario, 1024, Cold, 64, 128, 256, 512, 1024, 2048, 4096, 8192,
            16384, 32768, 65536, 131072, 262144, 524288, 1048576, 2097152, 4194304, 8388608, 16777216, 33554432>(name);
    }

    /// @brief Побайтовое копирование в цикле. Минимальный baseline, без
    ///        векторизации и предвыборки.
    using Naive = sc::SimpleScenario<memory_bench::copy_naive>;

    /// @brief Обёртка над @c std::memcpy — основной baseline для сравнения
    ///        с предлагаемыми реализациями.
    using Baseline = sc::SimpleScenario<memory_bench::copy_memcpy>;

    /// @brief Копирование малых диапазонов (@c <= 16 байт) перекрывающимися
    ///        записями.
    using Small = sc::SimpleScenario<memory_bench::copy_small_overlapping>;

    /// @brief Копирование 64-битными словами с побайтовым хвостом.
    using Words64 = sc::SimpleScenario<memory_bench::copy_words64>;

#if defined(__x86_64__) || defined(_M_X64)

    /// @brief SSE2 128-битное копирование, 4-кратное развёртывание.
    using SSE2 = sc::SimpleScenario<memory_bench::copy_sse2>;

    /// @brief AVX2 + предвыборка для диапазонов ≥ 1024 байт; иначе обычный AVX2.
    using Prefetch = sc::AVX2PrefetchAbove<1024>;

    /// @brief AVX2 с невременными (streaming) записями, обходящими кэш.
    using Stream = sc::SimpleScenario<memory_bench::copy_avx2_stream>;

    /// @brief libc на краях, SSE2 на выровненном теле.
    using MemcpyEdgesSSEBody = sc::AlignTarget<Baseline, SSE2, Baseline, 16>;

    /// @brief libc на краях, AVX2/prefetch на выровненном теле.
    using MemcpyEdgesAVXBody = sc::AlignTarget<Baseline, Prefetch, Baseline, 32>;

    /// @brief SSE2 на краях, libc на теле.
    using SSEEdgesMemcpyBody = sc::AlignTarget<SSE2, Baseline, SSE2, 16>;

    /// @brief AVX2/prefetch на краях, libc на теле.
    using AVXEdgesMemcpyBody = sc::AlignTarget<Prefetch, Baseline, Prefetch, 32>;

    /// @brief libc для коротких пакетов (< 256 байт), выровненный
    ///        AVX2-prefetch для длинных.
    using ComposedPrefetch = sc::ShortFallback<
        Baseline, 256, sc::AlignTarget<Baseline, Prefetch, Baseline, 32> >;

    /// @brief libc для коротких пакетов (< 256 байт), выровненный
    ///        AVX2-streaming для длинных.
    using ComposedStream = sc::ShortFallback<
        Baseline, 256, sc::AlignTarget<Baseline, Stream, Baseline, 32> >;

    /// @brief libc для коротких пакетов (< 64 байт), выровненный SSE2 для длинных.
    using ComposedSSE =
    sc::ShortFallback<Baseline, 64,
        sc::AlignTarget<Baseline, SSE2, Baseline, 16> >;

#endif

    /**
     * @brief Регистрирует все доступные сценарии в выбранном режиме.
     *
     * @details Набор сценариев зависит от поддержки процессора: базовые
     *          сценарии регистрируются всегда, x86-сценарии — только при
     *          поддержке соответствующих инструкций.
     *
     * @tparam Cold При @c true регистрируются холодные варианты имён.
     */
    template<bool Cold>
    void RegisterAll() {
        RegisterScenarioBothH<Naive, Cold>("Naive");
        RegisterScenarioBothH<Baseline, Cold>("Memcpy");
        RegisterScenarioBothH<Small, Cold>("Small");
        RegisterScenarioBothH<Words64, Cold>("Words64");

#if ((defined(__x86_64__) || defined(_M_X64)) && (defined(__GNUC__) || defined(__clang__)))
        if (__builtin_cpu_supports("avx2")) {
            RegisterScenarioBothH<sc::VioletCopy, Cold>("VioletCopy");
            RegisterScenarioBothH<ComposedPrefetch, Cold>("ComposedPrefetch");
            RegisterScenarioBothH<ComposedStream, Cold>("ComposedStream");
            RegisterScenarioBothH<MemcpyEdgesAVXBody, Cold>("MemcpyEdgesAVXBody");
            RegisterScenarioBothH<AVXEdgesMemcpyBody, Cold>("AVXEdgesMemcpyBody");
        }
        if (__builtin_cpu_supports("sse2")) {
            RegisterScenarioBothH<SSEEdgesMemcpyBody, Cold>("SSEEdgesMemcpyBody");
            RegisterScenarioBothH<ComposedSSE, Cold>("ComposedSSE");
            RegisterScenarioBothH<MemcpyEdgesSSEBody, Cold>("MemcpyEdgesSSEBody");
        }
#endif
    }
} // namespace

/**
 * @brief Регистрирует сценарии в Google Benchmark при старте процесса.
 *
 * @details
 * @c RegisteredScenarios вызывается один раз при статической инициализации. Все
 * регистрации через @c RegisterScenarioBothH добавляют бенчмарки с именами вида
 * @code BM_PacketScenario/<name>/h<HeaderLen>/p<P>@endcode.
 * Если переменная окружения @c MEMCOPY_CACHE_MODE равна @c "cold",
 * регистрируются холодные варианты с суффиксом @c /cold.
 *
 * @warning На не-x86 платформах (например, Apple Silicon) x86-блок
 *          исключён препроцессором, и регистрируются только базовые
 *          сценарии.
 */
static const bool RegisteredScenarios = [] {
    if (ColdModeRequested()) {
        RegisterAll<true>();
    } else {
        RegisterAll<false>();
    }
    return true;
}();

BENCHMARK_MAIN();
