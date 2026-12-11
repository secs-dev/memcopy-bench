#include "lib/buffers/abstract_buffer.hpp"
#include "lib/memory/copy/copy.h"
#include "lib/memory/memcpy.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <benchmark/benchmark.h>

namespace {
    /**
   * @brief Формирует детерминированную последовательность байт заданной длины.
   *
   * @details Функция создаёт вектор из @p size байт, содержимое которого
   *          заполняется значениями линейного конгруэнтного генератора
   *          с параметрами: начальное состояние — @c 0xC0FFEE, множитель —
   *          @c 1664525, приращение — @c 1013904223, модуль — 2^32
   *          (переполнение @c std::uint32_t происходит по этому модулю
   *          автоматически).
   *
   * @details На каждой итерации состояние обновляется по формуле
   *          <tt>state = state * 1664525 + 1013904223</tt>, после чего
   *          очередной байт результата берётся как старший байт состояния:
   *          <tt>state >> 24</tt>.
   *
   * @details При одинаковом значении @p size последовательность байт
   *          совпадает между вызовами функции и между запусками программы.
   *
   * @param size Длина формируемой последовательности в байтах.
   * @return Вектор из @p size байт со сгенерированными значениями.
   */
    std::vector<std::byte> MakeInput(std::size_t size) {
        std::vector<std::byte> input(size);
        std::uint32_t state = 0xC0FFEEu;
        for (std::byte &value: input) {
            state = state * 1664525u + 1013904223u;
            value = static_cast<std::byte>(state >> 24);
        }
        return input;
    }

