#include <ruby.h>
#include "mmap.h"

VALUE MMAPED_FILE = Qnil;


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

void Init_fast_mmaped_file() {
    MMAPED_FILE = rb_define_module("FastMmapedFile");
    rb_define_method(MMAPED_FILE, "get_double", method_get_double, 1);
}
