#ifndef MEMCP_BENCH_MEMORY_COPY_COPY_H
#define MEMCP_BENCH_MEMORY_COPY_COPY_H

#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif

namespace memory_bench {
    /**
     * @brief Копирование через стандартный @c std::memcpy — базовый эталон.
     *
     * @details Использует оптимизированную реализацию из libc: на большинстве
     *          платформ она сама выбирает путь по длине и выравниванию.
     *
     * @param dest Указатель на буфер назначения.
     * @param src  Указатель на исходный буфер.
     * @param len  Количество байт. @p dest и @p src не должны пересекаться.
     * @return @p dest.
     */
    inline void *copy_memcpy(void *dest, const void *src, size_t len) {
        return std::memcpy(dest, src, len);
    }

    /**
     * @brief Побайтовое копирование в цикле.
     *
     * @details Минимальный baseline без векторизации, развёртки и предвыборки.
     *          Компилятор может частично оптимизировать цикл, но на практике
     *          он в разы медленнее @c std::memcpy на средних и больших длинах.
     *
     * @param dest Указатель на буфер назначения.
     * @param src  Указатель на исходный буфер.
     * @param len  Количество байт; при @c len @c == @c 0 функция ничего не
     *             делает. @p dest и @p src не должны пересекаться.
     * @return @p dest.
     */
    inline void *copy_naive(void *dest, const void *src, size_t len) {
        auto *dest_b = static_cast<uint8_t *>(dest);
        const auto *src_b = static_cast<const uint8_t *>(src);
        while (len--) {
            *dest_b++ = *src_b++;
        }
        return dest;
    }

    /**
     * @brief Копирование с помощью метода Даффа (Duff's device).
     *
     * @details Развёртка @c switch/ @c do-while: значение @p len @c % @c 8
     *          определяет точку входа в развёрнутое тело, за счёт чего
     *          отдельный обработчик постфикса не нужен.
     *
     * @param dest Указатель на буфер назначения.
     * @param src  Указатель на исходный буфер.
     * @param len  Количество байт; при @c len @c == @c 0 функция ничего не
     *             делает. @p dest и @p src не должны пересекаться.
     * @return @p dest.
     */
    inline void *copy_duff(void *dest, const void *src, size_t len) {
        if (len == 0) {
            return dest;
        }
        auto *d = static_cast<uint8_t *>(dest);
        const auto *s = static_cast<const uint8_t *>(src);
        size_t n = (len + 7) / 8;
        switch (len % 8) {
            case 0:
                do {
                    *d++ = *s++;
                case 7:
                    *d++ = *s++;
                case 6:
                    *d++ = *s++;
                case 5:
                    *d++ = *s++;
                case 4:
                    *d++ = *s++;
                case 3:
                    *d++ = *s++;
                case 2:
                    *d++ = *s++;
                case 1:
                    *d++ = *s++;
                } while (--n > 0);
        }
        return dest;
    }

    /**
     * @brief Копирование 64-битными словами с побайтовым постфиксом.
     *
     * @details Основной цикл читает и пишет по 8 байт через @c memcpy в
     *          локальную переменную (это снимает UB при невыровненных
     *          указателях). Оставшиеся байты дописываются побайтово.
     *
     * @param dest Указатель на буфер назначения.
     * @param src  Указатель на исходный буфер.
     * @param len  Количество байт; при @c len @c == @c 0 функция ничего не
     *             делает. @p dest и @p src не должны пересекаться.
     * @return @p dest.
     */
    inline void *copy_words64(void *dest, const void *src, size_t len) {
        auto *d = static_cast<uint8_t *>(dest);
        const auto *s = static_cast<const uint8_t *>(src);

        while (len >= sizeof(uint64_t)) {
            uint64_t w;
            std::memcpy(&w, s, sizeof(uint64_t));
            std::memcpy(d, &w, sizeof(uint64_t));
            d += sizeof(uint64_t);
            s += sizeof(uint64_t);
            len -= sizeof(uint64_t);
        }
        while (len--) {
            *d++ = *s++;
        }
        return dest;
    }

    /**
     * @brief Копирование 64-битными словами, развёрнутое в 4 раза
     *        (32 байта за итерацию).
     *
     * @details
     * Алгоритм разбит на три строго последовательные стадии:
     * 1. Основной цикл по 32 байта. Пока в диапазоне остаётся хотя бы
     *    32 байта, четыре независимые 64-битные пары load/store выполняются
     *    за одну итерацию: сначала все четыре чтения в локальные переменные
     *    @c w0..w3, затем все четыре записи. Что с точки зрения CPU
     *    эффективнее, чем четыре последовательных load/store.
     * 2. Обработка постфикса словами по 8 байт. Для оставшихся @c 8..31 байт копирование продолжается
     *    по одному 64-битному слову за итерацию.
     * 3. Побайтовая обработка постфикса. Оставшиеся @c 0..7 байт копируются вручную.
     * Все три стадии используют @c memcpy и запись в локальную
     * переменную — это снимает UB при невыровненных указателях
     * (@p src и @p dest могут быть выровнены произвольно, и
     * @c reinterpret_cast к @c uint64_t* был бы нарушением strict aliasing
     * и alignment). Оптимизации компилятора распознают такой @c memcpy и
     * генерируют одну @c mov-инструкцию.
     *
     * @param dest Указатель на буфер назначения.
     * @param src  Указатель на исходный буфер.
     * @param len  Количество копируемых байт; при @p len @c == @c 0 функция ничего не
     *             делает. @p dest и @p src не должны пересекаться.
     * @return @p dest.
     */
    inline void *copy_words64_unrolled4(void *dest, const void *src, size_t len) {
        auto *d = static_cast<uint8_t *>(dest);
        const auto *s = static_cast<const uint8_t *>(src);

        while (len >= 4 * sizeof(uint64_t)) {
            uint64_t w0, w1, w2, w3;
            std::memcpy(&w0, s, sizeof(uint64_t));
            std::memcpy(&w1, s + 8, sizeof(uint64_t));
            std::memcpy(&w2, s + 16, sizeof(uint64_t));
            std::memcpy(&w3, s + 24, sizeof(uint64_t));
            std::memcpy(d, &w0, sizeof(uint64_t));
            std::memcpy(d + 8, &w1, sizeof(uint64_t));
            std::memcpy(d + 16, &w2, sizeof(uint64_t));
            std::memcpy(d + 24, &w3, sizeof(uint64_t));
            d += 32;
            s += 32;
            len -= 32;
        }
        while (len >= sizeof(uint64_t)) {
            uint64_t w;
            std::memcpy(&w, s, sizeof(uint64_t));
            std::memcpy(d, &w, sizeof(uint64_t));
            d += sizeof(uint64_t);
            s += sizeof(uint64_t);
            len -= sizeof(uint64_t);
        }
        while (len--) {
            *d++ = *s++;
        }
        return dest;
    }