    /**
     * @brief Копирование буфера заданного размера выбранным
     *        методом.
     *
     * @details Функция вызывается фреймворком Google Benchmark и замеряет
     *          время вокруг цикла @c for @c (auto @c _ @c : @c state).
     *          Размер буфера берётся из @c state.range(0).
     *
     * @details До начала замера создаются два вектора: @c source,
     *          заполненный функцией @c MakeInput, и @c destination того же
     *          размера. Оба вектора создаются один раз и переиспользуются
     *          на всех итерациях цикла.
     *
     * @details На каждой итерации вызывается функция @p CopyFn с указателями
     *          на данные векторов и размером буфера. Вызовы
     *          @c benchmark::DoNotOptimize и @c benchmark::ClobberMemory
     *          предотвращают удаление вызова компилятором и переупорядочивание
     *          обращений к памяти между итерациями.
     *
     * @details По завершении цикла в @c state.SetBytesProcessed передаётся
     *          произведение числа итераций на размер буфера.
     *
     * @tparam CopyFn Функция копирования с сигнатурой
     *                <tt>void* (void*, const void*, std::size_t)</tt>.
     *
     * @param state Состояние Google Benchmark: номер диапазона, счётчик
     *              итераций, счётчик обработанных байт.
     */
    template<auto CopyFn>
    void BM_Copy(benchmark::State &state) {
        const auto size = static_cast<std::size_t>(state.range(0));
        const std::vector<std::byte> source = MakeInput(size);
        std::vector<std::byte> destination(size);

        for (auto _: state) {
            CopyFn(destination.data(), source.data(), size);
            benchmark::DoNotOptimize(destination.data());
            benchmark::ClobberMemory();
        }

        state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                                static_cast<std::int64_t>(size));
    }

    /**
     * @brief Копирование буфера фиксированного размера,
     *        известного на этапе компиляции.
     *
     * @details Функция вызывается фреймворком Google Benchmark и замеряет
     *          время вокруг цикла @c for @c (auto @c _ @c : @c state).
     *          Размер буфера задаётся параметром шаблона @p Len и не зависит
     *          от номера диапазона, который передаётся через @c state.range(0).
     *
     * @details До начала замера создаются два вектора: @c source,
     *          заполненный функцией @c MakeInput, и @c destination того же
     *          размера. Оба вектора создаются один раз и переиспользуются
     *          на всех итерациях цикла.
     *
     * @details На каждой итерации вызывается функция @p CopyFn с указателями
     *          на данные векторов и размером буфера. Вызовы
     *          @c benchmark::DoNotOptimize и @c benchmark::ClobberMemory
     *          предотвращают удаление вызова компилятором и переупорядочивание
     *          обращений к памяти между итерациями.
     *
     * @details По завершении цикла в @c state.SetBytesProcessed передаётся
     *          произведение числа итераций на размер буфера.
     *
     * @tparam CopyFn Функция копирования с сигнатурой
     *                <tt>void* (void*, const void*, std::size_t)</tt>.
     * @tparam Len    Размер буфера в байтах, известный на этапе компиляции.
     *
     * @param state Состояние Google Benchmark: счётчик итераций, счётчик
     *              обработанных байт.
     */
    template<auto CopyFn, size_t Len>
    void BM_CopyFixed(benchmark::State &state) {
        const auto size = static_cast<std::size_t>(Len);
        const std::vector<std::byte> source = MakeInput(size);
        std::vector<std::byte> destination(size);

        for (auto _: state) {
            CopyFn(destination.data(), source.data(), size);
            benchmark::DoNotOptimize(destination.data());
            benchmark::ClobberMemory();
        }

        state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                                static_cast<std::int64_t>(size));
    }

    /**
     * @brief Извлечение заголовка пакета и копирование
     *        полезной нагрузки выбранным методом.
     *
     * @details Функция вызывается фреймворком Google Benchmark и замеряет
     *          время вокруг цикла @c for @c (auto @c _ @c : @c state).
     *          Размеры заголовка и полезной нагрузки задаются параметрами
     *          шаблона @p HeaderLen и @p PayloadLen.
     *
     * @details До начала замера создаются: @c header (хранилище заголовка,
     *          тип @c AbstractHeader), @c source длиной
     *          @p HeaderLen @c + @p PayloadLen, заполненный функцией
     *          @c MakeInput, и @c destination длиной @p PayloadLen. Все три
     *          объекта создаются один раз и переиспользуются на всех
     *          итерациях цикла.
     *
     * @details На каждой итерации вызывается статический метод
     *          @c Packet::stripHeader, который копирует первые
     *          @p HeaderLen байт из @c source в @c header и возвращает
     *          указатель на полезную нагрузку внутри @c source. Если метод
     *          возвращает @c nullptr, бенчмарк завершается через
     *          @c state.SkipWithError. Иначе вызывается функция @p CopyFn,
     *          которая копирует полезную нагрузку в @c destination.
     *
     * @details Вызовы @c benchmark::DoNotOptimize и @c benchmark::ClobberMemory
     *          предотвращают удаление вызовов компилятором и переупорядочивание
     *          обращений к памяти между итерациями.
     *
     * @details По завершении цикла в @c state.SetBytesProcessed передаётся
     *          произведение числа итераций на сумму @p HeaderLen @c + @p PayloadLen.
     *
     * @tparam CopyFn     Функция копирования с сигнатурой
     *                    <tt>void* (void*, const void*, std::size_t)</tt>.
     * @tparam HeaderLen  Размер заголовка пакета в байтах, известный на
     *                    этапе компиляции.
     * @tparam PayloadLen Размер полезной нагрузки пакета в байтах,
     *                    известный на этапе компиляции.
     *
     * @param state Состояние Google Benchmark: счётчик итераций, счётчик
     *              обработанных байт.
     */
    template<auto CopyFn, std::size_t HeaderLen, std::size_t PayloadLen>
    void BM_CopyPacket(benchmark::State &state) {
        using Packet = buffers::abstract_buffer::AbstractPacket<HeaderLen, PayloadLen>;
        typename Packet::AbstractHeader header;
        const std::vector<std::byte> source = MakeInput(HeaderLen + PayloadLen);
        std::vector<std::byte> destination(PayloadLen);

        for (auto _: state) {
            const auto *payload =
                    Packet::stripHeader(source.data(), source.size(), header);

            if (payload == nullptr) {
                state.SkipWithError("Failed to strip the packet header");
                return;
            }

            CopyFn(destination.data(), payload, PayloadLen);
            benchmark::DoNotOptimize(header);
            benchmark::DoNotOptimize(destination.data());
            benchmark::ClobberMemory();
        }

        state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                                static_cast<std::int64_t>(HeaderLen + PayloadLen));
    }

    /**
     * @brief Обёртка над @c memory_bench::copy_naive с сигнатурой, пригодной
     *        для передачи в шаблонные бенчмарки.
     *
     * @details Функция вызывает @c memory_bench::copy_naive с теми же
     *          аргументами и возвращает её результат. Обертка необходима
     *          для использования @c copy_naive в качестве аргумента шаблона
     *          @c CopyFn в @c BM_Copy, @c BM_CopyFixed и @c BM_CopyPacket
     *          наравне с остальными методами копирования.
     *
     * @param d Указатель на буфер назначения.
     * @param s Указатель на исходный буфер.
     * @param n Количество байт для копирования.
     * @return Указатель @p d.
     */
    inline void *CopyNaiveWrapper(void *d, const void *s, std::size_t n) {
        return memory_bench::copy_naive(d, s, n);
    }
} // namespace

