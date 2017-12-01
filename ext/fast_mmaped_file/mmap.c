#include <ruby.h>
#include <ruby/util.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <errno.h>
#include <utils.h>

#include "mmap.h"

#if 0
#include <stdio.h>
#define DEBUGF(format, ...) printf("%d: " format "\n", __LINE__, __VA_ARGS__)
#else
#define DEBUGF(format, ...)
#endif

typedef struct {
    VALUE obj, *argv;
    ID id;
    int flag, argc;
} mm_bang;

static void mm_lock(mm_ipc *UNUSED(a), int UNUSED(b)){
}

static void mm_unlock(mm_ipc *UNUSED(a)){

}

static VALUE mm_protect_bang(VALUE *t){
    return rb_funcall2(t[0], (ID)t[1], (int)t[2], (VALUE *)t[3]);
}

static VALUE mm_recycle(str) VALUE str;
{
    rb_gc_force_recycle(str);
    return str;
}


static VALUE mm_vunlock(VALUE obj){
    mm_ipc *i_mm;

    GET_MMAP(obj, i_mm, 0);
    mm_unlock(i_mm);
    return Qnil;
}

static VALUE mm_i_options(arg, obj) VALUE arg, obj;
{
    mm_ipc *i_mm;
    char *options;
    VALUE key, value;

    Data_Get_Struct(obj, mm_ipc, i_mm);
    key = rb_ary_entry(arg, 0);
    value = rb_ary_entry(arg, 1);
    key = rb_obj_as_string(key);
    options = StringValuePtr(key);
    if (strcmp(options, "length") == 0) {
        i_mm->t->len = NUM2UINT(value);
        if (i_mm->t->len <= 0) {
            rb_raise(rb_eArgError, "Invalid value for length %zu",
                     i_mm->t->len);
        }
        i_mm->t->flag |= MM_FIXED;
    } else if (strcmp(options, "offset") == 0) {
        i_mm->t->offset = NUM2INT(value);
        if (i_mm->t->offset < 0) {
            rb_raise(rb_eArgError, "Invalid value for offset %lld",
                     i_mm->t->offset);
        }
        i_mm->t->flag |= MM_FIXED;
    } else if (strcmp(options, "advice") == 0) {
        i_mm->t->advice = NUM2INT(value);
    } else if (strcmp(options, "increment") == 0) {
        int incr = NUM2INT(value);
        if (incr < 0) {
            rb_raise(rb_eArgError, "Invalid value for increment %d", incr);
        }
        i_mm->t->incr = incr;
    } else if (strcmp(options, "initialize") == 0) {
    }
    else {
        rb_warning("Unknown option `%s'", options);
    }
    return Qnil;
}


static VALUE mm_str(VALUE obj, int modify) {
    mm_ipc *i_mm;
    VALUE ret = Qnil;

    GET_MMAP(obj, i_mm, modify & ~MM_ORIGIN);
    if (modify & MM_MODIFY) {
        if (i_mm->t->flag & MM_FROZEN) rb_error_frozen("mmap");
        if (!OBJ_TAINTED(ret) && rb_safe_level() >= 4)
            rb_raise(rb_eSecurityError, "Insecure: can't modify mmap");
    }
    ret = rb_obj_alloc(rb_cString);
    if (rb_obj_tainted(obj)) {
        OBJ_TAINT(ret);
    }
    RSTRING(ret)->as.heap.ptr = i_mm->t->addr;
    RSTRING(ret)->as.heap.aux.capa = i_mm->t->len;
    RSTRING(ret)->as.heap.len = i_mm->t->real;

    DEBUGF("RString capa: %d, len: %d", RSTRING(ret)->as.heap.aux.capa, RSTRING(ret)->as.heap.len);

    if (modify & MM_ORIGIN) {
#if HAVE_RB_DEFINE_ALLOC_FUNC
        RSTRING(ret)->as.heap.aux.shared = obj;
        FL_SET(ret, RSTRING_NOEMBED);
        FL_SET(ret, FL_USER18);
#else
        RSTRING(ret)->orig = ret;
#endif
    }
    if (i_mm->t->flag & MM_FROZEN) {
        ret = rb_obj_freeze(ret);
    }
    return ret;
}