    /**
     * @brief Копирование малых диапазонов (не более 16 байт) через
     *        перекрывающиеся загрузки и записи.
     * @details
     * Функция выполняет
     * две перекрывающиеся операции — из начала и из конца диапазона.
     * Для любой длины @c L ≤ @c 16 эти два доступа вместе покрывают весь
     * диапазон, причём часть байт в середине записывается дважды одним и
     * тем же значением (это безопасно).
     * Размер выбирается по минимальному целому типу, которого достаточно
     * для покрытия:
     * 1. @p len @c == @c 0 — выход.
     * 2. @p len @c == @c 1 — одна побайтовая операция.
     * 3. @p 2..3 — два 16-битных доступа: чтение первых 2 байт и
     *    последних 2 байт.
     * 4. @p 4..7 — два 32-битных доступа: чтение первых 4 байт и
     *    последних 4 байт.
     * 5. @p 8..16 — два 64-битных доступа: чтение первых 8 байт и
     *    последних 8 байт.
     * 6. @p len @c > @c 16 — делегирует @c copy_words64.
     * Чтения и записи идут через @c std::memcpy в локальную переменную
     * соответствующего типа — это снимает UB при невыровненных указателях
     * (@p src и @p dest могут быть выровнены произвольно). Оптимизации
     * компилятора распознают такой @c memcpy и генерируют одну
     * load/store-инструкцию нужной ширины.
     * @warning Перекрывающиеся доступы безопасны только потому, что
     *          источник и приёмник не пересекаются (стандартный
     *          контракт @c memcpy). Если бы диапазоны пересекались,
     *          повторная запись середины могла бы затереть ещё не
     *          прочитанные байты.
     * @param dest Указатель на буфер назначения.
     * @param src  Указатель на исходный буфер.
     * @param len  Количество копируемых байт. При @c len @c == @c 0
     *             функция ничего не делает. @p dest и @p src не должны
     *             пересекаться.
     * @return @p dest.
     */
    inline void *copy_small_overlapping(void *dest, const void *src, size_t len) {
        auto *d = static_cast<uint8_t *>(dest);
        const auto *s = static_cast<const uint8_t *>(src);
        if (len == 0) {
            return dest;
        }
        if (len == 1) {
            *d = *s;
            return dest;
        }
        if (len <= 3) {
            uint16_t head, tail;
            std::memcpy(&head, s, 2);
            std::memcpy(&tail, s + len - 2, 2);
            std::memcpy(d, &head, 2);
            std::memcpy(d + len - 2, &tail, 2);
            return dest;
        }
        if (len <= 7) {
            uint32_t head, tail;
            std::memcpy(&head, s, 4);
            std::memcpy(&tail, s + len - 4, 4);
            std::memcpy(d, &head, 4);
            std::memcpy(d + len - 4, &tail, 4);
            return dest;
        }
        if (len <= 16) {
            uint64_t head, tail;
            std::memcpy(&head, s, 8);
            std::memcpy(&tail, s + len - 8, 8);
            std::memcpy(d, &head, 8);
            std::memcpy(d + len - 8, &tail, 8);
            return dest;
        }
        return copy_words64(dest, src, len);
    }

#if defined(__x86_64__) || defined(_M_X64)

