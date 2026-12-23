/* Between the loader (loader.c) and the glibc table (glibc.c). */
#ifndef ZANDEX_CDM_SHIM_H
#define ZANDEX_CDM_SHIM_H

#include <stddef.h>

#define SHIM_HIDDEN __attribute__((visibility("hidden")))

/* The address the CDM's import NAME binds to; *found 0 if the table lacks it. */
SHIM_HIDDEN void* shim_lookup(const char* name, int* found);
/* What an import the table lacks points at: says so and aborts. */
SHIM_HIDDEN void shim_missing_import(void);
/* glibc's __libc_stack_end, set before the constructors run. */
SHIM_HIDDEN void shim_set_stack_end(void* end);
/* One FDE of the CDM's .eh_frame, for the unwinder. */
SHIM_HIDDEN void shim_register_fde(const void* fde);
/* __tls_get_addr for the CDM's TLS (loader.c). */
SHIM_HIDDEN void* shim_tls_get_addr(void* tls_index);
/* A raw Linux syscall (loader.c; a Linux code range on Zandex). */
SHIM_HIDDEN long shim_raw_syscall(long n, long a1, long a2, long a3, long a4, long a5, long a6);
SHIM_HIDDEN void shim_log(const char* fmt, ...);

#endif
