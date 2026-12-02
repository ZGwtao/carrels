/*
 * SPDX-FileCopyrightText: 2026 UNSW
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <stddef.h>
#include <stdint.h>

/* FPU-free, but can be replaced by musl's generic implementation */
void *memset(void *destination, int value, size_t size)
{
    unsigned char *cursor = destination;
    unsigned char byte = (unsigned char)value;

    while (size > 0 && ((uintptr_t)cursor & (sizeof(uint64_t) - 1)) != 0) {
        *cursor++ = byte;
        size--;
    }

    uint64_t word = UINT64_C(0x0101010101010101) * byte;
    uint64_t *words = (uint64_t *)cursor;

    while (size >= 4 * sizeof(*words)) {
        words[0] = word;
        words[1] = word;
        words[2] = word;
        words[3] = word;
        words += 4;
        size -= 4 * sizeof(*words);
    }

    while (size >= sizeof(*words)) {
        *words++ = word;
        size -= sizeof(*words);
    }

    cursor = (unsigned char *)words;
    while (size-- > 0) {
        *cursor++ = byte;
    }

    return destination;
}