    /**
     * @brief Копирование через инструкцию @c rep @c movsb с ERMS
     * (Enhanced REP MOVSB) и быстрым коротким копированием FSRM
     * (Fast Short REP MOV).
     * @details
     * Функция передаёт цикл копирования микрокоду CPU. Инструкция @c rep @c movsb берёт
     * счётчик из @c RCX, указатель на источник из @c RSI, указатель на
     * приёмник из @c RDI и в цикле побайтово переносит данные, пока
     * @c RCX @c > @c 0.
     * При включённой оптимизации ERMS микрокод использует широкие загрузки и
     * записи, а также собственную логику предвыборки. При FSRM
     * короткие копирования также ускоряются.
     * Inline-asm использует регистровые ограничения:
     * - <tt>"+D"(dest)</tt> — @c RDI (destination), input/output;
     * - <tt>"+S"(src)</tt>  — @c RSI (source), input/output;
     * - <tt>"+c"(len)</tt>  — @c RCX (counter), input/output;
     * - clobber <tt>"memory"</tt> — гарантирует, что компилятор не
     *   переупорядочит загрузки/записи через asm и не закэширует
     *   значения буферов в регистрах;
     * - @c volatile — запрещает удалять asm, даже если компилятор считает,
     *   что выходные значения не используются.
     * @note Флаг направления (@c DF) в System V ABI и Microsoft x64 ABI
     * гарантированно сброшен при входе в функцию и обязан быть сброшен
     * при выходе. Поэтому @c rep @c movsb корректно идёт вперёд, и явный
     * @c cld не нужен.
     * @warning Доступно только в GCC/Clang: используется синтаксис
     *          @c __asm__ с регистровыми constraints. MSVC x64 inline-asm
     *          не поддерживает вообще, поэтому на этой платформе
     *          функция не компилируется.
     * @note На процессорах без ERMS/FSRM (старые Intel до Ivy Bridge,
     *       старые AMD до Zen) @c rep @c movsb может оказаться медленнее
     *       явного векторного цикла, особенно на коротких дистанциях.
     * @param dest Указатель на буфер назначения.
     * @param src  Указатель на исходный буфер.
     * @param len  Количество копируемых байт; при @c len @c == @c 0 asm выполнится с
     *             нулевым счётчиком и не сделает ни одной итерации, что
     *             соответствует семантике no-op. @p dest и @p src не должны
     *             пересекаться.
     * @return @p dest.
     */
    inline void *copy_rep_movsb(void *dest, const void *src, size_t len) {
        void *orig_dest = dest;
        __asm__ volatile("rep movsb" : "+D"(dest), "+S"(src), "+c"(len) : : "memory");
        return orig_dest;
    }

    /**
     * @brief Копирование через @c rep @c movsq с побайтовым постфиксом через
     *        @c rep @c movsb.
     *
     * @details
     * Диапазон копируется 8-байтными четверными словами
     * инструкцией @c rep @c movsq, а оставшиеся @c 0..7 байт — побайтово
     * через @c rep @c movsb.
     * Регистровые ограничения:
     * - <tt>"+D"(dest)</tt> — @c RDI (destination), input/output;
     * - <tt>"+S"(src)</tt>  — @c RSI (source), input/output;
     * - <tt>"+c"(qwords)</tt> — @c RCX (счётчик для @c rep @c movsq),
     *   input/output;
     * - <tt>[bytes] "r"(bytes)</tt> — @c bytes размещается в произвольном
     *   регистре общего назначения; внутри asm он переписывается в @c rcx;
     * - clobber <tt>"memory"</tt> — гарантирует, что компилятор не
     *   переупорядочит загрузки/записи через asm и не закэширует
     *   значения буферов в регистрах;
     * - @c volatile — запрещает удалять asm, даже если компилятор считает,
     *   что выходные значения не используются.
     *
     * @warning Доступно только в GCC/Clang: используется синтаксис
     *          @c __asm__ с регистровыми constraints. MSVC x64 inline-asm
     *          не поддерживает вообще, поэтому на этой платформе
     *          функция не компилируется.
     * @note Флаг направления (@c DF) в System V ABI и Microsoft x64 ABI
     * гарантированно сброшен при входе в функцию и обязан быть сброшен
     * при выходе. Поэтому @c rep @c movsq и @c rep @c movsb корректно идёт вперёд, и явный
     * @c cld не нужен.
     *
     * @note @c rcx намеренно перезаписывается значением
     *       @c bytes после @c rep @c movsq. Ограничение @c "+c"(qwords)
     *       сообщает компилятору, что @c qwords изменён, но фактически в
     *       @c RCX к концу вставки лежит @c bytes @c - @c 0 @c == @c 0 (после
     *       @c rep @c movsb). Так как @c qwords после asm не используется,
     *       это не приводит к ошибке.
     * @param dest Указатель на буфер назначения.
     * @param src  Указатель на исходный буфер.
     * @param len  Количество копируемых байт; при @c len @c == @c 0 оба @c rep
     *             выполнятся с нулевым счётчиком и не сделают ни одной
     *             итерации, что соответствует семантике no-op. @p dest и
     *             @p src не должны пересекаться.
     * @return @p dest.
     */
    inline void *copy_rep_movsq(void *dest, const void *src, size_t len) {
        void *orig_dest = dest;
        size_t qwords = len / 8;
        size_t bytes = len % 8;
        __asm__ volatile("rep movsq\n\t"
            "mov %[bytes], %%rcx\n\t"
            "rep movsb"
            : "+D"(dest), "+S"(src), "+c"(qwords)
            : [bytes] "r"(bytes)
            : "memory");
        return orig_dest;
    }