/**
 * @brief Регистрирует бенчмарк копирования с динамическим размером буфера.
 *
 * @details Создаёт в Google Benchmark запись с именем @p name, которая
 *          запускает @c BM_Copy<Fn>. Диапазон размеров задаётся методами
 *          @c RangeMultiplier(4) и @c Range(64, @c 64 @c << @c 20), то есть
 *          размеры буфера начинаются с 64 байт, увеличиваются в 4 раза
 *          и заканчиваются на 64 МиБ (2^26 байт).
 *
 * @tparam Fn Функция копирования с сигнатурой
 *            <tt>void* (void*, const void*, std::size_t)</tt>.
 *
 * @param name Имя бенчмарка, под которым он регистрируется.
 */
template<auto Fn>
void RegisterBMCopy(const char *name) {
    benchmark::RegisterBenchmark(name, BM_Copy<Fn>)
            ->RangeMultiplier(4)
            ->Range(64, 64 << 20);
}

/**
 * @brief Регистрирует бенчмарк копирования с фиксированным размером
 *        буфера и рекурсивно переходит к следующему размеру.
 *
 * @details Создаёт в Google Benchmark запись с именем
 *          <tt>name/Cur</tt>, которая запускает <tt>BM_CopyFixed<Fn, Cur></tt>.
 *          Затем, если выполнено условие <tt>Cur *  Mult <=  Max</tt>,
 *          рекурсивно вызывает себя с параметром <tt>Cur * Mult</tt>.
 *          Рекурсия завершается, когда очередной размер превысил бы @p Max.
 *
 * @details Все параметры, кроме @p name, заданы на этапе компиляции,
 *          поэтому каждый размер порождает отдельную специализацию
 *          шаблона @c BM_CopyFixed.
 *
 * @tparam Fn  Функция копирования с сигнатурой
 *             <tt>void* (void*, const void*, std::size_t)</tt>.
 * @tparam Cur Текущий размер буфера в байтах.
 * @tparam Max Верхняя граница размера буфера в байтах.
 * @tparam Mult Множитель, на который увеличивается размер на каждом шаге.
 *
 * @param name Базовое имя бенчмарка; к нему добавляется суффикс
 *             <tt>/Cur</tt>.
 */
template<auto Fn, std::size_t Cur, std::size_t Max, std::size_t Mult>
void RegisterBMCopyFixed(const char *name) {
    std::string full_name = std::string(name) + "/" + std::to_string(Cur);
    benchmark::RegisterBenchmark(full_name.c_str(), BM_CopyFixed<Fn, Cur>);
    if constexpr (Cur * Mult <= Max) {
        RegisterBMCopyFixed<Fn, Cur * Mult, Max, Mult>(name);
    }
}

/**
 * @brief Регистрирует бенчмарки копирования для всего набора фиксированных
 *        размеров буфера.
 *
 * @details Вызывает @c RegisterBMCopyFixed с начальным размером 64 байта,
 *          верхней границей 64 МБ (2^26 байт) и множителем 4. В
 *          результате регистрируется набор бенчмарков с размерами
 *          64, 256, 1024, … , 2^26 байт.
 *
 * @tparam Fn Функция копирования с сигнатурой
 *            <tt>void* (void*, const void*, std::size_t)</tt>.
 *
 * @param name Базовое имя; к нему добавляется суффикс с размером.
 */
template<auto Fn>
void RegisterAllBMCopyFixed(const char *name) {
    RegisterBMCopyFixed<Fn, 64, 64 << 20, 4>(name);
}

