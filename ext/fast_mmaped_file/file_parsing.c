#include <hashmap.h>
#include <jsmn.h>
#include <ruby.h>

#include "file_format.h"
#include "file_parsing.h"
#include "globals.h"
#include "utils.h"

HASHMAP_FUNCS_CREATE(entry, const entry_t, entry_t)

typedef int (*compare_fn)(const void *a, const void *b);

/*
 * This hash function is modified version of default hashmap.h hash function for string keys.
 * Since entry->json is non null terminated string the original method couldn't be used as is.
 * This is an implementation of the well-documented Jenkins one-at-a-time
 * hash function.
 */
static size_t hashmap_hash_entry(const entry_t *entry) {
    size_t hash = 0;

    for (size_t i = 0; i < entry->json_size; i++) {
        hash += *(const char *)(entry->json + i);
        hash += (hash << 10);
        hash ^= (hash >> 6);
    }
    hash += (hash << 3);
    hash ^= (hash >> 11);
    hash += (hash << 15);
    return hash;
}

static int hashmap_compare_entry(const entry_t *a, const entry_t *b) {
    if (a->json_size != b->json_size) {
        return -1;
    }

    if (is_pid_significant(a) && (rb_str_equal(a->pid, b->pid) == Qfalse)) {
        return -1;
    }

    return strncmp(a->json, b->json, a->json_size);
}

static entry_t *copy_entry(const entry_t *entry) {
    entry_t *copied = (entry_t *)malloc(sizeof(entry_t));
    if (copied == NULL) {
        return NULL;
    }
    memcpy(copied, entry, sizeof(entry_t));

    copied->json = malloc(entry->json_size);
    if (copied->json == NULL) {
        free(copied);
        return NULL;
    }

    memcpy(copied->json, entry->json, entry->json_size);

    return copied;
}

static void entry_free(entry_t *entry) {
    free(entry->json);
    free(entry);
}

static void merge_entry(entry_t *found, const entry_t *entry) {
    if (entry->type == sym_gauge) {
        if (entry->multiprocess_mode == sym_min) {
            found->value = min(found->value, entry->value);
        } else if (entry->multiprocess_mode == sym_max) {
            found->value = max(found->value, entry->value);
        } else if (entry->multiprocess_mode == sym_livesum) {
            found->value += entry->value;
        } else {
            found->value = entry->value;
        }
    } else {
        found->value += entry->value;
    }
}

static int process_entry(struct hashmap *map, const entry_t *entry) {
    entry_t *found = entry_hashmap_get(map, entry);
    if (found) {
        merge_entry(found, entry);
    } else {
        entry_t *copy = copy_entry(entry);
        if (copy == NULL) {
            save_exception(rb_eNoMemError, "Failed copying metrics entry");
            return 0;
        }
        entry_hashmap_put(map, copy, copy);  // use the hashmap like hashset actually
    }
    return 1;
}

inline entry_t entry_new(buffer_t *source, uint32_t pos, uint32_t encoded_len, file_t *file_info) {
    entry_t entry = (entry_t){.json = source->buffer + pos,
                              .json_size = encoded_len,
                              .pid = file_info->pid,
                              .multiprocess_mode = file_info->multiprocess_mode,
                              .type = file_info->type,
                              .name_len = 0};

    uint32_t value_offset = encoded_len + padding_length(encoded_len);
    memcpy(&entry.value, entry.json + value_offset, sizeof(double));

    return entry;
}

static int add_parsed_name(entry_t *entry) {
    jsmn_parser parser;
    jsmn_init(&parser);

    jsmntok_t tokens[2];
    memset(&tokens, 0,sizeof(tokens));

    jsmn_parse(&parser, entry->json, entry->json_size, tokens, 2);
    jsmntok_t *name_token = &tokens[1];

    if (name_token->start < name_token->end && name_token->start > 0) {
        entry->name = entry->json + name_token->start;
        entry->name_len = name_token->end - name_token->start;
        return 1;
    }
    return 0;
}

static int entry_lexical_comparator(const entry_t **a, const entry_t **b) {
    size_t min_length = min((*a)->json_size, (*b)->json_size);
    return strncmp((*a)->json, (*b)->json, min_length);
}

void hashmap_setup(struct hashmap *map) {
    hashmap_init(map, (size_t(*)(const void *))hashmap_hash_entry,
                 (int (*)(const void *, const void *))hashmap_compare_entry, 1000);
}

void entries_destroy(struct hashmap *map) {
    struct hashmap_iter *iter;
    for (iter = hashmap_iter(map); iter; iter = hashmap_iter_next(map, iter)) {
        entry_t *entry = (entry_t *)entry_hashmap_iter_get_key(iter);
        entry_free(entry);
    }
}

int process_buffer(file_t *file_info, buffer_t *source, struct hashmap *map) {
    if (source->size < START_POSITION) {
        // nothing to read
        return 1;
    }
    uint32_t used;
    memcpy(&used, source->buffer, sizeof(uint32_t));

    if (used > source->size) {
        save_exception(prom_eParsingError, "source file %s corrupted, used %u > file size %u", file_info->path, used,
                       source->size);
        return 0;
    }

    uint32_t pos = START_POSITION;
    while (pos + sizeof(uint32_t) < used) {
        uint32_t encoded_len;
        memcpy(&encoded_len, source->buffer + pos, sizeof(uint32_t));
        pos += sizeof(uint32_t);

        uint32_t value_offset = encoded_len + padding_length(encoded_len);

        if (pos + value_offset + sizeof(double) > used) {
            save_exception(prom_eParsingError, "source file %s corrupted, used %u < stored data length %u",
                           file_info->path, used, pos + value_offset + sizeof(double));
            return 0;
        }
        entry_t entry = entry_new(source, pos, encoded_len, file_info);

        if (!process_entry(map, &entry)) {
            entries_destroy(map);
            return 0;
        }

        pos += value_offset + sizeof(double);
    }
    return 1;
}

int sort_map_entries(const struct hashmap *map, entry_t ***sorted_entries) {
    size_t num = hashmap_size(map);

    size_t list_size = num * sizeof(entry_t *);
    entry_t **list = malloc(list_size);

    if (list == NULL) {
        save_exception(rb_eNoMemError, "Couldn't allocate %zu memory", list_size);
        return 0;
    }

    size_t cnt = 0;
    struct hashmap_iter *iter;
    for (iter = hashmap_iter(map); iter; iter = hashmap_iter_next(map, iter)) {
        entry_t *entry = (entry_t *)entry_hashmap_iter_get_key(iter);
        if (add_parsed_name(entry)) {
            list[cnt] = entry;
            cnt++;
        }
    }
    if (cnt != num) {
        save_exception(rb_eRuntimeError, "Processed entries %zu != map entries %zu", cnt, num);
        free(list);
        return 0;
    }

    qsort(list, cnt, sizeof(entry_t *), (compare_fn)&entry_lexical_comparator);
    *sorted_entries = list;
    return 1;
}

int is_pid_significant(const entry_t *e) {
    ID mp = e->multiprocess_mode;
    return e->type == sym_gauge && !(mp == sym_min || mp == sym_max || mp == sym_livesum);
}