    /**
     * @brief SSE2-копирование 128-битными векторами с 4-кратной развёрткой
     *        (64 байта за итерацию).
     *
     * @details
     * Диапазон копируется 128-битными (16-байтными) векторами
     * SSE2.
     * Алгоритм состоит из трех строго последовательных стадий:
     * 1. Основной цикл по 64 байта. Пока в диапазоне остаётся хотя бы
     *    64 байта, выполняются четыре загрузки (<tt>_mm_loadu_si128</tt>)
     *    во временные регистры @c v0..v3, а затем четыре записи
     *    (<tt>_mm_storeu_si128</tt>). Данные 8 операций могут быть выполнены
     *    процессором с использованием конвейерной обработки инструкций.
     * 2. Обработка постфикса векторами по 16 байт. Для оставшихся @c 16..63 байт
     *    копирование продолжается по одному вектору за итерацию.
     * 3. Побайтовая обработка постфикса. Оставшиеся @c 0..15 байт копируются вручную.
     * На всех стадиях используются невыровненные загрузки и записи
     * (<tt>_mm_loadu_si128</tt> / <tt>_mm_storeu_si128</tt>), поэтому
     * функция корректно работает при произвольном выравнивании @p src и
     * @p dest.
     *
     * @note SSE2 гарантированно присутствует на любом x86_64 (включая AMD и
     * старые Intel), поэтому runtime-проверка поддержки не нужна — в
     * отличие от AVX2-функций.
     *
     * @param dest Указатель на буфер назначения.
     * @param src  Указатель на исходный буфер.
     * @param len  Количество копируемых байт; при @c len @c == @c 0 функция ничего не
     *             делает. @p dest и @p src не должны пересекаться.
     * @return @p dest.
     */
    inline void *copy_sse2(void *dest, const void *src, size_t len) {
        auto *d = static_cast<uint8_t *>(dest);
        const auto *s = static_cast<const uint8_t *>(src);

        while (len >= 64) {
            __m128i v0 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(s));
            __m128i v1 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(s + 16));
            __m128i v2 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(s + 32));
            __m128i v3 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(s + 48));
            _mm_storeu_si128(reinterpret_cast<__m128i *>(d), v0);
            _mm_storeu_si128(reinterpret_cast<__m128i *>(d + 16), v1);
            _mm_storeu_si128(reinterpret_cast<__m128i *>(d + 32), v2);
            _mm_storeu_si128(reinterpret_cast<__m128i *>(d + 48), v3);
            d += 64;
            s += 64;
            len -= 64;
        }
        while (len >= 16) {
            __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i *>(s));
            _mm_storeu_si128(reinterpret_cast<__m128i *>(d), v);
            d += 16;
            s += 16;
            len -= 16;
        }
        while (len--) {
            *d++ = *s++;
        }
        return dest;
    }

#if defined(__GNUC__) || defined(__clang__)
    __attribute__((target("avx2")))
#endif

    /**
     * @brief AVX2-копирование 256-битными векторами с 4-кратной развёрткой
     *        (128 байт за итерацию).
     * @details
     * Диапазон копируется 256-битными (32-байтными) векторами AVX2.
     * Алгоритм разбит на три фазы, идущие строго последовательно:
     * 1. Основной цикл по 128 байт. Пока в диапазоне остаётся хотя бы
     *    128 байт, выполняются четыре загрузки (<tt>_mm256_loadu_si256</tt>)
     *    во временные регистры @c v0..v3 а затем четыре записи
     *    (<tt>_mm256_storeu_si256</tt>). Данные 8 операций могут быть выполнены
     *    процессором с использованием конвейерной обработки инструкций.
     * 2. Обработка постфикса векторами по 32 байта. Для оставшихся @c 32..127 байт
     *    копирование продолжается по одному вектору за итерацию.
     * 3. Побайтовая обработка постфикса. Оставшиеся @c 0..31 байт копируются вручную.
     * На всех стадиях используются невыровненные загрузки и записи
     * (<tt>_mm256_loadu_si256</tt> / <tt>_mm256_storeu_si256</tt>), поэтому
     * функция корректно работает при произвольном выравнивании @p src и
     * @p dest.
     *
     * @note Атрибут <tt>__attribute__((target("avx2")))</tt> нужен, чтобы
     * компилятор сгенерировал AVX2-инструкции именно для этой функции,
     * даже если остальной модуль собран без <tt>-mavx2</tt>.
     *
     * @warning Функция не выполняет runtime-проверку поддержки AVX2.
     *          Вызывающий код обязан убедиться, что CPU поддерживает AVX2
     *          (например, через <tt>__builtin_cpu_supports("avx2")</tt>),
     *          иначе выполнение AVX2-инструкций приведёт к @c SIGILL.
     * @param dest Указатель на буфер назначения.
     * @param src  Указатель на исходный буфер.
     * @param len  Количество копируемых байт; при @c len @c == @c 0 функция ничего не
     *             делает. @p dest и @p src не должны пересекаться.
     * @return @p dest.
     */
    inline void *copy_avx2(void *dest, const void *src, size_t len) {
        auto *d = static_cast<uint8_t *>(dest);
        const auto *s = static_cast<const uint8_t *>(src);

        while (len >= 128) {
            __m256i v0 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s));
            __m256i v1 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 32));
            __m256i v2 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 64));
            __m256i v3 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 96));
            _mm256_storeu_si256(reinterpret_cast<__m256i *>(d), v0);
            _mm256_storeu_si256(reinterpret_cast<__m256i *>(d + 32), v1);
            _mm256_storeu_si256(reinterpret_cast<__m256i *>(d + 64), v2);
            _mm256_storeu_si256(reinterpret_cast<__m256i *>(d + 96), v3);
            d += 128;
            s += 128;
            len -= 128;
        }
        while (len >= 32) {
            __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s));
            _mm256_storeu_si256(reinterpret_cast<__m256i *>(d), v);
            d += 32;
            s += 32;
            len -= 32;
        }
        while (len--) {
            *d++ = *s++;
        }
        return dest;
    }

#if defined(__GNUC__) || defined(__clang__)
    __attribute__((target("avx2")))
