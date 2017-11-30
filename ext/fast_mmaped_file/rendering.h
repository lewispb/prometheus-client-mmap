#ifndef RENDERING_H
#define RENDERING_H
#include <ruby.h>
#include <file_parsing.h>

VALUE entries_to_string(entry_struct **sorted_entries, size_t entries_count);

#endif