static VALUE mm_i_bang(bang_st) mm_bang *bang_st;
{
    VALUE str, res;
    mm_ipc *i_mm;

    str = mm_str(bang_st->obj, bang_st->flag);
    if (bang_st->flag & MM_PROTECT) {
        VALUE tmp[4];
        tmp[0] = str;
        tmp[1] = (VALUE)bang_st->id;
        tmp[2] = (VALUE)bang_st->argc;
        tmp[3] = (VALUE)bang_st->argv;
        res = rb_ensure(mm_protect_bang, (VALUE)tmp, mm_recycle, str);
    } else {
        res = rb_funcall2(str, bang_st->id, bang_st->argc, bang_st->argv);
        RB_GC_GUARD(res);
    }
    if (res != Qnil) {
        GET_MMAP(bang_st->obj, i_mm, 0);
        i_mm->t->real = RSTRING_LEN(str);
    }
    return res;
}

static VALUE mm_bang_i(VALUE obj, int flag, ID id, int argc, VALUE *argv) {
    VALUE res;
    mm_ipc *i_mm;
    mm_bang bang_st;

    GET_MMAP(obj, i_mm, 0);
    if ((flag & MM_CHANGE) && (i_mm->t->flag & MM_FIXED)) {
        rb_raise(rb_eTypeError, "try to change the size of a fixed map");
    }
    bang_st.obj = obj;
    bang_st.flag = flag;
    bang_st.id = id;
    bang_st.argc = argc;
    bang_st.argv = argv;
    if (i_mm->t->flag & MM_IPC) {
        mm_lock(i_mm, Qtrue);
        res = rb_ensure(mm_i_bang, (VALUE)&bang_st, mm_vunlock, obj);
    } else {
        res = mm_i_bang(&bang_st);
    }
    if (res == Qnil) return res;
    return (flag & MM_ORIGIN) ? res : obj;
}


static void mm_free(mm_ipc *i_mm) {
    if (i_mm->t->path) {
        munmap(i_mm->t->addr, i_mm->t->len);
        if (i_mm->t->path != (char *)-1) {
            if (i_mm->t->real < i_mm->t->len &&
                i_mm->t->vscope != MAP_PRIVATE &&
                truncate(i_mm->t->path, i_mm->t->real) == -1) {
                free(i_mm->t->path);
                free(i_mm);
                rb_raise(rb_eTypeError, "truncate");
            }
            free(i_mm->t->path);
        }
    }
    free(i_mm);
}

/*
 * call-seq:
 *  new(file, mode = "r", protection = Mmap::MAP_SHARED, options = {})
 *
 * create a new Mmap object
 *
 * * <em>file</em>
 *
 *   Pathname of the file, if <em>nil</em> is given an anonymous map
 *   is created <em>Mmanp::MAP_ANON</em>
 *
 * * <em>mode</em>
 *
 *   Mode to open the file, it can be "r", "w", "rw", "a"
 *
 * * <em>protection</em>
 *
 *   specify the nature of the mapping
 *
 *   * <em>Mmap::MAP_SHARED</em>
 *
 *     Creates a mapping that's shared with all other processes
 *     mapping the same areas of the file.
 *     The default value is <em>Mmap::MAP_SHARED</em>
 *
 *   * <em>Mmap::MAP_PRIVATE</em>
 *
 *     Creates a private copy-on-write mapping, so changes to the
 *     contents of the mmap object will be private to this process
 *
 * * <em>options</em>
 *
 *   Hash. If one of the options <em>length</em> or <em>offset</em>
 *   is specified it will not possible to modify the size of
 *   the mapped file.
 *
 *   length:: maps <em>length</em> bytes from the file
 *
 *   offset:: the mapping begin at <em>offset</em>
 *
 *   advice:: the type of the access (see #madvise)
 */
VALUE mm_s_new(int argc, VALUE *argv, VALUE obj) {
    VALUE res = rb_funcall2(obj, rb_intern("allocate"), 0, 0);
    rb_obj_call_init(res, argc, argv);
    return res;
}

VALUE mm_s_alloc(VALUE obj){
    VALUE res;
    mm_ipc *i_mm;

    res = Data_Make_Struct(obj, mm_ipc, 0, mm_free, i_mm);
    i_mm->t = ALLOC_N(mm_mmap, 1);
    MEMZERO(i_mm->t, mm_mmap, 1);
    i_mm->t->incr = EXP_INCR_SIZE;
    return res;
}