#endif

    /**
     * @brief AVX2-копирование с невременными (streaming) записями.
     *
     * @details
     * Приёмник заполняется инструкциями <tt>_mm256_stream_si256</tt> (VMOVNTDQ),
     * которые обходят кэш данных и пишут напрямую в память. Это устраняет Read-For-Ownership
     * (RFO).
     * Алгоритм:
     * 1. Короткий путь. При @c len @c < @c 128 функция сводится к
     *    @c copy_naive: streaming-записи на таких размерах бессмысленны,
     *    а накладные на выравнивание и @c sfence заметны.
     * 2. Выравнивание приёмника до 32 байт. @c _mm256_stream_si256
     *    требует 32-байтного выравнивания @c dest; на невыровненном
     *    указателе инструкция бросит <tt>#GP</tt>. Поэтому побайтово
     *    копируется префикс до ближайшей 32-байтной границы. Источник
     *    может остаться невыровненным — для загрузок используется
     *    <tt>_mm256_loadu_si256</tt>.
     * 3. Основной цикл по 128 байт. Четыре streaming-записи за
     *    итерацию; загрузки — невыровненные AVX2. Развёртка даёт процессору
     *    возможность выполнить данные инструкции с использованием конвейерной обработки.
     * 4. Обработка постфикса векторами по 32 байта. Для оставшихся @c 32..127 байт
     *    копирование продолжается по одному вектору за итерацию.
     * 5. Побайтовая обработка постфикса. Оставшиеся @c 0..31 байт пишутся обычными
     *    записями (не streaming).
     * 6. Вызов @c _mm_sfence() в конце. Streaming-записи могут оставаться
     *    в write-combining буферах и не быть видимыми другим ядрам или
     *    следующим загрузкам до явного барьера. @c _mm_sfence гарантирует,
     *    что все предшествующие streaming-записи стали глобально
     *    видимыми до возврата из функции.
     * Атрибут <tt>__attribute__((target("avx2")))</tt> включает генерацию
     * AVX2-инструкций для этой функции без пересборки всего модуля с
     * <tt>-mavx2</tt>.
     *
     * @warning Функция не выполняет runtime-проверку поддержки AVX2.
     *          Вызывающий код обязан проверить
     *          <tt>__builtin_cpu_supports("avx2")</tt>, иначе — @c SIGILL.
     *
     * @note Требует 32-байтного выравнивания приёмника — префикс
     *       выравнивается побайтово. Источник может быть невыровненным.
     *
     * @param dest Указатель на буфер назначения.
     * @param src  Указатель на исходный буфер.
     * @param len  Количество байт; при @c len @c == @c 0 функция ничего не
     *             делает. @p dest и @p src не должны
     *             пересекаться.
     * @return @p dest.
     */
    inline void *copy_avx2_stream(void *dest, const void *src, size_t len) {
        auto *d = static_cast<uint8_t *>(dest);
        const auto *s = static_cast<const uint8_t *>(src);

        if (len < 128) {
            return copy_naive(dest, src, len);
        }

        // Align destination to 32 bytes (required by _mm256_stream_si256)
        size_t unaligned = (32 - (reinterpret_cast<uintptr_t>(d) & 31)) & 31;
        if (unaligned > 0 && len >= unaligned) {
            for (size_t i = 0; i < unaligned; ++i) {
                *d++ = *s++;
            }
            len -= unaligned;
        }

        while (len >= 128) {
            __m256i v0 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s));
            __m256i v1 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 32));
            __m256i v2 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 64));
            __m256i v3 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 96));
            _mm256_stream_si256(reinterpret_cast<__m256i *>(d), v0);
            _mm256_stream_si256(reinterpret_cast<__m256i *>(d + 32), v1);
            _mm256_stream_si256(reinterpret_cast<__m256i *>(d + 64), v2);
            _mm256_stream_si256(reinterpret_cast<__m256i *>(d + 96), v3);
            d += 128;
            s += 128;
            len -= 128;
        }
        while (len >= 32) {
            __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s));
            _mm256_stream_si256(reinterpret_cast<__m256i *>(d), v);
            d += 32;
            s += 32;
            len -= 32;
        }
        while (len--) {
            *d++ = *s++;
        }
        _mm_sfence();
        return dest;
    }

#if defined(__GNUC__) || defined(__clang__)
    __attribute__((target("avx2")))
