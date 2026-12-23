// Minimal execinfo.h stub for Windows (mingw doesn't have it)
#ifndef EXECINFO_STUB_H
#define EXECINFO_STUB_H

#ifdef __cplusplus
extern "C" {
#endif

// Minimal backtrace stubs - just return 0
inline int backtrace(void **buffer, int size) {
    (void)buffer;
    (void)size;
    return 0;
}

inline char **backtrace_symbols(void *const *buffer, int size) {
    (void)buffer;
    (void)size;
    return NULL;
}

inline void backtrace_symbols_fd(void *const *buffer, int size, int fd) {
    (void)buffer;
    (void)size;
    (void)fd;
}

#ifdef __cplusplus
}
#endif

#endif // EXECINFO_STUB_H