VALUE mm_init(int argc, VALUE *argv, VALUE obj) {
    struct stat st;
    int fd, smode = 0, pmode = 0, vscope, perm, init;
    MMAP_RETTYPE addr;
    VALUE fname, fdv, vmode, scope, options;
    mm_ipc *i_mm;
    char *path, *mode;
    size_t size = 0;
    off_t offset;
    int anonymous;

    options = Qnil;
    if (argc > 1 && TYPE(argv[argc - 1]) == T_HASH) {
        options = argv[argc - 1];
        argc--;
    }
    rb_scan_args(argc, argv, "12", &fname, &vmode, &scope);
    vscope = 0;
    path = 0;
    fd = -1;
    anonymous = 0;
    fdv = Qnil;
#ifdef MAP_ANON
    if (NIL_P(fname)) {
        vscope = MAP_ANON | MAP_SHARED;
        anonymous = 1;
    } else
#endif
    {
        if (rb_safe_level() > 0 && OBJ_TAINTED(fname)) {
            rb_raise(rb_eSecurityError, "Insecure operation");
        }
        rb_secure(4);
        if (rb_respond_to(fname, rb_intern("fileno"))) {
            fdv = rb_funcall2(fname, rb_intern("fileno"), 0, 0);
        }
        if (NIL_P(fdv)) {
            fname = rb_str_to_str(fname);
            SafeStringValue(fname);
            path = StringValuePtr(fname);
        } else {
            fd = NUM2INT(fdv);
            if (fd < 0) {
                rb_raise(rb_eArgError, "invalid file descriptor %d", fd);
            }
        }
        if (!NIL_P(scope)) {
            vscope = NUM2INT(scope);
#ifdef MAP_ANON
            if (vscope & MAP_ANON) {
                rb_raise(rb_eArgError,
                         "filename specified for an anonymous map");
            }
#endif
        }
    }
    vscope |= NIL_P(scope) ? MAP_SHARED : NUM2INT(scope);
    size = 0;
    perm = 0666;
    if (!anonymous) {
        if (NIL_P(vmode)) {
            mode = (char *) "r";
        } else if (rb_respond_to(vmode, rb_intern("to_ary"))) {
            VALUE tmp;

            vmode = rb_convert_type(vmode, T_ARRAY, "Array", "to_ary");
            if (RARRAY_LEN(vmode) != 2) {
                rb_raise(rb_eArgError, "Invalid length %ld (expected 2)",
                         RARRAY_LEN(vmode));
            }
            tmp = rb_ary_entry(vmode, 0);
            mode = StringValuePtr(tmp);
            perm = NUM2INT(rb_ary_entry(vmode, 1));
        } else {
            mode = StringValuePtr(vmode);
        }
        if (strcmp(mode, "r") == 0) {
            smode = O_RDONLY;
            pmode = PROT_READ;
        } else if (strcmp(mode, "w") == 0) {
            smode = O_RDWR | O_TRUNC;
            pmode = PROT_READ | PROT_WRITE;
        } else if (strcmp(mode, "rw") == 0 || strcmp(mode, "wr") == 0) {
            smode = O_RDWR;
            pmode = PROT_READ | PROT_WRITE;
        } else if (strcmp(mode, "a") == 0) {
            smode = O_RDWR | O_CREAT;
            pmode = PROT_READ | PROT_WRITE;
        } else {
            rb_raise(rb_eArgError, "Invalid mode %s", mode);
        }
        if (NIL_P(fdv)) {
            if ((fd = open(path, smode, perm)) == -1) {
                rb_raise(rb_eArgError, "Can't open %s", path);
            }
        }
        if (fstat(fd, &st) == -1) {
            rb_raise(rb_eArgError, "Can't stat %s", path);
        }
        size = st.st_size;
    } else {
        fd = -1;
        if (!NIL_P(vmode) && TYPE(vmode) != T_STRING) {
            size = NUM2INT(vmode);
        }
    }
    Data_Get_Struct(obj, mm_ipc, i_mm);
    if (i_mm->t->flag & MM_FROZEN) {
        rb_raise(rb_eArgError, "frozen mmap");
    }
    i_mm->t->shmid = 0;
    i_mm->t->semid = 0;
    offset = 0;
    if (options != Qnil) {
        rb_iterate(rb_each, options, mm_i_options, obj);
        if (path && (i_mm->t->len + i_mm->t->offset) > (size_t)st.st_size) {
            rb_raise(rb_eArgError,
                     "invalid value for length (%ld) or offset (%lld)",
                     i_mm->t->len, i_mm->t->offset);
        }
        if (i_mm->t->len) size = i_mm->t->len;
        offset = i_mm->t->offset;
    }
    init = 0;
    if (anonymous) {
        if (size <= 0) {
            rb_raise(rb_eArgError, "length not specified for an anonymous map");
        }
        if (offset) {
            rb_warning("Ignoring offset for an anonymous map");
            offset = 0;
        }
        smode = O_RDWR;
        pmode = PROT_READ | PROT_WRITE;
        i_mm->t->flag |= MM_FIXED | MM_ANON;
    } else {
        if (size == 0 && (smode & O_RDWR)) {
            if (lseek(fd, i_mm->t->incr - 1, SEEK_END) == -1) {
                rb_raise(rb_eIOError, "Can't lseek %lu", i_mm->t->incr - 1);
            }
            if (write(fd, "\000", 1) != 1) {
                rb_raise(rb_eIOError, "Can't extend %s", path);
            }
            init = 1;
            size = i_mm->t->incr;
        }
        if (!NIL_P(fdv)) {
            i_mm->t->flag |= MM_FIXED;
        }
    }
    addr = mmap(0, size, pmode, vscope, fd, offset);
    if (NIL_P(fdv) && !anonymous) {
        close(fd);
    }
    if (addr == MAP_FAILED || !addr) {
        rb_raise(rb_eArgError, "mmap failed (%d)", errno);
    }

    if (anonymous && TYPE(options) == T_HASH) {
        VALUE val;
        char *ptr;

        val = rb_hash_aref(options, rb_str_new2("initialize"));
        if (!NIL_P(val)) {
            ptr = StringValuePtr(val);
            memset(addr, ptr[0], size);
        }
    }
    i_mm->t->addr = addr;
    i_mm->t->len = size;
    if (!init) i_mm->t->real = size;
    i_mm->t->pmode = pmode;
    i_mm->t->vscope = vscope;
    i_mm->t->smode = smode & ~O_TRUNC;
    i_mm->t->path = (path) ? ruby_strdup(path) : (char *)-1;
    if (smode == O_RDONLY) {
        obj = rb_obj_freeze(obj);
        i_mm->t->flag |= MM_FROZEN;
    } else {
        if (smode == O_WRONLY) {
            i_mm->t->flag |= MM_FIXED;
        }
        OBJ_TAINT(obj);
    }
    return obj;
}

