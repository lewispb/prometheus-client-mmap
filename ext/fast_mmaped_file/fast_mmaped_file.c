#include <ruby.h>
#include <ruby/intern.h>
#include <sys/mman.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>

#include "mmap.h"

#ifdef UNUSED
#elif defined(__GNUC__)
#define UNUSED(x) UNUSED_ ## x __attribute__((unused))
#elif defined(__LCLINT__)
#define UNUSED(x) /*@unused@*/ x
#else
#define UNUSED(x) x
#endif

VALUE MMAPED_FILE = Qnil;

#define START_POSITION 8
#define INITIAL_SIZE (2 * sizeof(int32_t))

int open_and_extend_file(mm_ipc *i_mm, size_t len) {
    int fd;

    if ((fd = open(i_mm->t->path, i_mm->t->smode)) == -1) {
        rb_raise(rb_eArgError, "Can't open %s", i_mm->t->path);
    }

    if (lseek(fd, len - i_mm->t->len - 1, SEEK_END) == -1) {
        close(fd);
        rb_raise(rb_eIOError, "Can't lseek %lu", len - i_mm->t->len - 1);
    }

    if (write(fd, "\000", 1) != 1) {
        close(fd);
        rb_raise(rb_eIOError, "Can't extend %s", i_mm->t->path);
    }

    return fd;
}

void expand(mm_ipc *i_mm, size_t len) {
    if (len < i_mm->t->len) {
        rb_raise(rb_eArgError, "Can't reduce the size of mmap");
    }

    if (munmap(i_mm->t->addr, i_mm->t->len)) {
        rb_raise(rb_eArgError, "munmap failed");
    }

    int fd = open_and_extend_file(i_mm, len);

    i_mm->t->addr = mmap(0, len, i_mm->t->pmode, i_mm->t->vscope, fd, i_mm->t->offset);

    if (i_mm->t->addr == MAP_FAILED) {
        close(fd);
        rb_raise(rb_eArgError, "mmap failed");
    }

    if (close(fd) == -1) {
        rb_raise(rb_eArgError, "Can't close %s", i_mm->t->path);
    }

    if ((i_mm->t->flag & MM_LOCK) && mlock(i_mm->t->addr, len) == -1) {
        rb_raise(rb_eArgError, "mlock(%d)", errno);
    }
    i_mm->t->len = len;
    i_mm->t->real = len;
}

inline uint32_t padding_length(uint32_t key_length) {
    return 8 - (sizeof(uint32_t) + key_length) % 8; // padding | 8 byte aligned
}

void save_entry(mm_ipc *i_mm, uint32_t offset, VALUE key, VALUE value){
    uint32_t key_length = (uint32_t)RSTRING_LEN(key);

    char *pos = (char *)i_mm->t->addr + offset;

    memcpy(pos, &key_length, sizeof(uint32_t));
    pos += sizeof(uint32_t);

    memmove(pos, StringValuePtr(key), key_length);
    pos += key_length;

    memset(pos, ' ', padding_length(key_length));
    pos += padding_length(key_length);

    double val = NUM2DBL(value);
    memcpy(pos, &val, sizeof(double));
}

inline uint32_t load_used(mm_ipc *i_mm) {
    uint32_t used = *((uint32_t *)i_mm->t->addr);

    if (used == 0) {
        used = START_POSITION;
    }
    return used;
}

inline void save_used(mm_ipc *i_mm, uint32_t used) {
    *((uint32_t *)i_mm->t->addr) = used;
}

VALUE method_load_used(VALUE self) {
    mm_ipc *i_mm;

    GET_MMAP(self, i_mm, MM_MODIFY);
    return UINT2NUM(load_used(i_mm));
}

VALUE method_save_used(VALUE self, VALUE value) {
    Check_Type(value, T_FIXNUM);
    mm_ipc *i_mm;

    GET_MMAP(self, i_mm, MM_MODIFY);

    if (i_mm->t->len < INITIAL_SIZE) {
        expand(i_mm, INITIAL_SIZE);
    }

    save_used(i_mm, NUM2UINT(value));
    return value;
}

