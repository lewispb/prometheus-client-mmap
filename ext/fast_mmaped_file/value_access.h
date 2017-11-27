#ifndef VALUE_ACCESS_H
#define VALUE_ACCESS_H

#include <ruby.h>

#define START_POSITION 8
#define INITIAL_SIZE (2 * sizeof(int32_t))

inline uint32_t padding_length(uint32_t key_length) {
    return 8 - (sizeof(uint32_t) + key_length) % 8; // padding | 8 byte aligned
}

VALUE method_load_used(VALUE self);

VALUE method_save_used(VALUE self, VALUE value);

VALUE method_add_entry(VALUE self, VALUE positions, VALUE key, VALUE value);

VALUE method_get_double(VALUE self, VALUE index);

#endif