#endif
    /**
     * @brief AVX2-копирование с программной предвыборкой в L1d
     *        (<tt>_MM_HINT_T0</tt>).
     *
     * @details
     * Невыровненные загрузки и записи 256-битными векторами,
     * развёртка в 4 вектора, 128 байт за итерацию,
     * но перед каждой итерацией основного цикла выдаются две инструкции
     * предвыборки в L1d для данных, которые понадобятся через
     * @c kPrefetchDist @c = @c 256 байт. Поскольку каждая итерация
     * потребляет 128 байт, предвыборка идёт на две итерации вперёд.
     * Алгоритм:
     * 1. Основной цикл по 128 байт. Перед загрузками выдаются две
     *    инструкции <tt>_mm_prefetch(..., _MM_HINT_T0)</tt> на
     *    <tt>s + 256</tt> и <tt>s + 320</tt> — две 64-байтные
     *    кэш-линии, которые будут прочитаны через две итерации. Сами
     *    загрузки/записи: четыре
     *    <tt>_mm256_loadu_si256</tt> и четыре
     *    <tt>_mm256_storeu_si256</tt>.
     * 2. Обработка постфикса векторами по 32 байта. Предвыборка не выполняется.
     * 3. Побайтовая обработка постфикса. Предвыборка не выполняется.
     * @note `_MM_HINT_T0` означает "предвыбрать во все уровни, включая
     *       L1d". Альтернативы — `_MM_HINT_T1` (L2), `_MM_HINT_T2` (L3),
     *       `_MM_HINT_NTA` (non-temporal, в L1 с последующим вытеснением).
     *       T0 — самый агрессивный вариант, имеет смысл только если
     *       данные действительно понадобятся скоро.
     *
     * @note При @c len @c < @c 128 основной цикл не выполняется ни
     *       разу, и функция сводится к копированию 32-байтными векторами и
     *       побайтовому без предвыборки. Эффект от предвыборки
     *       на таких размерах отсутствует.
     *
     * @note Функция не выполняет runtime-проверку поддержки AVX2.
     *       Вызывающий код обязан проверить
     *       <tt>__builtin_cpu_supports("avx2")</tt>, иначе — @c SIGILL.
     *       Атрибут <tt>__attribute__((target("avx2")))</tt> нужен, чтобы
     *       сгенерировать AVX2-инструкции без пересборки всего модуля с
     *       <tt>-mavx2</tt>.
     *
     * @param dest Указатель на буфер назначения.
     * @param src  Указатель на исходный буфер.
     * @param len  Количество копируемых байт; при @c len @c == @c 0 функция ничего не
     *             делает. @p dest и @p src не должны пересекаться.
     * @return @p dest.
     */
    inline void *copy_avx2_prefetch(void *dest, const void *src, size_t len) {
        auto *d = static_cast<uint8_t *>(dest);
        const auto *s = static_cast<const uint8_t *>(src);
        constexpr size_t kPrefetchDist = 256;

        while (len >= 128) {
            _mm_prefetch(reinterpret_cast<const char *>(s + kPrefetchDist),
                         _MM_HINT_T0);
            _mm_prefetch(reinterpret_cast<const char *>(s + kPrefetchDist + 64),
                         _MM_HINT_T0);
            __m256i v0 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s));
            __m256i v1 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 32));
            __m256i v2 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 64));
            __m256i v3 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 96));
            _mm256_storeu_si256(reinterpret_cast<__m256i *>(d), v0);
            _mm256_storeu_si256(reinterpret_cast<__m256i *>(d + 32), v1);
            _mm256_storeu_si256(reinterpret_cast<__m256i *>(d + 64), v2);
            _mm256_storeu_si256(reinterpret_cast<__m256i *>(d + 96), v3);
            d += 128;
            s += 128;
            len -= 128;
        }
        while (len >= 32) {
            __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s));
            _mm256_storeu_si256(reinterpret_cast<__m256i *>(d), v);
            d += 32;
            s += 32;
            len -= 32;
        }
        while (len--) {
            *d++ = *s++;
        }
        return dest;
    }

    namespace detail {
#if defined(__GNUC__) || defined(__clang__)
        __attribute__((target("avx2")))
#endif
        inline void copy_256_unrolled(uint8_t *d, const uint8_t *s) {
            __m256i v0 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s));
            __m256i v1 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 32));
            __m256i v2 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 64));
            __m256i v3 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 96));
            __m256i v4 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 128));
            __m256i v5 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 160));
            __m256i v6 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 192));
            __m256i v7 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 224));
            _mm256_storeu_si256(reinterpret_cast<__m256i *>(d), v0);
            _mm256_storeu_si256(reinterpret_cast<__m256i *>(d + 32), v1);
            _mm256_storeu_si256(reinterpret_cast<__m256i *>(d + 64), v2);
            _mm256_storeu_si256(reinterpret_cast<__m256i *>(d + 96), v3);
            _mm256_storeu_si256(reinterpret_cast<__m256i *>(d + 128), v4);
            _mm256_storeu_si256(reinterpret_cast<__m256i *>(d + 160), v5);
            _mm256_storeu_si256(reinterpret_cast<__m256i *>(d + 192), v6);
            _mm256_storeu_si256(reinterpret_cast<__m256i *>(d + 224), v7);
        }

#if defined(__GNUC__) || defined(__clang__)
        __attribute__((target("avx2")))
#endif
    /**
     * @brief Копирует 256 байт восемью 256-битными векторами.
     * @details
     * Восемь векторов @c v0..v7 загружаются из
     * источника, затем все восемь сохраняются в приёмник. Цикл отсутствует,
     * соответственно все 16 операций load/store независимы и могут быть
     * выполнены с использованием конвейерной обработки инструкций.
     * @warning Функция не выполняет runtime-проверку поддержки AVX2 и
     *          не проверяет границы. Вызывающий код обязан
     *          гарантировать, что CPU поддерживает AVX2, в @p s
     *          доступно для чтения не менее 256 байт, в @p d доступно
     *          для записи не менее 256 байт и @p s и @p d не
     *          пересекаются.
     *
     * @note Это внутренний хелпер из @c namespace @c detail. Он не
     *       предназначен для прямого вызова из сценариев или бенчмарков;
     *       внешние обёртки (@c copy_avx2_unrolled_small,
     *       @c copy_avx2_aligned_temporal_t0) сами разбираются с длинами
     *       и короткими хвостами.
     *
     * @note Атрибут <tt>__attribute__((target("avx2")))</tt> нужен, чтобы
     *       компилятор сгенерировал AVX2-инструкции для этой функции даже
     *       без <tt>-mavx2</tt> для всего модуля.
     *
     * @param d Указатель на буфер назначения, не менее 256 записываемых
     *          байт.
     * @param s Указатель на исходный буфер, не менее 256 читаемых байт.
     */
        inline void copy_avx2_unrolled_small_impl(uint8_t *d, const uint8_t *s,
                                                  size_t len) {
            if (len == 128) {
                __m256i v0 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s));
                __m256i v1 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 32));
                __m256i v2 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 64));
                __m256i v3 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 96));
                _mm256_storeu_si256(reinterpret_cast<__m256i *>(d), v0);
                _mm256_storeu_si256(reinterpret_cast<__m256i *>(d + 32), v1);
                _mm256_storeu_si256(reinterpret_cast<__m256i *>(d + 64), v2);
                _mm256_storeu_si256(reinterpret_cast<__m256i *>(d + 96), v3);
                return;
            }
            if (len == 256) {
                copy_256_unrolled(d, s);
                return;
            }
            if (len == 512) {
                copy_256_unrolled(d, s);
                copy_256_unrolled(d + 256, s + 256);
                return;
            }

            const uint8_t *s_end = s + len;
            uint8_t *d_end = d + len;
            if (len >= 256) {
                copy_256_unrolled(d, s);
                d += 256;
                s += 256;
                len -= 256;
            }
            while (len > 32) {
                __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s));
                _mm256_storeu_si256(reinterpret_cast<__m256i *>(d), v);
                d += 32;
                s += 32;
                len -= 32;
            }
            if (len > 0) {
                __m256i tail =
                        _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s_end - 32));
                _mm256_storeu_si256(reinterpret_cast<__m256i *>(d_end - 32), tail);
            }
        }