/*
 * Document-method: []
 * Document-method: slice
 *
 * call-seq: [](args)
 *
 * Element reference - with the following syntax:
 *
 *   self[nth]
 *
 * retrieve the <em>nth</em> character
 *
 *   self[start..last]
 *
 * return a substring from <em>start</em> to <em>last</em>
 *
 *   self[start, length]
 *
 * return a substring of <em>lenght</em> characters from <em>start</em>
 */
VALUE mm_aref_m(int argc, VALUE *argv, VALUE obj) {
    return mm_bang_i(obj, MM_ORIGIN, rb_intern("[]"), argc, argv);
}

/*
 * Document-method: msync
 * Document-method: sync
 * Document-method: flush
 *
 * call-seq: msync
 *
 * flush the file
 */
VALUE mm_msync(int argc, VALUE *argv, VALUE obj) {
    mm_ipc *i_mm;
    GET_MMAP(obj, i_mm, MM_MODIFY);

    VALUE oflag;
    int ret;
    int flag = MS_SYNC;

    if (argc) {
        rb_scan_args(argc, argv, "01", &oflag);
        flag = NUM2INT(oflag);
    }
    if ((ret = msync(i_mm->t->addr, i_mm->t->len, flag)) != 0) {
        rb_raise(rb_eArgError, "msync(%d)", ret);
    }

    return obj;
}


/*
 * Document-method: munmap
 * Document-method: unmap
 *
 * call-seq: munmap
 *
 * terminate the association
 */
VALUE mm_unmap(VALUE obj) {
    mm_ipc *i_mm;

    GET_MMAP(obj, i_mm, 0);
    if (i_mm->t->path) {
        mm_lock(i_mm, Qtrue);
        munmap(i_mm->t->addr, i_mm->t->len);
        if (i_mm->t->path != (char *)-1) {
            if (i_mm->t->real < i_mm->t->len &&
                i_mm->t->vscope != MAP_PRIVATE &&
                truncate(i_mm->t->path, i_mm->t->real) == -1) {
                rb_raise(rb_eTypeError, "truncate");
            }
            free(i_mm->t->path);
        }
        i_mm->t->path = NULL;
        mm_unlock(i_mm);
    }
    return Qnil;
}
