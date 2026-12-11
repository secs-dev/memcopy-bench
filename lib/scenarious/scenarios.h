#pragma once

#include "lib/memory/copy/copy.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace memcopy_bench::scenarios {
    /**
     * @brief Сценарий копирования, передающий работу одному методу копирования.
     *
     * @details Сценарий представляет собой тип, у которого есть статический
     *          метод @c copy с сигнатурой
     *          <tt>void (void*, const void*, std::size_t)</tt>. Такой тип может
     *          использоваться как параметр шаблона бенчмарков и как дочерний
     *          сценарий в композициях (например, в @c ShortFallback или
     *          @c AlignScenario) без создания объектов.
     *
     * @details Параметр @p CopyMethod задаётся на этапе компиляции как
     *          функция с сигнатурой
     *          <tt>void* (void*, const void*, std::size_t)</tt>. При вызове
     *          @c copy с ненулевой длиной @p CopyMethod вызывается с теми же
     *          аргументами.
     *
     * @tparam CopyMethod Функция копирования с сигнатурой
     *                    <tt>void* (void*, const void*, std::size_t)</tt>.
     */
    template<auto CopyMethod>
    struct SimpleScenario {
        /**
         * @brief Передаёт копирование функции @p CopyMethod.
         *
         * @details При @p length @c == @c 0 функция ничего не делает и не
         *          вызывает @p CopyMethod. При @p length @c > @c 0 вызывает
         *          @p CopyMethod с переданными указателями и длиной.
         *
         * @param dst    Указатель на буфер назначения.
         * @param src    Указатель на исходный буфер.
         * @param length Количество байт для копирования. @p dst и @p src
         *               не должны пересекаться.
         */
        static void copy(void *dst, const void *src, std::size_t length) {
            if (length != 0) {
                CopyMethod(dst, src, length);
            }
        }
    };

    namespace detail {
        /**
         * @brief Внутренний шаблон сценария, разделяющий диапазон на три части
         *        по границе выравнивания.
         *
         * @details Структура используется как базовый класс для @c AlignSource и
         *          @c AlignTarget, которые различаются только тем, выравнивается
         *          ли указатель на источник (@p AlignSourcePointer @c == @c true)
         *          или указатель на приёмник (@p AlignSourcePointer @c ==
         *          @c false).
         *
         * @details Метод @c copy делит диапазон длины @p length на три
         *          последовательные части:
         *          - @c head — байты от начала диапазона до ближайшей границы
         *            @p Alignment (длина от 0 до @p Alignment @c - @c 1);
         *          - @c body — байты от границы @p Alignment до последней позиции,
         *            кратной @p Alignment (длина кратна @p Alignment, может быть 0);
         *          - @c tail — оставшиеся байты после @c body (длина от 0 до
         *            @p Alignment @c - @c 1).
         *
         * @details Каждая из трёх частей копируется своим сценарием:
         *          @p HeadScenario, @p BodyScenario и @p TailScenario
         *          соответственно. Части с нулевой длиной не передаются
         *          соответствующим сценариям.
         *
         * @details Параметр шаблона @p Alignment задаёт гранулярность выравнивания
         *          и должен быть больше нуля; это проверяется @c static_assert.
         *
         * @tparam HeadScenario       Сценарий, копирующий часть @c head.
         * @tparam BodyScenario       Сценарий, копирующий часть @c body.
         * @tparam TailScenario       Сценарий, копирующий часть @c tail.
         * @tparam Alignment          Гранулярность выравнивания в байтах
         *                            (@c Alignment @c > @c 0).
         * @tparam AlignSourcePointer При @c true выравнивается указатель на
         *                            источник, при @c false — указатель на
         *                            приёмник.
         */
        template<class HeadScenario, class BodyScenario, class TailScenario,
            std::size_t Alignment, bool AlignSourcePointer>
        struct AlignScenario {
            static_assert(Alignment > 0, "Alignment must be positive");

            /**
             * @brief Копирует диапазон, разделяя его по границе выравнивания.
             *
             * @details При @p length @c == @c 0 функция ничего не делает. Иначе
             *          вычисляются:
             *          - @c offset — остаток от деления адреса выравниваемого
             *            указателя на @p Alignment;
             *          - @c prefix — количество байт до ближайшей границы
             *            @p Alignment (0, если адрес уже выровнен);
             *          - @c head — длина части до границы, не превышающая
             *            @p length;
             *          - @c body — длина части от границы, кратная @p Alignment;
             *          - @c tail — длина оставшейся части после @c body.
             *
             * @details Далее последовательно вызываются:
             *          - @p HeadScenario::copy для первых @c head байт;
             *          - @p BodyScenario::copy для @c body байт, начиная со
             *            смещения @c head;
             *          - @p TailScenario::copy для @c tail байт, начиная со
             *            смещения @c head @c + @c body.
             *
             * @details Части с нулевой длиной пропускаются.
             *
             * @param dst    Указатель на буфер назначения.
             * @param src    Указатель на исходный буфер.
             * @param length Количество байт для копирования. @p dst и @p src
             *               не должны пересекаться.
             */
            static void copy(void *dst, const void *src, std::size_t length) {
                if (length == 0) {
                    return;
                }

                auto *target = static_cast<std::byte *>(dst);
                const auto *source = static_cast<const std::byte *>(src);
                const void *aligned_pointer = AlignSourcePointer ? src : dst;
                const auto offset =
                        reinterpret_cast<std::uintptr_t>(aligned_pointer) % Alignment;
                const std::size_t prefix = offset == 0 ? 0 : Alignment - offset;
                const std::size_t head = std::min(length, prefix);
                const std::size_t remaining = length - head;
                const std::size_t body = remaining - remaining % Alignment;
                const std::size_t tail = remaining - body;

                if (head != 0) {
                    HeadScenario::copy(target, source, head);
                }
                if (body != 0) {
                    BodyScenario::copy(target + head, source + head, body);
                }
                if (tail != 0) {
                    TailScenario::copy(target + head + body, source + head + body, tail);
                }
            }
        };
    } // namespace detail

    /**
     * @brief Сценарий копирования, выравнивающий указатель на источник.
     *
     * @details Структура является наследником @c detail::AlignScenario с
     *          параметром @c AlignSourcePointer @c == @c true. Метод @c copy
     *          делит диапазон на три части — @c head, @c body и @c tail — так,
     *          чтобы часть @c body начиналась с адреса источника, кратного
     *          @p Alignment. Длина части @c body кратна @p Alignment.
     *
     * @details Выравнивание указателя на приёмник не выполняется: адрес
     *          @p dst в части @c body может быть произвольным. Дочерние
     *          сценарии (@p HeadScenario, @p BodyScenario, @p TailScenario)
     *          получают свои диапазоны и могут, в свою очередь, делить их
     *          повторно — например, чтобы выровнять указатель на приёмник
     *          внутри части @c body.
     *
     * @tparam HeadScenario Сценарий, копирующий часть @c head.
     * @tparam BodyScenario Сценарий, копирующий часть @c body, начинающуюся
     *                      с адреса источника, кратного @p Alignment.
     * @tparam TailScenario Сценарий, копирующий часть @c tail.
     * @tparam Alignment    Гранулярность выравнивания в байтах
     *                      (@c Alignment @c > @c 0).
     */
    template<class HeadScenario, class BodyScenario, class TailScenario,
        std::size_t Alignment>
    struct AlignSource : detail::AlignScenario<HeadScenario, BodyScenario,
                TailScenario, Alignment, true> {
    };

    /**
     * @brief Сценарий копирования, выравнивающий указатель на приёмник.
     *
     * @details Структура является наследником @c detail::AlignScenario с
     *          параметром @c AlignSourcePointer @c == @c false. Метод @c copy
     *          делит диапазон на три части — @c head, @c body и @c tail — так,
     *          чтобы часть @c body начиналась с адреса приёмника, кратного
     *          @p Alignment. Длина части @c body кратна @p Alignment.
     *
     * @details Выравнивание указателя на источник не выполняется: адрес
     *          @p src в части @c body может быть произвольным. Дочерние
     *          сценарии (@p HeadScenario, @p BodyScenario, @p TailScenario)
     *          получают свои диапазоны и могут, в свою очередь, делить их
     *          повторно — например, чтобы выровнять указатель на источник
     *          внутри части @c body.
     *
     * @tparam HeadScenario Сценарий, копирующий часть @c head.
     * @tparam BodyScenario Сценарий, копирующий часть @c body, начинающуюся
     *                      с адреса приёмника, кратного @p Alignment.
     * @tparam TailScenario Сценарий, копирующий часть @c tail.
     * @tparam Alignment    Гранулярность выравнивания в байтах
     *                      (@c Alignment @c > @c 0).
     */
    template<class HeadScenario, class BodyScenario, class TailScenario,
        std::size_t Alignment>
    struct AlignTarget : detail::AlignScenario<HeadScenario, BodyScenario,
                TailScenario, Alignment, false> {
    };

    /**
     * @brief Сценарий копирования, выбирающий один из двух дочерних сценариев
     *        по длине диапазона.
     *
     * @details Если длина диапазона строго меньше @p Threshold, вызывается
     *          @p ShortScenario; иначе вызывается @p LongScenario. Значение,
     *          равное @p Threshold, относится к @p LongScenario.
     *
     * @details Длина, на которую опирается выбор, — это длина диапазона,
     *          полученного данным сценарием. В композициях эта длина может
     *          быть длиной части @c body родительского сценария, а не длиной
     *          исходного диапазона. Поэтому порядок вложения сценариев
     *          влияет на то, какая длина будет сравниваться с @p Threshold.
     *
     * @tparam ShortScenario Сценарий, вызываемый при длине меньше @p Threshold.
     * @tparam Threshold     Пороговое значение длины в байтах.
     * @tparam LongScenario  Сценарий, вызываемый при длине не меньше
     *                       @p Threshold.
     */
    template<class ShortScenario, std::size_t Threshold, class LongScenario>
    struct ShortFallback {
        /**
         * @brief Передаёт копирование одному из дочерних сценариев в
         *        зависимости от длины диапазона.
         *
         * @details При @p length @c == @c 0 функция ничего не делает. При
         *          @p length @c < @p Threshold вызывает
         *          @p ShortScenario::copy; иначе вызывает
         *          @p LongScenario::copy. В обоих случаях дочернему сценарию
         *          передаются те же указатели и длина, что получены данной
         *          функцией.
         *
         * @param dst    Указатель на буфер назначения.
         * @param src    Указатель на исходный буфер.
         * @param length Количество байт для копирования. @p dst и @p src
         *               не должны пересекаться.
         */
        static void copy(void *dst, const void *src, std::size_t length) {
            if (length == 0) {
                return;
            }
            if (length < Threshold) {
                ShortScenario::copy(dst, src, length);
            } else {
                LongScenario::copy(dst, src, length);
            }
        }
    };