VALUE method_add_entry(VALUE self, VALUE positions, VALUE key, VALUE value) {
    Check_Type(positions, T_HASH);
    Check_Type(key, T_STRING);

    VALUE position = rb_hash_lookup(positions, key);
    if (position != Qnil){
        return position;
    }

    mm_ipc *i_mm;
    GET_MMAP(self, i_mm, MM_MODIFY);

    if (i_mm->t->flag & MM_FROZEN) {
        rb_error_frozen("mmap");
    }

    if (RSTRING_LEN(key) > UINT32_MAX) {
        rb_raise(rb_eArgError, "string length gt %u", UINT32_MAX);
    }

    uint32_t key_length = (uint32_t)RSTRING_LEN(key);
    uint32_t value_offset = sizeof(uint32_t) + key_length + padding_length(key_length);
    uint32_t entry_length = value_offset + sizeof(double);

    uint32_t used = load_used(i_mm);
    while (i_mm->t->len < (used + entry_length)) {
        expand(i_mm, i_mm->t->len * 2);
    }

    save_entry(i_mm, used, key, value);
    save_used(i_mm, used + entry_length);
    return rb_hash_aset(positions, key, INT2NUM(used + value_offset));
}

VALUE method_get_double(VALUE self, VALUE index) {
    mm_ipc *i_mm;
    GET_MMAP(self, i_mm, MM_MODIFY);

    Check_Type(index, T_FIXNUM);
    size_t idx = NUM2UINT(index);

    if ((i_mm->t->real + sizeof(double)) <= idx) {
        rb_raise(rb_eIndexError, "index %ld out of string", idx);
    }

    double tmp;

    memcpy(&tmp, (char *)i_mm->t->addr + idx, sizeof(double));
    return DBL2NUM(tmp);
}

#include <jsmn.h>

#define min(a,b) \
    ({ __typeof__ (a) _a = (a); \
       __typeof__ (b) _b = (b); \
     _a < _b ? _a : _b; })

VALUE token_to_s(char* json, jsmntok_t *t){
    int len = t->end - t->start;
    if (len == 0) {
        return rb_str_new_literal("");
    } else {
        return rb_str_new(json + t->start, t->end - t->start);
    }
}

typedef struct {
    VALUE name;
    VALUE metric;
    VALUE labels;
} parsed_entries;

parsed_entries fast_json_parse(char* json, size_t json_size){
    jsmn_parser parser;
    jsmn_init(&parser);

    jsmntok_t t[128];
    int r = jsmn_parse(&parser, json, json_size, t, sizeof(t)/sizeof(t[0]));

    if (r < 3) {
        return (parsed_entries){}; //TODO: better handle this case
    }

    VALUE labels = rb_hash_new();
    int label_cnt = (r-5)/2;
    //TODO: (r - 4) % 2 == 0

    for(int i = 0; i < label_cnt; i++){
        int key = 4 + i;
        int val = 5 + label_cnt + i;
        //TODO: add type checks

        if (strncmp("null", json + t[val].start, min(4, t[val].end - t[val].start)) == 0) {
            rb_hash_aset(labels, token_to_s(json, &t[key]), Qnil);
        } else {
            rb_hash_aset(labels, token_to_s(json, &t[key]), token_to_s(json, &t[val]));
        }
    }

    return (parsed_entries) { .name = token_to_s(json, &t[1]), .metric = token_to_s(json, &t[2]), .labels = labels };
}




VALUE method_fast_entries(VALUE UNUSED(self), VALUE _data){
    Check_Type(_data, T_STRING);

    char *data = StringValuePtr(_data);
    uint64_t data_len = RSTRING_LEN(_data);

    uint32_t used;
    memcpy(&used, data, sizeof(uint32_t));

    uint32_t pos = START_POSITION;

    while (pos < used && (pos + 2*sizeof(uint32_t)) < data_len) {
        uint32_t encoded_len, first_bytes;
        memcpy(&encoded_len, data + pos, sizeof(uint32_t));
        pos += sizeof(uint32_t);

        memcpy(&first_bytes, data + pos, sizeof(uint32_t));
        if (encoded_len == 0 || first_bytes == 0){
            pos += 8;
            continue; // do not parse empty data
        }

        uint32_t value_offset = encoded_len + padding_length(encoded_len);
        parsed_entries en = fast_json_parse(data + pos, encoded_len);

        double value;
        pos += value_offset;
        memcpy(&value, data + pos, sizeof(double));

        rb_yield_values(4, en.name, en.metric, en.labels, DBL2NUM(value));

        pos += sizeof(double);
    }

    return Qnil;
}