/**
 * @brief Регистрирует по одному бенчмарку на каждый размер полезной
 *        нагрузки при фиксированном размере заголовка.
 *
 * @details Для каждого значения из пакета @p PayloadLens создаёт в
 *          Google Benchmark запись с именем
 *          <tt>name/HeaderLen/PayloadLen</tt>, которая запускает
 *          <tt>BM_CopyPacket<Fn, HeaderLen, PayloadLen></tt>. Регистрация
 *          выполняется свёрткой по оператору запятая (fold expression).
 *
 * @tparam Fn          Функция копирования с сигнатурой
 *                     <tt>void* (void*, const void*, std::size_t)</tt>.
 * @tparam HeaderLen   Размер заголовка пакета в байтах.
 * @tparam PayloadLens Набор размеров полезной нагрузки в байтах.
 *
 * @param name Базовое имя; к нему добавляются суффиксы с размерами
 *             заголовка и полезной нагрузки.
 */
template<auto Fn, std::size_t HeaderLen, std::size_t... PayloadLens>
void RegisterBMCopyPacket(const char *name) {
    const std::string prefix =
            std::string(name) + "/" + std::to_string(HeaderLen) + "/";
    (benchmark::RegisterBenchmark(
            (prefix + std::to_string(PayloadLens)).c_str(),
            BM_CopyPacket<Fn, HeaderLen, PayloadLens>),
        ...);
}

/**
 * @brief Регистрирует в Google Benchmark базовый набор бенчмарков
 *        копирования с динамическим размером буфера.
 *
 * @details Переменная инициализируется немедленно вызываемой лямбдой,
 *          которая выполняется один раз при статической инициализации
 *          модуля. Внутри лямбды вызывается функция @c RegisterBMCopy
 *          для шести методов копирования:
 *          - @c CopyWithMemcpy (под именем @c BM_Memcpy);
 *          - @c CopyNaiveWrapper (под именем @c BM_CopyNaive);
 *          - @c copy_duff (под именем @c BM_CopyDuff);
 *          - @c copy_words64 (под именем @c BM_CopyWords64);
 *          - @c copy_words64_unrolled4 (под именем
 *            @c BM_CopyWords64Unrolled4);
 *          - @c copy_small_overlapping (под именем
 *            @c BM_CopySmallOverlapping).
 *
 * @details Каждый вызов @c RegisterBMCopy создаёт один бенчмарк, который
 *          прогоняется на диапазоне размеров от 64 байт до 64 МиБ с
 *          множителем 4. Методы, требующие инструкций x86 (SSE2, AVX2,
 *          @c rep @c movsb и @c rep @c movsq), в этой переменной не
 *          регистрируются; они добавляются отдельными лямбдами под
 *          условной компиляцией.
 *
 * @details Значение переменной не используется по существу: важен только
 *          побочный эффект инициализации. Тип @c bool и возврат
 *          @c true выбраны так, чтобы инициализация не удалялась
 *          компилятором.
 *
 * @note Порядок вызовов @c RegisterBMCopy определяет порядок, в котором
 *       бенчмарки попадают в общий список Google Benchmark. Имена
 *       задаются явно и совпадают с ожидаемыми фильтрами
 *       <tt>--benchmark_filter</tt>.
 */
static const bool Registered = [] {
    RegisterBMCopy<memcopy_bench::memory::CopyWithMemcpy>("BM_Memcpy");
    RegisterBMCopy<CopyNaiveWrapper>("BM_CopyNaive");
    RegisterBMCopy<memory_bench::copy_duff>("BM_CopyDuff");
    RegisterBMCopy<memory_bench::copy_words64>("BM_CopyWords64");
    RegisterBMCopy<memory_bench::copy_words64_unrolled4>(
        "BM_CopyWords64Unrolled4");
    RegisterBMCopy<memory_bench::copy_small_overlapping>(
        "BM_CopySmallOverlapping");
    return true;
}();

/**
 * @brief Регистрирует в Google Benchmark базовый набор бенчмарков
 *        копирования с фиксированным размером буфера.
 *
 * @details Переменная инициализируется немедленно вызываемой лямбдой,
 *          которая выполняется один раз при статической инициализации
 *          модуля. Внутри лямбды вызывается функция
 *          @c RegisterAllBMCopyFixed для шести методов копирования:
 *          - @c CopyWithMemcpy (под именем @c BM_Memcpy_Fixed);
 *          - @c CopyNaiveWrapper (под именем @c BM_CopyNaive_Fixed);
 *          - @c copy_duff (под именем @c BM_CopyDuff_Fixed);
 *          - @c copy_words64 (под именем @c BM_CopyWords64_Fixed);
 *          - @c copy_words64_unrolled4 (под именем
 *            @c BM_CopyWords64Unrolled4_Fixed);
 *          - @c copy_small_overlapping (под именем
 *            @c BM_CopySmallOverlapping_Fixed).
 *
 * @details Каждый вызов @c RegisterAllBMCopyFixed создаёт набор
 *          бенчмарков с размерами 64, 256, 1024, ..., 2^26 байт, где
 *          каждый размер порождает отдельную специализацию шаблона.
 *          Методы, требующие инструкций x86, в этой переменной не
 *          регистрируются; они добавляются отдельной лямбдой под
 *          условной компиляцией.
 *
 * @details Значение переменной не используется по существу: важен только
 *          побочный эффект инициализации. Тип @c bool и возврат
 *          @c true выбраны так, чтобы инициализация не удалялась
 *          компилятором.
 */
