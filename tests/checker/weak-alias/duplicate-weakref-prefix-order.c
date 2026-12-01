__attribute__((format(bar, 1, 2), weakref)) static int first(int, ...)
    __attribute__((alloc_size(1), weakref("target"), weakref("other")));
__attribute__((weakref)) static int second(int, ...)
    __attribute__((format(bar, 1, 2), weakref("target"), weakref("other")));
__attribute__((format(printf, 1, 2), weakref)) static int third(int, ...)
    __attribute__((alloc_size(1), weakref("target"), weakref("other")));
__attribute__((unknown_before, weakref)) static int fourth(void)
    __attribute__((weakref("target"), weakref("other")));
__attribute__((weakref, unknown_after)) static int fifth(void)
    __attribute__((unknown_suffix, weakref("target"), weakref("other")));
__attribute__((weakref)) static int sixth(void) __attribute__((unknown_first, weakref));
int later = missing;
