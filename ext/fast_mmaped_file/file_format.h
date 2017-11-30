#ifndef FILE_FORMAT_H
#define FILE_FORMAT_H

#include <stdint.h>

#define START_POSITION 8
#define INITIAL_SIZE (2 * sizeof(int32_t))

inline uint32_t padding_length(uint32_t key_length) {
    return 8 - (sizeof(uint32_t) + key_length) % 8; // padding | 8 byte aligned
}

#endif