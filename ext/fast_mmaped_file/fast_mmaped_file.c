#include <ruby.h>
#include <ruby/intern.h>
#include "mmap.h"

VALUE MMAPED_FILE = Qnil;

#define START_POSITION 8

VALUE rb_hash_has_key(VALUE hash, VALUE key);

VALUE method_get_double(VALUE self, VALUE index) {
    mm_ipc *i_mm;
    GetMmap(self, i_mm, MM_MODIFY);

    Check_Type(index, T_FIXNUM);
    size_t idx = NUM2UINT(index);

    if ((i_mm->t->real + sizeof(double)) <= idx) {
        rb_raise(rb_eIndexError, "index %ld out of string", idx);
    }

    double tmp;

    memcpy(&tmp, (char *)i_mm->t->addr + idx, sizeof(double));
    return DBL2NUM(tmp);
}

VALUE method_add_entry(VALUE self, VALUE positions, VALUE key, VALUE value) {
    Check_Type(positions, T_HASH);
    Check_Type(key, T_STRING);
    VALUE position = rb_hash_lookup(positions, key);
    if (position != Qnil){
        return position;
    }


//    Check_Type(value, T_FLOAT); //TODO: will float catch DOUBLE ?

    mm_ipc *i_mm;
    GetMmap(self, i_mm, MM_MODIFY);

    if ((i_mm->t->real) < sizeof(int32_t)) {
        rb_raise(rb_eRuntimeError, "mmaped file too small %ld", i_mm->t->real);
    }

    uint32_t used = 0;

    memcpy(&used, (char *)i_mm->t->addr, sizeof(uint32_t));

    if (used == 0){
        used = START_POSITION;
    }

    long slen = RSTRING_LEN(key);
    uint32_t padding_length = 8 - (slen + 4) % 8; // padding | 8 byte aligned
    //TODO: check slen if its less than uint32 throw exception otherwise
    uint32_t entry_length = (uint32_t)slen;
    uint32_t new_used = used + sizeof(uint32_t) + entry_length + padding_length + sizeof(double);

    if (i_mm->t->real < new_used) {
        rb_raise(rb_eRuntimeError, "mmaped file too small %ld", i_mm->t->real);
    }

    //TODO: add checks if mmap can be written to

    char *pos = (char *)i_mm->t->addr + used;
//    rb_raise(rb_eRuntimeError, "ugh %d %ld %u ", used, i_mm->t->real, entry_length);

    memcpy(pos, &entry_length, sizeof(uint32_t));
    pos += sizeof(uint32_t);

    memmove(pos, StringValuePtr(key), slen);
    pos += slen;

    memset(pos, ' ', padding_length);
    pos += padding_length;

    double val = NUM2DBL(value);
    memcpy(pos, &val, sizeof(double));


    position = INT2NUM(new_used - 8);
    rb_hash_aset(positions, key, position);

    memcpy((char *)i_mm->t->addr, &new_used, sizeof(uint32_t));

    return position;
}


void Init_fast_mmaped_file() {
    MMAPED_FILE = rb_define_module("FastMmapedFile");
    rb_define_method(MMAPED_FILE, "get_double", method_get_double, 1);
    rb_define_method(MMAPED_FILE, "add_entry", method_add_entry, 3);
}