static const bool RegisteredFixed = [] {
    RegisterAllBMCopyFixed<memcopy_bench::memory::CopyWithMemcpy>(
        "BM_Memcpy_Fixed");
    RegisterAllBMCopyFixed<CopyNaiveWrapper>("BM_CopyNaive_Fixed");
    RegisterAllBMCopyFixed<memory_bench::copy_duff>("BM_CopyDuff_Fixed");
    RegisterAllBMCopyFixed<memory_bench::copy_words64>("BM_CopyWords64_Fixed");
    RegisterAllBMCopyFixed<memory_bench::copy_words64_unrolled4>(
        "BM_CopyWords64Unrolled4_Fixed");
    RegisterAllBMCopyFixed<memory_bench::copy_small_overlapping>(
        "BM_CopySmallOverlapping_Fixed");
    return true;
}();

/**
 * @brief Регистрирует в Google Benchmark бенчмарки копирования полезной
 *        нагрузки пакета с фиксированными размерами.
 *
 * @details Переменная инициализируется немедленно вызываемой лямбдой,
 *          которая выполняется один раз при статической инициализации
 *          модуля. Внутри лямбды вызывается функция
 *          @c RegisterBMCopyPacket для двух методов копирования:
 *          - @c CopyWithMemcpy (под именем @c BM_CopyPacket_Memcpy);
 *          - @c CopyNaiveWrapper (под именем @c BM_CopyPacket_Naive).
 *
 * @details Для каждого метода регистрируются бенчмарки с размером
 *          заголовка 16 байт и размерами полезной нагрузки 64, 512 и
 *          1500 байт. Имена записей имеют вид
 *          <tt>name/HeaderLen/PayloadLen</tt>.
 *
 * @details Значение переменной не используется по существу: важен только
 *          побочный эффект инициализации. Тип @c bool и возврат
 *          @c true выбраны так, чтобы инициализация не удалялась
 *          компилятором.
 */
static const bool RegisteredFixedPackets = [] {
    RegisterBMCopyPacket<memcopy_bench::memory::CopyWithMemcpy, 16, 64, 512, 1500>(
        "BM_CopyPacket_Memcpy");
    RegisterBMCopyPacket<CopyNaiveWrapper, 16, 64, 512, 1500>(
        "BM_CopyPacket_Naive");
    return true;
}();

#if defined(__x86_64__) || defined(_M_X64)
/**
 * @brief Регистрирует в Google Benchmark набор бенчмарков копирования,
 *        использующих инструкции x86, с динамическим размером буфера.
 *
 * @details Переменная инициализируется немедленно вызываемой лямбдой,
 *          которая выполняется один раз при статической инициализации
 *          модуля. Внутри лямбды вызывается функция @c RegisterBMCopy
 *          для шести методов копирования:
 *          - @c copy_rep_movsb (под именем @c BM_CopyRepMovsb);
 *          - @c copy_rep_movsq (под именем @c BM_CopyRepMovsq);
 *          - @c copy_sse2 (под именем @c BM_CopySSE2);
 *          - @c copy_avx2 (под именем @c BM_CopyAVX2);
 *          - @c copy_avx2_stream (под именем @c BM_CopyAVX2Stream);
 *          - @c copy_avx2_prefetch (под именем @c BM_CopyAVX2Prefetch).
 *
 * @details Каждый вызов @c RegisterBMCopy создаёт бенчмарк с размерами
 *          буфера от 64 байт до 64 МиБ с множителем 4.
 *
 * @details Переменная определена под условием
 *          <tt>defined(__x86_64__) @c || @c defined(_M_X64)</tt>: методы
 *          @c copy_rep_movsb и @c copy_rep_movsq используют встроенный
 *          ассемблер, а @c copy_sse2, @c copy_avx2, @c copy_avx2_stream
 *          и @c copy_avx2_prefetch — соответствующие наборы инструкций
 *          x86, недоступные на других архитектурах.
 *
 * @details Проверка поддержки AVX2 во время выполнения в этой переменной
 *          не выполняется: регистрация происходит при наличии
 *          архитектуры x86_64, а не при наличии AVX2 на конкретном
 *          процессоре.
 *
 * @details Значение переменной не используется по существу: важен только
 *          побочный эффект инициализации. Тип @c bool и возврат
 *          @c true выбраны так, чтобы инициализация не удалялась
 *          компилятором.
 */
