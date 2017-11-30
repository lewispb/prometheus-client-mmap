#include <hashmap.h>
#include <file_format.h>
#include <globals.h>
#include <utils.h>
#include <jsmn.h>
#include "file_parsing.h"

//ID sym_gauge;
//ID sym_min;
//ID sym_max;
//ID sym_livesum;

HASHMAP_FUNCS_CREATE(entry, const entry_struct, entry_struct)

typedef int (*compare_fn) (const void *a, const void *b);

inline int is_pid_significant(const entry_struct *a){
    ID mp = a->multiprocess_mode;
    return a->type == sym_gauge && !(mp == sym_min || mp == sym_max || mp == sym_livesum);
}

size_t hashmap_hash_entry(const entry_struct *entry){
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

int hashmap_compare_entry(const entry_struct *a, const entry_struct *b)
{
    if (a->json_size != b->json_size){
        return -1;
    }

    if (is_pid_significant(a) && (rb_str_equal(a->pid, b->pid) == Qfalse)){ //OPTIONAL TODO: optimize rb out
        return -1;
    }

	return strncmp(a->json, b->json, a->json_size);
}

entry_struct *copy_entry(const entry_struct *entry){
    entry_struct *copied = (entry_struct *)malloc(sizeof(entry_struct)); //TODO: check malloc
    if (copied == NULL) {
        return NULL;
    }
    memcpy(copied, entry, sizeof(entry_struct));

    copied->json = malloc(entry->json_size);
    if (copied->json == NULL){
        free(copied);
        return NULL;
    }

    memcpy(copied->json, entry->json, entry->json_size);

    return copied;
}

void entry_free(entry_struct *entry){
    free(entry->json);
    free(entry);
}

void merge_entry(entry_struct *found, const entry_struct *entry){
    if (entry->type == sym_gauge){
        if (entry->multiprocess_mode == sym_min){
            found->value = min(found->value, entry->value);
        } else if (entry->multiprocess_mode == sym_max) {
            found->value = max(found->value, entry->value);
        } else if (entry->multiprocess_mode == sym_livesum) {
            found->value += entry->value;
        } else {
            found->value += entry->value; //TODO: this shouldn't happen
        }
    } else {
        found->value += entry->value;
    }
}

int process_entry(struct hashmap *map, const entry_struct *entry){
    entry_struct *found = entry_hashmap_get(map, entry);
    if (found){
        merge_entry(found, entry);
    } else {
        entry_struct *copy = copy_entry(entry);
        if (copy == NULL) {
            save_exception(rb_eNoMemError, "Failed copying metrics entry");
            return 0;
        }
        entry_hashmap_put(map, copy, copy); // use the hashmap like hashset actually
    }
    return 0;
}

inline entry_struct entry_new(char* json, size_t json_size, double value, uint32_t pid){
    return (entry_struct) { .json = json, .json_size = json_size, .pid = pid, .value = value, .name_len = 0 };
}

void add_parsed_name(entry_struct *entry){
    jsmn_parser parser;
    jsmn_init(&parser);

    jsmntok_t t[2];
    int r = jsmn_parse(&parser, entry->json, entry->json_size, t, 2);

    if (r < 1) {
        //TODO: better handle this case
    }

    entry->name = entry->json + t[1].start;
    entry->name_len = t[1].end - t[1].start;
}

int entry_lexical_comparator(const entry_struct **a, const entry_struct **b){
    size_t min_length = min((*a)->json_size, (*b)->json_size);
    return strncmp((*a)->json, (*b)->json, min_length);
}

// public functions

void hashmap_setup(struct hashmap *map){
  hashmap_init(map, (size_t (*)(const void *))hashmap_hash_entry, (int (*)(const void *, const void *))hashmap_compare_entry, 1000);
}

void entries_destroy(struct hashmap *map){
    struct hashmap_iter *iter;
    for (iter = hashmap_iter(map); iter; iter = hashmap_iter_next(map, iter)) {
        entry_struct *entry = (entry_struct *)entry_hashmap_iter_get_key(iter);
        entry_free(entry);
        free(entry);
    }
}

int process_buffer(file_t *file_info, buffer_t *source, struct hashmap *map){
    if (source->size < START_POSITION) {
        // nothing to read
        return 1;
    }
    uint32_t used;
    memcpy(&used, source->buffer, sizeof(uint32_t));

    if (used > source->size){
        //TODO: add custom parsing error
        save_exception(rb_eRuntimeError, "source file %s corrupted, used %u > file size %u",
            file_info->path, used, source->size);
        return 0;
    }

    uint32_t pos = START_POSITION;
    while (pos + sizeof(uint32_t) < used) {
        uint32_t encoded_len;
        memcpy(&encoded_len, source->buffer + pos, sizeof(uint32_t));
        pos += sizeof(uint32_t);

        uint32_t value_offset = encoded_len + padding_length(encoded_len);

        if (pos + value_offset + sizeof(double) > used) {
            //TODO: add custom parsing error
            save_exception(rb_eRuntimeError, "source file %s corrupted, used %u < stored data length %u",
                        file_info->path, used, pos + value_offset + sizeof(double));
            return 0;
        }

        entry_struct entry = entry_new(source->buffer + pos, encoded_len, 0, 0.0);

        entry.multiprocess_mode = file_info->multiprocess_mode;
        entry.pid = file_info->pid;
        entry.type = file_info->type;

        *(entry.json + encoded_len) = '\0'; // TODO: NONO

        pos += value_offset;
        memcpy(&entry.value, source->buffer + pos, sizeof(double)); //too

        if (!process_entry(map, &entry)) {
            entries_destroy(map);
            return 0;
        }

        pos += sizeof(double);
    }
    return 1;
}

int sort_map_entries(const struct hashmap *map, entry_struct ***sorted_entries){
    size_t num = hashmap_size(map);

    size_t list_size = num * sizeof(entry_struct *);
    entry_struct **list = malloc(list_size);

    if (list == NULL){
        save_exception(rb_eNoMemError, "Couldn't allocate %zu memory", list_size);
        return 0;
    }

    size_t cnt = 0;
    struct hashmap_iter *iter;
    for (iter = hashmap_iter(map); iter; iter = hashmap_iter_next(map, iter)) {
        entry_struct *entry = (entry_struct *)entry_hashmap_iter_get_key(iter);
        add_parsed_name(entry);

        list[cnt] = entry;
        cnt++;
    }
    if (cnt != num){
        save_exception(rb_eRuntimeError, "Processed entries %zu != map entries %zu", cnt, num);
        free(list);
        return 0;
    }

    qsort(list, cnt, sizeof(entry_struct *), (compare_fn)&entry_lexical_comparator);
    *sorted_entries = list;
    return 1;
}

