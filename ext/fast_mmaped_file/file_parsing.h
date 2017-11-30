#ifndef FILE_PARSING_H
#define FILE_PARSING_H
#include <hashmap.h>
#include <file_reading.h>

typedef struct {
    char *json;
    size_t json_size;
    ID multiprocess_mode;
    ID type;
    VALUE pid;
    char *name;
    size_t name_len;
    double value;
} entry_struct;

void hashmap_setup(struct hashmap *map);

void entries_destroy(struct hashmap *map);
int process_buffer(file_t *file_info, buffer_t *source, struct hashmap *map);
int sort_map_entries(const struct hashmap *map, entry_struct ***sorted_entries);

int is_pid_significant(const entry_struct *e);

#endif