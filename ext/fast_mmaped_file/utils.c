#include <ruby.h>

#include "utils.h"

static void va_save_exception(VALUE exception, const char *fmt, va_list args) {
    VALUE message = rb_vsprintf(fmt, args);

    VALUE current_thread = rb_thread_current();
    rb_thread_local_aset(current_thread, rb_intern("prometheus_last_exception"), exception);
    rb_thread_local_aset(current_thread, rb_intern("prometheus_last_exception_message"), message);
}

void save_exception(VALUE exception, const char *fmt, ...) {
    va_list args;

    va_start(args, fmt);
    va_save_exception(exception, fmt, args);
    va_end(args);
}

int with_exception(VALUE exception, const char *fmt, ...) {
    va_list args;

    va_start(args, fmt);
    va_save_exception(exception, fmt, args);
    va_end(args);

    return FAILURE;
}

NORETURN(void raise_last_exception()) {
    VALUE current_thread = rb_thread_current();
    VALUE exception = rb_thread_local_aref(current_thread, rb_intern("prometheus_last_exception"));
    VALUE message = rb_thread_local_aref(current_thread, rb_intern("prometheus_last_exception_message"));
    if (exception != Qnil) {
        rb_raise(exception, "%s", StringValueCStr(message));
    } else {
        rb_raise(rb_eRuntimeError, "no exception found in thread local");
    }
}