static const bool x86Registered = [] {
    RegisterBMCopy<memory_bench::copy_rep_movsb>("BM_CopyRepMovsb");
    RegisterBMCopy<memory_bench::copy_rep_movsq>("BM_CopyRepMovsq");
    RegisterBMCopy<memory_bench::copy_sse2>("BM_CopySSE2");
    RegisterBMCopy<memory_bench::copy_avx2>("BM_CopyAVX2");
    RegisterBMCopy<memory_bench::copy_avx2_stream>("BM_CopyAVX2Stream");
    RegisterBMCopy<memory_bench::copy_avx2_prefetch>("BM_CopyAVX2Prefetch");
    return true;
}();

/**
 * @brief Регистрирует в Google Benchmark набор бенчмарков копирования,
 *        использующих инструкции x86, с фиксированным размером буфера.
 *
 * @details Переменная инициализируется немедленно вызываемой лямбдой,
 *          которая выполняется один раз при статической инициализации
 *          модуля. Внутри лямбды вызывается функция
 *          @c RegisterAllBMCopyFixed для шести методов копирования:
 *          - @c copy_rep_movsb (под именем @c BM_CopyRepMovsb_Fixed);
 *          - @c copy_rep_movsq (под именем @c BM_CopyRepMovsq_Fixed);
 *          - @c copy_sse2 (под именем @c BM_CopySSE2_Fixed);
 *          - @c copy_avx2 (под именем @c BM_CopyAVX2_Fixed);
 *          - @c copy_avx2_stream (под именем
 *            @c BM_CopyAVX2Stream_Fixed);
 *          - @c copy_avx2_prefetch (под именем
 *            @c BM_CopyAVX2Prefetch_Fixed).
 *
 * @details Каждый вызов @c RegisterAllBMCopyFixed создаёт набор
 *          бенчмарков с размерами 64, 256, 1024, …, 2^26 байт.
 *
 * @details Переменная определена под условием
 *          <tt>defined(__x86_64__) @c || @c defined(_M_X64)</tt>: методы
 *          @c copy_rep_movsb и @c copy_rep_movsq используют встроенный
 *          ассемблер, а @c copy_sse2, @c copy_avx2, @c copy_avx2_stream
 *          и @c copy_avx2_prefetch — соответствующие наборы инструкций
 *          x86, недоступные на других архитектурах.
 *
 * @details Проверка поддержки AVX2 во время выполнения в этой переменной
 *          не выполняется: регистрация происходит при наличии
 *          архитектуры x86_64, а не при наличии AVX2 на конкретном
 *          процессоре.
 *
 * @details Значение переменной не используется по существу: важен только
 *          побочный эффект инициализации. Тип @c bool и возврат
 *          @c true выбраны так, чтобы инициализация не удалялась
 *          компилятором.
 */
static const bool x86RegisteredFixed = [] {
    RegisterAllBMCopyFixed<memory_bench::copy_rep_movsb>("BM_CopyRepMovsb_Fixed");
    RegisterAllBMCopyFixed<memory_bench::copy_rep_movsq>("BM_CopyRepMovsq_Fixed");
    RegisterAllBMCopyFixed<memory_bench::copy_sse2>("BM_CopySSE2_Fixed");
    RegisterAllBMCopyFixed<memory_bench::copy_avx2>("BM_CopyAVX2_Fixed");
    RegisterAllBMCopyFixed<memory_bench::copy_avx2_stream>(
        "BM_CopyAVX2Stream_Fixed");
    RegisterAllBMCopyFixed<memory_bench::copy_avx2_prefetch>(
        "BM_CopyAVX2Prefetch_Fixed");
    return true;
}();
#endif

BENCHMARK_MAIN();
