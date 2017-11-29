#include <ruby.h>
#include <ruby/intern.h>

#include <unused.h>
#include <value_access.h>

VALUE MMAPED_FILE = Qnil;

#include <jsmn.h>

#define min(a,b) \
    ({ __typeof__ (a) _a = (a); \
       __typeof__ (b) _b = (b); \
     _a < _b ? _a : _b; })

#define max(a,b) \
    ({ __typeof__ (a) _a = (a); \
       __typeof__ (b) _b = (b); \
     _a > _b ? _a : _b; })

VALUE token_to_s(char* json, jsmntok_t *t){
    int len = t->end - t->start;
    if (len == 0) {
        return rb_str_new_literal("");
    } else {
        return rb_str_new(json + t->start, t->end - t->start);
    }
}

void save_exception(VALUE exception, const char *fmt, ...){
    va_list args;

    va_start(args, fmt);
    VALUE message = rb_vsprintf(fmt, args);
    va_end(args);

    VALUE current_thread = rb_thread_current();
    rb_thread_aset(current_thread, rb_intern("prometheus_last_exception"), exception);
    rb_thread_aset(current_thread, rb_intern("prometheus_last_exception_message"), message);
}

void raise_last_exception(){
    VALUE current_thread = rb_thread_current();
    VALUE exception = rb_thread_aref(current_thread, rb_intern("prometheus_last_exception"));
    VALUE message = rb_thread_aref(current_thread, rb_intern("prometheus_last_exception_message"));
    if (exception != Qnil) {
        rb_raise(exception, StringValueCStr(message));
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
    char *name;
    size_t name_len;
    double value;
} entry_struct;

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

ID sym_min;
ID sym_max;
ID sym_livesum;
ID sym_gauge;

HASHMAP_FUNCS_CREATE(entry, const entry_struct, entry_struct)

size_t hashmap_hash_entry(const entry_struct *entry){
//	size_t hash = entry->pid; //TODO :too many collisions ?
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
    return a->type == sym_gauge && !(mp == sym_min || mp == sym_max || mp == sym_livesum);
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
    FILE fd;
    size_t length;
    char *path;

    // Information processed from file path
    ID multiprocess_mode;
    ID type;
    VALUE PID;
} file_t;


int file_open(file_t *file, const char *filepath){
    file->fd = fopen(filepath, "r");
    memcpy(&file->path, filepath, strlen(filepath));

    if (file->fd == null){
        save_exception(rb_eArgError, "Can't open %s, errno: %d", filepath, errno);

        return 0;
    }

    if (fseek(file->fd, 0, SEEK_END) != 0) {
        fclose(file->fd);
        save_exception(rb_eIOError, "Can't fseek SEEK_END, errno: %d", 0, errno);

        return 0;
    }
    file->length = ftell(fd);

    // go to start
    if (fseek(file->fd, 0L, SEEK_SET) != 0) {
        fclose(file->fd);
        save_exception(rb_eIOError, "Can't fseek %zu, errno: %d", 0, errno);

        return 0;
    }

    return 1;
}

int file_close(file_t *file){
    free(file->path);
    if (fclose(file->fd) != 0) {
        save_exception(rb_eIOError, "Can't fclose file, errno: %d", 0, errno);
        return 0;
    }
    return 1;
}


typedef struct {
    char *buffer;
    size_t size;
    size_t capacity;
} buffer_t;

int read_from_file(const file_t *source, buffer_t *data){
    data->size = 0;
    if (data->buffer == NULL){
        data->buffer = malloc(source->length);
        if (data->buffer == NULL){
            save_exception(rb_eIOError, "Can't malloc %zu, errno: %d", source->length, errno);
            return 0;
        }

        data->capacity = source->length;
    } else if (data->capacity < source->length){
        data->buffer = realloc(data->buffer, source->length);
        if (data->buffer == NULL){
            save_exception(rb_eIOError, "Can't realloc %zu, errno: %d", source->length, errno);
            return 0;
        }

        data->capacity = source->length;
    }

    data->size = fread(data->buffer, sizeof(char), bufsize, source->fd);

    if (fseek(file->fd, 0L, SEEK_SET) != 0) {
        fclose(file->fd);
        save_exception(rb_eIOError, "Can't fseek %zu, errno: %d", 0, errno);

        return 0;
    }
    return 1;
}

entry_struct *entry_alloc_func(const entry_struct *entry){
    entry_struct *copied = (entry_struct *)malloc(sizeof(entry_struct)); //TODO: check malloc

    memcpy(copied, entry, sizeof(entry_struct));
    return (void *)copied;
}

void entry_free_func(void *key){
    free(key); // TODO: free stuff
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

int file_open_from_params(file_t *file, VALUE params){
    if (rb_ary_length(params) != 5){
        save_exception(rb_eArgError, "wrong number of arguments %lu instead of 5", rb_ary_length(params));
        return 0;
    }

    VALUE filepath = rb_ary_at(1);

    file->multiprocess_mode = rb_sym2id(rb_ary_at(2));
    file->type = rb_sym2id(rb_ary_at(3));
    file->pid = rb_ary_at(4);

    return file_open(file, StringValueCStr(filepath));
}

int process_file(file_t *file, struct hashmap *map, buffer_t *reading_buffer){
    file_t file;
    if (!file_open(&file, filepath))    {
        return 0;
    }

    if (read_from_file(reading_buffer, file)){

    } else {
        file_close(&file);
        return 0;
    }

    if (!file_close(&file)){
        return 0;
    }
    return 1;
}

int process_buffer(file_t *file_info, buffer_t *source){
    if (source->size < START_POSITION) {
        // notrhing to read
        return 1;
    }
    uint32_t used;
    memcpy(&used, source->data, sizeof(uint32_t));

    if (used > source->size){
        //TODO: add custom parsing error
        save_exception(rb_eRuntimeError, "source file %s corrupted, used %u > file size %u",
            file_info->path, used, source->size);
        return 0;
    }

    uint32_t pos = START_POSITION;
    while (pos + sizeof(uint32_t) < used) {
        uint32_t encoded_len;
        memcpy(&encoded_len, source.data + pos, sizeof(uint32_t));
        pos += sizeof(uint32_t);

        uint32_t value_offset = encoded_len + padding_length(encoded_len);

        if (pos + value_offset + sizeof(double) < used) {
            //TODO: add custom parsing error
            save_exception(rb_eRuntimeError, "source file %s corrupted, used %u < stored data length %u",
                        used, pos + value_offset + sizeof(double));
            return 0;
        }

        entry_struct entry = entry_new(source.data + pos, encoded_len, 0, 0.0);

        entry.multiprocess_mode = multiprocess_mode;
        entry.pid = pid;
        entry.type = type;

        *(entry.json + encoded_len) = '\0';

        uint32_t value_offset = encoded_len + padding_length(encoded_len);
        pos += value_offset;
        memcpy(&entry.value, source.data + pos, sizeof(double)); //too

        process_entry(map, &entry, multiprocess_mode, type);

        pos += sizeof(double);
    }
}

int not_null(const entry_struct *entry, const jsmntok_t *t){
    return strncmp("null", entry->json + t->start, min(4, t->end - t->start)) != 0;
}

inline void append_token(VALUE string, const entry_struct *entry, const jsmntok_t *t){
    rb_str_cat(string, entry->json + t->start, t->end - t->start); //TODO: add token sanity checks
}

void append_entry(VALUE string, const entry_struct *entry){
    jsmn_parser parser;
    jsmn_init(&parser);

    jsmntok_t t[128]; //TODO: document how many labels we can process
    int r = jsmn_parse(&parser, entry->json, entry->json_size, t, sizeof(t)/sizeof(t[0]));

    if (r < 3) {
        return; //TODO: better handle this case
    }

    //TODO: check (r - 4) % 2 == 0
    int label_cnt = (r-5)/2;

    append_token(string, entry, &t[2]);
    if (label_cnt > 0){
        rb_str_cat(string, "{", 1);

        for(int i = 0; i < label_cnt; i++){
            int key = 4 + i;
            int val = 5 + label_cnt + i;
            //TODO: add type checks
            rb_str_cat(string, "\"", 1);
            append_token(string, entry, &t[key]);
            rb_str_cat(string, "\"=", 2);

            if (not_null(entry, &t[val])){
                rb_str_cat(string, "\"", 1);
                append_token(string, entry, &t[val]);
                rb_str_cat(string, "\"", 1);
            }

            if (i < label_cnt - 1){
                rb_str_cat(string, ",", 1);
            }
        }
        rb_str_cat(string, "}", 1);
    }

    char value[255];
    int written = snprintf(value, sizeof(value), " %g\n", entry->value);
    rb_str_cat(string, value, written);
}

void append_entry_head(VALUE string, const entry_struct *entry){
    static const char help_beg[] = "# HELP ";
    static const char help_fin[] = " Multiprocess metric\n";

    rb_str_cat(string, help_beg, sizeof(help_beg));
    rb_str_cat(string, entry->name, entry->name_len);
    rb_str_cat(string, help_fin, sizeof(help_fin));

    static const char type_beg[] = "# TYPE ";

    rb_str_cat(string, type_beg, sizeof(type_beg));
    rb_str_cat(string, entry->name, entry->name_len);
    rb_str_cat(string, " ", 1);
    rb_str_cat2(string, rb_id2name(entry->type));
    rb_str_cat(string, "\n", 1);
}



ID sym_pid;
ID sym_samples;
ID sym_key_name;

int entry_lexical_comparator(const entry_struct **a, const entry_struct **b){
    size_t min_length = min((*a)->json_size, (*b)->json_size);
    return strncmp((*a)->json, (*b)->json, min_length);
}

typedef int (*compare_fn) (const void *a, const void *b);

VALUE method_to_metrics(VALUE UNUSED(self), VALUE data_list){
    struct hashmap map;
    hashmap_init(&map, (size_t (*)(const void *))hashmap_hash_entry, (int (*)(const void *, const void *))hashmap_compare_entry, 1000);

    for(int i =0; i< RARRAY_LEN(data_list); i++){
        VALUE data_inner = RARRAY_PTR(data_list)[i];
        VALUE data = RARRAY_PTR(data_inner)[0]; //TODO: handle less than 4 items
        VALUE filepath = RARRAY_PTR(data_inner)[1];

        ID multiprocess_mode = rb_sym2id(RARRAY_PTR(data_inner)[2]);
        ID type = rb_sym2id(RARRAY_PTR(data_inner)[3]);
        VALUE pid = RARRAY_PTR(data_inner)[4];

        to_metrics(&map, filepath, multiprocess_mode, type, pid);
    }
//
    struct hashmap_iter *iter;

    size_t num = hashmap_size(&map);

    size_t list_size = num * sizeof(entry_struct *);
    entry_struct **list = malloc(list_size);
    memset(list, 0, list_size);

    size_t cnt = 0;
    for (iter = hashmap_iter(&map); iter; iter = hashmap_iter_next(&map, iter)) {
        entry_struct *entry = (entry_struct *)entry_hashmap_iter_get_key(iter);
        add_parsed_name(entry);

        list[cnt] = entry;
        cnt++;
    }

    qsort(list, num, sizeof(entry_struct *), (compare_fn)&entry_lexical_comparator);

    VALUE rv = rb_str_new("", 0);

    char *previous_name = NULL;
    size_t previous_name_len = 0;
    entry_struct *previous = NULL;

    for(size_t i = 0; i < num; i ++){
        entry_struct *entry = list[i];
        if (!previous_name || strncmp(entry->name, previous_name, min(previous_name_len, entry->name_len)) != 0) {
            previous_name = entry->name;
            previous_name_len = entry->name_len;
            previous = entry;
            append_entry_head(rv, entry);
        }

        append_entry(rv, entry);
    }

    free(list);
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
