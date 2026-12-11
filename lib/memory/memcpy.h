#pragma once

#include <cstddef>

namespace memcopy_bench::memory {

/**
 * @brief Копирует заданное число байт из исходного буфера в буфер назначения
 *        с помощью @c std::memcpy.
 *
 * @details Функция вызывает @c std::memcpy, передавая ей указатель на буфер
 *          назначения, указатель на исходный буфер и число байт для
 *          копирования. Стандартная библиотека копирует ровно @p size байт.
 *
 * @param destination Указатель на буфер назначения.
 * @param source      Указатель на исходный буфер.
 * @param size        Количество байт для копирования. @p destination и
 *                    @p source не должны пересекаться.
 */
void CopyWithMemcpy(void* destination, const void* source, std::size_t size);

}  // namespace memcopy_bench::memory