#if defined(__x86_64__) || defined(_M_X64)
    /**
     * @brief Сценарий копирования, выбирающий между двумя реализациями AVX2
     *        по длине диапазона.
     *
     * @details Если длина диапазона больше либо равна @p MinLength, вызывается
     *          @c memory_bench::copy_avx2_prefetch; иначе вызывается
     *          @c memory_bench::copy_avx2. Значение, равное @p MinLength,
     *          относится к ветви с предвыборкой, поэтому @p MinLength задаёт
     *          минимальную длину, начиная с которой используется копирование
     *          с предвыборкой.
     *
     * @details Обе реализации уже содержат собственную развёртку в четыре
     *          вектора и обработку остатка, поэтому сценарий не выполняет
     *          дополнительного разделения диапазона: весь диапазон целиком
     *          передаётся выбранной функции.
     *
     * @details Структура доступна только при определённой архитектуре:
     *          определение находится под условием
     *          <tt>defined(__x86_64__) @c || @c defined(_M_X64)</tt>, так как
     *          использует инструкции AVX2.
     *
     * @details Проверка поддержки AVX2 во время выполнения не выполняется:
     *          ответственность за то, что процессор поддерживает AVX2, лежит
     *          на вызывающем коде.
     *
     * @tparam MinLength Минимальная длина диапазона в байтах, начиная с
     *                   которой используется реализация с предвыборкой.
     */
    template<std::size_t MinLength>
    struct AVX2PrefetchAbove {
        static void copy(void *dst, const void *src, std::size_t length) {
            if (length == 0) {
                return;
            }
            if (length >= MinLength) {
                memory_bench::copy_avx2_prefetch(dst, src, length);
            } else {
                memory_bench::copy_avx2(dst, src, length);
            }
        }
    };

    /**
     * @brief Составной сценарий, выбирающий метод копирования по длине
     *        диапазона.
     *
     * @details Сценарий представляет собой цепочку вложенных
     *          @c ShortFallback, каждый из которых сравнивает длину
     *          диапазона с собственным пороговым значением и передаёт
     *          копирование одному из двух дочерних сценариев. В результате
     *          длина диапазона разбивается на интервалы, каждому из которых
     *          соответствует один метод копирования:
     *          - [0; 128) — @c memory_bench::copy_memcpy;
     *          - [128; 513) — @c memory_bench::copy_avx2_unrolled_small;
     *          - [513; 32768) — @c memory_bench::copy_memcpy;
     *          - [32768; 65537) —
     *            @c memory_bench::copy_avx2_aligned_temporal_t0;
     *          - [65537; 2097152) — @c memory_bench::copy_memcpy;
     *          - [2097152; 4194305) —
     *            @c memory_bench::copy_avx2_aligned_temporal_t0;
     *          - [4194305; +∞) — @c memory_bench::copy_memcpy.
     *
     * @details Границы интервалов заданы явно в определении типа. Сценарий не
     *          выполняет проверок и не переключает методы во время
     *          выполнения: каждое решение принимается на этапе компиляции на
     *          основе длины.
     *
     * @details Сценарий доступен только при определённой архитектуре:
     *          определение находится под условием
     *          <tt>defined(__x86_64__) @c || @c defined(_M_X64)</tt>, так как
     *          использует реализации на основе AVX2.
     *
     * @details Проверка поддержки AVX2 во время выполнения не выполняется:
     *          ответственность за то, что процессор поддерживает AVX2, лежит
     *          на вызывающем коде.
     */
    using VioletCopy = ShortFallback<
        SimpleScenario<memory_bench::copy_memcpy>, 128,
        ShortFallback<
            SimpleScenario<memory_bench::copy_avx2_unrolled_small>, 513,
            ShortFallback<
                SimpleScenario<memory_bench::copy_memcpy>, 32768,
                ShortFallback<
                    SimpleScenario<memory_bench::copy_avx2_aligned_temporal_t0>,
                    65537,
                    ShortFallback<
                        SimpleScenario<memory_bench::copy_memcpy>, 2097152,
                        ShortFallback<
                            SimpleScenario<
                                memory_bench::copy_avx2_aligned_temporal_t0>,
                            4194305,
                            SimpleScenario<memory_bench::copy_memcpy> > > > > > >;
#endif
} // namespace memcopy_bench::scenarios