#include <hashmap.h>


typedef struct {
    char *json;
    size_t json_size;
    ID multiprocess_mode;
    ID type;
    VALUE pid;
    double value;
} entry_struct;



inline entry_struct entry_new(char* json, size_t json_size, double value, uint32_t pid){
//    jsmn_parser parser;
//    jsmn_init(&parser);
//
//    jsmntok_t t[2];
//    int r = jsmn_parse(&parser, json, json_size, t, 2);
//
//    if (r < 1) {
//        return (entry_struct){}; //TODO: better handle this case
//    }

    return (entry_struct) { .json = json, .json_size = json_size, .pid = pid, .value = value };
}

ID sym_min;
ID sym_max;
ID sym_livesum;
ID sym_gauge;

HASHMAP_FUNCS_CREATE(entry, const entry_struct, entry_struct)


size_t hashmap_hash_entry(const entry_struct *entry){
//	size_t hash = entry->pid;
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

inline int is_pid_significant(const entry_struct *a){
    ID mp = a->multiprocess_mode;
    return !(mp == sym_min || mp == sym_max || mp == sym_livesum);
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

typedef struct {
    char *data;
    uint64_t length;
    uint32_t used;
} source_struct;


source_struct to_source(VALUE _data){
    char *data = StringValuePtr(_data);
    uint64_t data_len = RSTRING_LEN(_data);

    uint32_t used = 0;
    if (data_len > sizeof(uint32_t)) {
        memcpy(&used, data, sizeof(uint32_t));
    }

    return (source_struct) { .data = data, .length = data_len, .used = used };
}


entry_struct *entry_alloc_func(const entry_struct *entry){
    entry_struct *copied = (entry_struct *)malloc(sizeof(entry_struct)); //TODO: check malloc

    memcpy(copied, entry, sizeof(entry_struct));
    return (void *)copied;
}

void entry_free_func(void *key){
    free(key); // TODO: free stuff
}

inline double maxv(double a, double b){
    if (a > b) {
        return a;
    } else {
        return b;
    }
}

inline double minv(double a, double b){
    if (a < b) {
        return a;
    } else {
        return b;
    }
}

void merge_entry(entry_struct *found, const entry_struct *entry, ID multiprocess_mode, ID type){
    if (type == sym_gauge){
        if (multiprocess_mode == sym_min){
            found->value = minv(found->value, entry->value);
        } else if (multiprocess_mode == sym_max) {
            found->value = maxv(found->value, entry->value);
        } else if (multiprocess_mode == sym_livesum) {
            found->value += entry->value;
        } else {
            found->value += entry->value; //TODO: this shouldn't happen
        }
    } else {
        found->value += entry->value;
    }
}

void process_entry(struct hashmap *map, const entry_struct *entry, ID multiprocess_mode, ID type){
    entry_struct *found = entry_hashmap_get(map, entry);
    if (found){
        merge_entry(found, entry, multiprocess_mode, type);
    } else {
        entry_struct *copy = entry_alloc_func(entry);
        entry_hashmap_put(map, copy, copy);
    }
}

void to_metrics(struct hashmap *map, VALUE _data, ID multiprocess_mode, ID type, VALUE pid){
    Check_Type(_data, T_STRING);

    source_struct source = to_source(_data);

    uint32_t pos = START_POSITION;

    while (pos < source.used && (pos + 2*sizeof(uint32_t)) < source.length) {
        uint32_t encoded_len, first_bytes;
        memcpy(&encoded_len, source.data + pos, sizeof(uint32_t));
        pos += sizeof(uint32_t);

        memcpy(&first_bytes, source.data + pos, sizeof(uint32_t));
        if (encoded_len == 0 || first_bytes == 0){
            pos += 8;
            continue; // do not parse empty data
        }

        entry_struct entry = entry_new(source.data + pos, encoded_len, 0, 0.0);

        entry.multiprocess_mode = multiprocess_mode;
        entry.pid = pid;
        entry.type = type;

        *(entry.json + encoded_len) = '\0';
//        printf("%s \n", entry.json);
//        printf("%d\n", source.used);

        uint32_t value_offset = encoded_len + padding_length(encoded_len);
        pos += value_offset;
        memcpy(&entry.value, source.data + pos, sizeof(double)); //too

        process_entry(map, &entry, multiprocess_mode, type);

        pos += sizeof(double);
    }
}

ID sym_pid;
ID sym_samples;
ID sym_key_name;

VALUE method_to_metrics(VALUE UNUSED(self), VALUE data_list){
    struct hashmap map;
    hashmap_init(&map, (size_t (*)(const void *))hashmap_hash_entry, (int (*)(const void *, const void *))hashmap_compare_entry, 1000);

    for(int i =0; i< RARRAY_LEN(data_list); i++){
        VALUE data_inner = RARRAY_PTR(data_list)[i];
        VALUE data = RARRAY_PTR(data_inner)[0]; //TODO: handle less than 4 items

        ID multiprocess_mode = rb_sym2id(RARRAY_PTR(data_inner)[1]);
        ID type = rb_sym2id(RARRAY_PTR(data_inner)[2]);
        VALUE pid = RARRAY_PTR(data_inner)[3];

        to_metrics(&map, data, multiprocess_mode, type, pid);
    }
//
    struct hashmap_iter *iter;
    VALUE rv = rb_hash_new();

    for (iter = hashmap_iter(&map); iter; iter = hashmap_iter_next(&map, iter)) {
//        printf("%s\n", entry_hashmap_iter_get_key(iter)->json);
        const entry_struct *entry = entry_hashmap_iter_get_key(iter);
        parsed_entries pe = fast_json_parse(entry->json, entry->json_size);

        VALUE inner = rb_hash_lookup(rv, pe.name);
        if (inner == Qnil){
            inner = rb_hash_new();
            rb_hash_aset(rv, pe.name, inner);
            rb_hash_aset(inner, ID2SYM(sym_samples), rb_hash_new());
        }

        VALUE samples = rb_hash_lookup(inner, ID2SYM(sym_samples));

        rb_hash_aset(pe.labels, ID2SYM(sym_key_name), pe.metric);
        if (is_pid_significant(entry)){
            rb_hash_aset(pe.labels, ID2SYM(sym_pid), entry->pid);
        }

        rb_hash_aset(samples, pe.labels, DBL2NUM(entry->value));

//
//        if (strncmp("null", json + t[val].start, min(4, t[val].end - t[val].start)) == 0) {
//            rb_hash_aset(labels, token_to_s(json, &t[key]), Qnil);
//        } else {
//            rb_hash_aset(labels, token_to_s(json, &t[key]), token_to_s(json, &t[val]));
//        }
    }

    hashmap_destroy(&map);
    return rv;
}


void Init_fast_mmaped_file() {
    sym_gauge = rb_intern("gauge");
    sym_min = rb_intern("min");
    sym_max = rb_intern("max");
    sym_livesum = rb_intern("livesum");
    sym_pid = rb_intern("pid");
    sym_samples = rb_intern("samples");

    sym_key_name = rb_intern("__key_name");


    MMAPED_FILE = rb_define_module("FastMmapedFile");
    rb_define_singleton_method(MMAPED_FILE, "fast_entries", method_fast_entries, 1);
    rb_define_singleton_method(MMAPED_FILE, "to_metrics", method_to_metrics, 1);

    rb_define_method(MMAPED_FILE, "get_double", method_get_double, 1);
    rb_define_method(MMAPED_FILE, "used", method_load_used, 0);
    rb_define_method(MMAPED_FILE, "used=", method_save_used, 1);
    rb_define_method(MMAPED_FILE, "add_entry", method_add_entry, 3);
}