#if defined(__GNUC__) || defined(__clang__)
        __attribute__((target("avx2")))
#endif
    /**
     * @brief Внутренняя реализация @c copy_avx2_aligned_temporal_t0:
     *        32-байтно-выровненное копирование AVX2 с 8-кратной развёрткой
     *        и предвыборкой в L1d.
     *
     * @details
     * Приемник выравнивается до 32-байтной границы, а затем
     * копируются блоки по 256 байт (восемь 32-байтных векторов),
     * помещая предвыборку в L1d на 512 байт (шестнадцать 32-байтных
     * линий) вперёд — примерно на четыре итерации.
     * Алгоритм:
     * 1. Загружается первый 32-байтный вектор из @p s
     *    (<tt>_mm256_loadu_si256</tt>) и сохраняется по @p d
     *    (<tt>_mm256_storeu_si256</tt>). Это покрывает первые 32 байта
     *    приёмника независимо от исходного выравнивания @p d — без
     *    побайтового префикса.
     * 2. Вычисляется выравнивание приемника
     *    @c align_off @c = @c 32 @c - @c (d @c & @c 31), и @p d, @p s,
     *    @c len сдвигаются на @c align_off. На первом шаге эти байты
     *    уже были скопированы. После сдвига @p d гарантированно 32-байтно
     *    выровнен, и все дальнейшие записи — выровненные
     *    (формально через <tt>_mm256_storeu_si256</tt>, но по выровненному адресу).
     * 3. Основной цикл по 256 байт. Пока остаётся не меньше
     *    256 байт, выдаются четыре инструкции предвыборки
     *    <tt>_mm_prefetch(..., _MM_HINT_T0)</tt> на
     *    <tt>s + 512</tt>, <tt>s + 576</tt>, <tt>s + 640</tt>,
     *    <tt>s + 704</tt> — четыре 64-байтные кэш-линии, которые будут
     *    прочитаны через четыре итерации. Затем восемь загрузок
     *    (<tt>_mm256_loadu_si256</tt>) и восемь записей
     *    (<tt>_mm256_storeu_si256</tt>). Последовательно выполняются
     *    загрузки, затем записи. Это позволяет процессору использовать
     *    конвейерную обработку инструкций.
     * 4. Обработка постфикса векторами по 32 байта. Оставшиеся @c 33..255
     *    байт копируются по одному вектору за итерацию, без предвыборки.
     * 5. Обработка оставшегося постфикса. Оставшиеся @c 0..31 байт,
     *    копируются среди последних 32 байт диапазона: загрузка из
     *    <tt>s_end - 32</tt>, запись в <tt>d_end - 32</tt>.
     *
     * @warning Функция не выполняет runtime-проверку поддержки AVX2.
     *          Вызывающий обязан проверить
     *          <tt>__builtin_cpu_supports("avx2")</tt>, иначе — @c SIGILL.
     *
     * @warning Функция не проверяет длину копируемого диапазона.
     *          Ожидается @c len @c >= @c 32. Меньшие длины
     *          обрабатывает внешняя обёртка @c copy_avx2_aligned_temporal_t0
     *          через @c copy_small_overlapping.
     *
     * @note Это внутренний хелпер из @c namespace @c detail. Прямой
     *       вызов в сценариях и бенчмарках не предполагается; для
     *       внешнего использования есть обёртка
     *       @c copy_avx2_aligned_temporal_t0.
     *
     * @pre @c len @c >= @c 32.
     * @pre @p d и @p s не пересекаются.
     * @pre CPU поддерживает AVX2.
     * @pre В @p s доступно для чтения не менее @p len байт, в @p d —
     *      не менее @p len байт для записи.
     *
     * @param d   Указатель на буфер назначения.
     * @param s   Указатель на исходный буфер.
     * @param len Длина копируемого диапазона в байтах (>= 32).
     */
        inline void copy_avx2_aligned_temporal_t0_impl(uint8_t *d, const uint8_t *s,
                                                       size_t len) {
            __m256i head = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s));
            const size_t align_off = 32 - (reinterpret_cast<uintptr_t>(d) & 31);
            const uint8_t *s_end = s + len;
            uint8_t *d_end = d + len;

            _mm256_storeu_si256(reinterpret_cast<__m256i *>(d), head);
            d += align_off;
            s += align_off;
            len -= align_off;

            constexpr size_t kDist = 512;
            while (len >= 256) {
                _mm_prefetch(reinterpret_cast<const char *>(s + kDist), _MM_HINT_T0);
                _mm_prefetch(reinterpret_cast<const char *>(s + kDist + 64), _MM_HINT_T0);
                _mm_prefetch(reinterpret_cast<const char *>(s + kDist + 128), _MM_HINT_T0);
                _mm_prefetch(reinterpret_cast<const char *>(s + kDist + 192), _MM_HINT_T0);
                __m256i v0 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s));
                __m256i v1 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 32));
                __m256i v2 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 64));
                __m256i v3 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 96));
                __m256i v4 =
                        _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 128));
                __m256i v5 =
                        _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 160));
                __m256i v6 =
                        _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 192));
                __m256i v7 =
                        _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + 224));
                _mm256_storeu_si256(reinterpret_cast<__m256i *>(d), v0);
                _mm256_storeu_si256(reinterpret_cast<__m256i *>(d + 32), v1);
                _mm256_storeu_si256(reinterpret_cast<__m256i *>(d + 64), v2);
                _mm256_storeu_si256(reinterpret_cast<__m256i *>(d + 96), v3);
                _mm256_storeu_si256(reinterpret_cast<__m256i *>(d + 128), v4);
                _mm256_storeu_si256(reinterpret_cast<__m256i *>(d + 160), v5);
                _mm256_storeu_si256(reinterpret_cast<__m256i *>(d + 192), v6);
                _mm256_storeu_si256(reinterpret_cast<__m256i *>(d + 224), v7);
                d += 256;
                s += 256;
                len -= 256;
            }

            while (len > 32) {
                __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s));
                _mm256_storeu_si256(reinterpret_cast<__m256i *>(d), v);
                d += 32;
                s += 32;
                len -= 32;
            }
            if (len > 0) {
                __m256i tail =
                        _mm256_loadu_si256(reinterpret_cast<const __m256i *>(s_end - 32));
                _mm256_storeu_si256(reinterpret_cast<__m256i *>(d_end - 32), tail);
            }
        }
    } // namespace detail

    /**
     * @brief AVX2-копирование, оптимизированное для средних размеров тела пакета
     *        (примерно @c 128..512 байт), с обработкой постфикса без ветвления.
     *
     * @details
     * Обёртка-диспетчер:
     * - для @c len @c < @c 32 использует в @c copy_small_overlapping
     *   без AVX2, а для @c 9..31 байт лучше работают
     *   перекрывающиеся 64-битные загрузки/записи;
     * - для @c len @c >= @c 32 использует
     *   @c detail::copy_avx2_unrolled_small_impl, который содержит
     *   основную реализацию и полностью развёрнутые тела для длин
     *   128, 256 и 512 байт.
     *  @details
     * Отсутствие ветвления в постфиксе означает копирование последних 32 байт
     * диапазона перекрывающейся парой load/store.
     *
     * @warning Требует поддержки AVX2 при @c len @c >= @c 32.
     *          Вызывающий код обязан проверить
     *          <tt>__builtin_cpu_supports("avx2")</tt>, иначе на пути
     *          @c len @c >= @c 32 возможен @c SIGILL. Для
     *          @c len @c < @c 32 AVX2-инструкции не выполняются.
     *
     * @note В композированных сценариях (например, @c VioletCopy)
     *       функцию обычно оборачивают в @c ShortFallback с порогом
     *       около 128, чтобы малые размеры тела запроса шли через более
     *       дешёвый путь (@c std::memcpy) без накладных на вызов
     *       AVX2-функции.
     *
     * @param dest Указатель на буфер назначения.
     * @param src  Указатель на исходный буфер.
     * @param len  Количество копируемых байт; при @c len @c == @c 0 функция ничего
     *             не делает. @p dest и
     *             @p src не должны пересекаться.
     * @return @p dest.
     */
    inline void *copy_avx2_unrolled_small(void *dest, const void *src, size_t len) {
        if (len < 32) {
            return copy_small_overlapping(dest, src, len);
        }
        detail::copy_avx2_unrolled_small_impl(static_cast<uint8_t *>(dest),
                                              static_cast<const uint8_t *>(src), len);
        return dest;
    }

    /**
     * @brief 32-байтно-выровненное 8-кратно развёрнутое AVX2-копирование
     *        с предвыборкой в L1d (<tt>_MM_HINT_T0</tt>).
     *
     * @details
     * Обёртка-диспетчер:
     * - для @c len @c < @c 32 уходит в @c copy_small_overlapping без AVX2;
     * - для @c len @c >= @c 32 вызывает
     *   @c detail::copy_avx2_aligned_temporal_t0_impl, который
     *   выравнивает приёмник до 32 байт, копирует блоками по 256 байт
     *   (восемь 32-байтных векторов) и помещает предвыборку в L1d на
     *   512 байт вперёд.
     *
     * @warning Требует поддержки AVX2 при @c len @c >= @c 32.
     *          Вызывающий код обязан проверить
     *          <tt>__builtin_cpu_supports("avx2")</tt>, иначе на пути
     *          @c len @c >= @c 32 возможен @c SIGILL. Для
     *          @c len @c < @c 32 AVX2-инструкции не выполняются.
     *
     * @param dest Указатель на буфер назначения.
     * @param src  Указатель на исходный буфер.
     * @param len  Количество копируемых байт; при @c len @c == @c 0 функция ничего
     *             не делает. @p dest и @p src не должны пересекаться.
     * @return @p dest.
     */
    inline void *copy_avx2_aligned_temporal_t0(void *dest, const void *src,
                                               size_t len) {
        if (len < 32) {
            return copy_small_overlapping(dest, src, len);
        }
        detail::copy_avx2_aligned_temporal_t0_impl(
            static_cast<uint8_t *>(dest), static_cast<const uint8_t *>(src), len);
        return dest;
    }

#endif // defined(__x86_64__) || defined(_M_X64)
} // namespace memory_bench

#endif // MEMCP_BENCH_MEMORY_COPY_COPY_H
