#ifndef VALUE_ACCESS_H
#define VALUE_ACCESS_H

#include <ruby.h>

VALUE method_load_used(VALUE self);

VALUE method_save_used(VALUE self, VALUE value);

VALUE method_add_entry(VALUE self, VALUE positions, VALUE key, VALUE value);

VALUE method_get_double(VALUE self, VALUE index);

#endif