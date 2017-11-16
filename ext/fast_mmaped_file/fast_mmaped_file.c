#include <ruby.h>
#include <ruby/intern.h>
#include <sys/mman.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>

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

void expand(mm_ipc *i_mm, size_t len){
    int fd;
    if (munmap(i_mm->t->addr, i_mm->t->len)) {
        rb_raise(rb_eArgError, "munmap failed");
    }
    if ((fd = open(i_mm->t->path, i_mm->t->smode)) == -1) {
        rb_raise(rb_eArgError, "Can't open %s", i_mm->t->path);
    }

    if (len < i_mm->t->len) {
        rb_raise(rb_eArgError, "Can't reduce the size of mmap");
    }

    if (lseek(fd, len - i_mm->t->len - 1, SEEK_END) == -1) {
        rb_raise(rb_eIOError, "Can't lseek %lu", len - i_mm->t->len - 1);
    }
    if (write(fd, "\000", 1) != 1) {
        rb_raise(rb_eIOError, "Can't extend %s", i_mm->t->path);
    }

    i_mm->t->addr = mmap(0, len, i_mm->t->pmode, i_mm->t->vscope, fd, i_mm->t->offset);
    close(fd);

    if (i_mm->t->addr == MAP_FAILED) {
        rb_raise(rb_eArgError, "mmap failed");
    }

    if ((i_mm->t->flag & MM_LOCK) && mlock(i_mm->t->addr, len) == -1) {
        rb_raise(rb_eArgError, "mlock(%d)", errno);
    }
    i_mm->t->len = len;
    i_mm->t->real = len;
}

VALUE method_add_entry(VALUE self, VALUE positions, VALUE key, VALUE value) {
    Check_Type(positions, T_HASH);
    Check_Type(key, T_STRING);
    VALUE position = rb_hash_lookup(positions, key);
    if (position != Qnil){
        return position;
    }

    mm_ipc *i_mm;
    GetMmap(self, i_mm, MM_MODIFY);

    if ((i_mm->t->len) < sizeof(int32_t)) {
        expand(i_mm, sizeof(int32_t)); // TODO: better size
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

    if (i_mm->t->len < new_used) {
        expand(i_mm, i_mm->t->len * 2);
    }

    //TODO: add checks if mmap can be written to

    char *pos = (char *)i_mm->t->addr + used;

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
