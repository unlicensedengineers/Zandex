/*
 * The Widevine CDM on Zandex (plans/widevine.md): libzandex-cdm.so loads
 * Google's libwidevinecdm.so (a glibc library, never shipped with Zandex: the
 * user's machine fetches it) into an mlibc process.
 *
 * zandex_cdm_load maps the CDM from its file as ld.so would, binds every
 * import to this library's glibc table (glibc.c: mlibc's functions where the
 * ABI is the same, translations where glibc's types differ), gives it a TLS
 * block of its own, registers its code with the unwinder, names its
 * executable segments to the kernel as Linux code ranges (its raw syscalls are
 * Linux's), runs its constructors and returns its five entry points. One CDM
 * per process; it is never unloaded.
 *
 * Built for the host too (build.sh host): the same loader in a glibc process
 * on Linux, where the ranges are not needed, to test it with cdm-probe.
 */
#ifndef ZANDEX_CDM_H
#define ZANDEX_CDM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct zandex_cdm {
    void* initialize_cdm_module;    /* void InitializeCdmModule_4(void) */
    void* deinitialize_cdm_module;  /* void DeinitializeCdmModule(void) */
    void* create_cdm_instance;      /* void* CreateCdmInstance(int, const char*, uint32_t, GetCdmHostFunc, void*) */
    void* get_cdm_version;          /* const char* GetCdmVersion(void) */
    void* verify_cdm_host;          /* bool VerifyCdmHost_0(const cdm::HostFile*, uint32_t), may be null */
    uintptr_t base;                 /* where it was mapped */
};

/* 0 on success; otherwise -1 with the reason in err. A second call returns
   the CDM already loaded (whatever the path). */
int zandex_cdm_load(const char* path, struct zandex_cdm* out, char* err, size_t err_size);

/* The same, through dlsym without the header: */
typedef int (*zandex_cdm_load_fn)(const char*, struct zandex_cdm*, char*, size_t);

#ifdef __cplusplus
}
#endif

#endif
