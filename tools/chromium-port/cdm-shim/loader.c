/*
 * The CDM's loader (zandex_cdm.h): an ELF loader for one glibc shared library,
 * libwidevinecdm.so, inside an mlibc (or, for tests, glibc) process.
 *
 * What it handles is what that library has (readelf, CDM 4.10.3112.0): PT_LOAD
 * segments mapped from the file (so /proc/self/maps shows them as the file's,
 * as the CDM checks), RELA and JMPREL with RELATIVE, 64, GLOB_DAT, JUMP_SLOT
 * and DTPMOD64/DTPOFF64 (no static TLS), BIND_NOW, GNU_RELRO, PT_TLS through
 * our own __tls_get_addr, DT_INIT and DT_INIT_ARRAY, PT_GNU_EH_FRAME
 * registered FDE by FDE with the unwinder. Anything else is refused with a
 * reason rather than guessed at.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "zandex_cdm.h"
#include "shim.h"

#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#ifdef ZANDEX_TARGET
#include <zandex/linux_range.h>
#endif

#define PAGE 4096UL
#define PAGE_DOWN(x) ((uintptr_t)(x) & ~(PAGE - 1))
#define PAGE_UP(x) (((uintptr_t)(x) + PAGE - 1) & ~(PAGE - 1))

/* --- Raw Linux syscalls --------------------------------------------------
 * glibc's syscall() and prctl() for the CDM: on Zandex this code is a Linux
 * code range, so the kernel takes the numbers as Linux's. On the host it is
 * Linux anyway. */
__asm__(
    ".section .text.zandex_linux,\"ax\",@progbits\n"
    ".globl shim_linux_range_begin\n"
    ".hidden shim_linux_range_begin\n"
    "shim_linux_range_begin:\n"
    ".globl shim_raw_syscall\n"
    ".hidden shim_raw_syscall\n"
    "shim_raw_syscall:\n"            /* long (long n, a1, a2, a3, a4, a5, a6) */
    "  mov %rdi, %rax\n"
    "  mov %rsi, %rdi\n"
    "  mov %rdx, %rsi\n"
    "  mov %rcx, %rdx\n"
    "  mov %r8, %r10\n"
    "  mov %r9, %r8\n"
    "  mov 8(%rsp), %r9\n"
    "  syscall\n"
    "  ret\n"
    ".globl shim_linux_range_end\n"
    ".hidden shim_linux_range_end\n"
    "shim_linux_range_end:\n"
    ".text\n");

extern char shim_linux_range_begin[], shim_linux_range_end[];

/* --- Logging ------------------------------------------------------------- */

int shim_verbose = -1;

void shim_log(const char* fmt, ...) {
    if (shim_verbose < 0) {
        const char* v = getenv("ZANDEX_CDM_LOG");
        shim_verbose = v && *v && *v != '0';
    }
    if (!shim_verbose) return;
    va_list ap;
    va_start(ap, fmt);
    fputs("[cdm-shim] ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

static void fail(char* err, size_t size, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    if (err && size) vsnprintf(err, size, fmt, ap);
    va_end(ap);
    if (err && size) fprintf(stderr, "[cdm-shim] %s\n", err);
}

/* --- TLS -------------------------------------------------------------------
 * The CDM's TLS (PT_TLS: 0x60 bytes of .tdata, 0x60 of .tbss, 32-aligned) is
 * reached only through __tls_get_addr with its module id: each thread gets a
 * block made at its first access, freed when the thread ends. */

#define CDM_TLS_MODULE 0x7a43444dUL   /* "MDCz": what DTPMOD64 slots hold */

typedef struct {
    unsigned long module;
    unsigned long offset;
} TlsIndex;

static const void* gTlsImage;
static size_t gTlsFileSize, gTlsMemSize, gTlsAlign = 16;
static pthread_key_t gTlsKey;
static __thread void* gTlsBlock;

static void tls_free(void* block) {
    free(block);
}

void* shim_tls_get_addr(void* index) {
    TlsIndex* ti = index;
    if (ti->module != CDM_TLS_MODULE) {
        fprintf(stderr, "[cdm-shim] __tls_get_addr for module %lu, which is not the CDM's\n", ti->module);
        abort();
    }
    void* block = gTlsBlock;
    if (!block) {
        if (posix_memalign(&block, gTlsAlign < sizeof(void*) ? sizeof(void*) : gTlsAlign,
                           gTlsMemSize ? gTlsMemSize : 1) != 0) {
            fprintf(stderr, "[cdm-shim] out of memory for a TLS block\n");
            abort();
        }
        memcpy(block, gTlsImage, gTlsFileSize);
        memset((char*)block + gTlsFileSize, 0, gTlsMemSize - gTlsFileSize);
        gTlsBlock = block;
        pthread_setspecific(gTlsKey, block);
    }
    return (char*)block + ti->offset;
}

/* --- Loading --------------------------------------------------------------- */

static pthread_mutex_t gLoadLock = PTHREAD_MUTEX_INITIALIZER;
static int gLoaded;
static struct zandex_cdm gCdm;

static int prot_of(uint32_t flags) {
    return ((flags & PF_R) ? PROT_READ : 0) | ((flags & PF_W) ? PROT_WRITE : 0) | ((flags & PF_X) ? PROT_EXEC : 0);
}

static int64_t read_encoded(const uint8_t** p, uint8_t enc, uintptr_t datarel) {
    if (enc == 0xff) return 0;   /* DW_EH_PE_omit */
    const uint8_t* at = *p;
    int64_t v;
    switch (enc & 0x0f) {
        case 0x00: memcpy(&v, at, 8); *p += 8; break;                                 /* absptr */
        case 0x03: { uint32_t u; memcpy(&u, at, 4); v = u; *p += 4; break; }          /* udata4 */
        case 0x0b: { int32_t s; memcpy(&s, at, 4); v = s; *p += 4; break; }           /* sdata4 */
        case 0x04: case 0x0c: memcpy(&v, at, 8); *p += 8; break;                      /* (s|u)data8 */
        default: return INT64_MIN;
    }
    switch (enc & 0x70) {
        case 0x00: break;
        case 0x10: v += (int64_t)(uintptr_t)at; break;   /* pcrel */
        case 0x30: v += (int64_t)datarel; break;         /* datarel */
        default: return INT64_MIN;
    }
    return v;
}

/* Every FDE the .eh_frame_hdr's table lists goes to the unwinder: lld's
   .eh_frame in a shared library has no terminator to walk to. */
static int register_eh_frames(uintptr_t hdr, char* err, size_t err_size) {
    const uint8_t* p = (const uint8_t*)hdr;
    if (p[0] != 1) {
        fail(err, err_size, ".eh_frame_hdr version %u", p[0]);
        return -1;
    }
    const uint8_t ptr_enc = p[1], count_enc = p[2], table_enc = p[3];
    p += 4;
    read_encoded(&p, ptr_enc, hdr);
    const int64_t count = read_encoded(&p, count_enc, hdr);
    if (count == INT64_MIN || table_enc != 0x3b) {
        fail(err, err_size, ".eh_frame_hdr encodings %#x/%#x not handled", count_enc, table_enc);
        return -1;
    }
    for (int64_t i = 0; i < count; ++i) {
        read_encoded(&p, table_enc, hdr);   /* the function's start */
        const int64_t fde = read_encoded(&p, table_enc, hdr);
        shim_register_fde((const void*)(uintptr_t)fde);
    }
    shim_log("%ld FDEs registered with the unwinder", (long)count);
    return 0;
}

static int do_load(const char* path, char* err, size_t err_size) {
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        fail(err, err_size, "cannot open %s: %s", path, strerror(errno));
        return -1;
    }
    Elf64_Ehdr eh;
    if (pread(fd, &eh, sizeof(eh), 0) != (ssize_t)sizeof(eh) || memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0 ||
        eh.e_ident[EI_CLASS] != ELFCLASS64 || eh.e_machine != EM_X86_64 || eh.e_type != ET_DYN ||
        eh.e_phentsize != sizeof(Elf64_Phdr) || eh.e_phnum == 0 || eh.e_phnum > 64) {
        fail(err, err_size, "%s is not an x86-64 shared library", path);
        close(fd);
        return -1;
    }
    Elf64_Phdr ph[64];
    if (pread(fd, ph, sizeof(Elf64_Phdr) * eh.e_phnum, (off_t)eh.e_phoff) != (ssize_t)(sizeof(Elf64_Phdr) * eh.e_phnum)) {
        fail(err, err_size, "cannot read the program headers");
        close(fd);
        return -1;
    }

    uintptr_t lo = UINTPTR_MAX, hi = 0;
    const Elf64_Phdr *dyn = NULL, *tls = NULL, *relro = NULL, *ehf = NULL;
    for (int i = 0; i < eh.e_phnum; ++i) {
        switch (ph[i].p_type) {
            case PT_LOAD:
                if (PAGE_DOWN(ph[i].p_vaddr) < lo) lo = PAGE_DOWN(ph[i].p_vaddr);
                if (PAGE_UP(ph[i].p_vaddr + ph[i].p_memsz) > hi) hi = PAGE_UP(ph[i].p_vaddr + ph[i].p_memsz);
                if ((ph[i].p_vaddr - ph[i].p_offset) % PAGE != 0) {
                    fail(err, err_size, "segment %d is not page-congruent", i);
                    close(fd);
                    return -1;
                }
                break;
            case PT_DYNAMIC: dyn = &ph[i]; break;
            case PT_TLS: tls = &ph[i]; break;
            case PT_GNU_RELRO: relro = &ph[i]; break;
            case PT_GNU_EH_FRAME: ehf = &ph[i]; break;
            default: break;
        }
    }
    if (!dyn || lo != 0) {
        fail(err, err_size, "no dynamic section, or a first segment above 0");
        close(fd);
        return -1;
    }

    /* The whole span reserved, then each segment mapped over it from the file. */
    char* base = mmap(NULL, hi - lo, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (base == MAP_FAILED) {
        fail(err, err_size, "cannot reserve %lu bytes: %s", (unsigned long)(hi - lo), strerror(errno));
        close(fd);
        return -1;
    }
    const uintptr_t B = (uintptr_t)base;
    for (int i = 0; i < eh.e_phnum; ++i) {
        if (ph[i].p_type != PT_LOAD) continue;
        const uintptr_t start = PAGE_DOWN(ph[i].p_vaddr);
        const uintptr_t file_end = ph[i].p_vaddr + ph[i].p_filesz;
        const uintptr_t mem_end = PAGE_UP(ph[i].p_vaddr + ph[i].p_memsz);
        /* Writable while relocating; the protections are set afterwards. */
        const int prot = prot_of(ph[i].p_flags) | ((ph[i].p_flags & PF_X) ? 0 : PROT_WRITE);
        if (ph[i].p_filesz) {
            void* at = mmap(base + start, PAGE_UP(file_end) - start, prot, MAP_PRIVATE | MAP_FIXED, fd,
                            (off_t)PAGE_DOWN(ph[i].p_offset));
            if (at == MAP_FAILED) {
                fail(err, err_size, "cannot map segment %d: %s", i, strerror(errno));
                close(fd);
                return -1;
            }
        }
        if (ph[i].p_memsz > ph[i].p_filesz) {
            /* .bss: the rest of the file's last page zeroed, the pages after it fresh. */
            const uintptr_t zero_from = file_end, zero_to = PAGE_UP(file_end);
            if (ph[i].p_filesz && zero_to > zero_from) memset(base + zero_from, 0, zero_to - zero_from);
            const uintptr_t anon_from = ph[i].p_filesz ? PAGE_UP(file_end) : start;
            if (mem_end > anon_from) {
                void* at = mmap(base + anon_from, mem_end - anon_from, prot, MAP_PRIVATE | MAP_FIXED | MAP_ANONYMOUS, -1, 0);
                if (at == MAP_FAILED) {
                    fail(err, err_size, "cannot map .bss of segment %d: %s", i, strerror(errno));
                    close(fd);
                    return -1;
                }
            }
        }
    }
    close(fd);
    shim_log("mapped %s at %p (%lu KiB)", path, (void*)base, (unsigned long)((hi - lo) >> 10));

    /* The dynamic section. */
    const Elf64_Rela *rela = NULL, *jmprel = NULL;
    size_t rela_size = 0, jmprel_size = 0;
    const Elf64_Sym* symtab = NULL;
    const char* strtab = NULL;
    const uint32_t* hash = NULL;
    uintptr_t init = 0, init_array = 0;
    size_t init_array_size = 0;
    for (const Elf64_Dyn* d = (const Elf64_Dyn*)(B + dyn->p_vaddr); d->d_tag != DT_NULL; ++d) {
        switch (d->d_tag) {
            case DT_RELA: rela = (const Elf64_Rela*)(B + d->d_un.d_ptr); break;
            case DT_RELASZ: rela_size = d->d_un.d_val; break;
            case DT_JMPREL: jmprel = (const Elf64_Rela*)(B + d->d_un.d_ptr); break;
            case DT_PLTRELSZ: jmprel_size = d->d_un.d_val; break;
            case DT_PLTREL:
                if (d->d_un.d_val != DT_RELA) {
                    fail(err, err_size, "PLT relocations are not RELA");
                    return -1;
                }
                break;
            case DT_SYMTAB: symtab = (const Elf64_Sym*)(B + d->d_un.d_ptr); break;
            case DT_STRTAB: strtab = (const char*)(B + d->d_un.d_ptr); break;
            case DT_HASH: hash = (const uint32_t*)(B + d->d_un.d_ptr); break;
            case DT_INIT: init = B + d->d_un.d_ptr; break;
            case DT_INIT_ARRAY: init_array = B + d->d_un.d_ptr; break;
            case DT_INIT_ARRAYSZ: init_array_size = d->d_un.d_val; break;
            case DT_REL:
            case DT_TEXTREL:
            case 36: /* DT_RELR */
                fail(err, err_size, "dynamic tag %ld not handled", (long)d->d_tag);
                return -1;
            default: break;
        }
    }
    if (!symtab || !strtab || !hash) {
        fail(err, err_size, "no symbol table or DT_HASH");
        return -1;
    }
    const uint32_t nsyms = hash[1];

    /* TLS first: relocations name its module. */
    if (tls) {
        gTlsImage = (const void*)(B + tls->p_vaddr);
        gTlsFileSize = tls->p_filesz;
        gTlsMemSize = tls->p_memsz;
        gTlsAlign = tls->p_align ? tls->p_align : 1;
        if (pthread_key_create(&gTlsKey, tls_free) != 0) {
            fail(err, err_size, "no thread key for TLS");
            return -1;
        }
    }

    /* Relocations. Imports come from the glibc table; a missing strong one
       is reported and points at a trap. */
    int missing = 0;
    for (int pass = 0; pass < 2; ++pass) {
        const Elf64_Rela* r = pass ? jmprel : rela;
        const size_t n = (pass ? jmprel_size : rela_size) / sizeof(Elf64_Rela);
        for (size_t i = 0; r && i < n; ++i) {
            const uint32_t type = ELF64_R_TYPE(r[i].r_info), si = ELF64_R_SYM(r[i].r_info);
            uint64_t* P = (uint64_t*)(B + r[i].r_offset);
            uintptr_t S = 0;
            if (si) {
                if (si >= nsyms) {
                    fail(err, err_size, "relocation %zu names symbol %u of %u", i, si, nsyms);
                    return -1;
                }
                const Elf64_Sym* s = &symtab[si];
                if (s->st_shndx != SHN_UNDEF) {
                    S = B + s->st_value;
                } else {
                    const char* name = strtab + s->st_name;
                    int found = 0;
                    S = (uintptr_t)shim_lookup(name, &found);
                    if (!found) {
                        if (ELF64_ST_BIND(s->st_info) == STB_WEAK) {
                            S = 0;
                        } else {
                            fprintf(stderr, "[cdm-shim] the CDM imports %s, which the shim lacks\n", name);
                            ++missing;
                            S = (uintptr_t)shim_missing_import;
                        }
                    }
                }
            }
            switch (type) {
                case R_X86_64_NONE: break;
                case R_X86_64_RELATIVE: *P = B + r[i].r_addend; break;
                case R_X86_64_64: *P = S + r[i].r_addend; break;
                case R_X86_64_GLOB_DAT:
                case R_X86_64_JUMP_SLOT: *P = S; break;
                case R_X86_64_DTPMOD64: *P = CDM_TLS_MODULE; break;
                case R_X86_64_DTPOFF64: *P = (si ? symtab[si].st_value : 0) + r[i].r_addend; break;
                case R_X86_64_IRELATIVE: *P = ((uintptr_t(*)(void))(B + r[i].r_addend))(); break;
                default:
                    fail(err, err_size, "relocation type %u not handled", type);
                    return -1;
            }
        }
    }
    if (missing) shim_log("%d imports missing (they abort if called)", missing);

    /* Final protections: RELRO read-only, each segment as its flags say. */
    for (int i = 0; i < eh.e_phnum; ++i) {
        if (ph[i].p_type != PT_LOAD || (ph[i].p_flags & PF_X)) continue;
        const uintptr_t start = PAGE_DOWN(ph[i].p_vaddr), end = PAGE_UP(ph[i].p_vaddr + ph[i].p_memsz);
        mprotect(base + start, end - start, prot_of(ph[i].p_flags));
    }
    if (relro) {
        const uintptr_t start = PAGE_DOWN(relro->p_vaddr), end = PAGE_DOWN(relro->p_vaddr + relro->p_memsz);
        if (end > start) mprotect(base + start, end - start, PROT_READ);
    }

#ifdef ZANDEX_TARGET
    /* Its syscalls are Linux's, and so are the shim's raw ones. */
    long rr = zdex_linux_range_add(shim_linux_range_begin, (uint64_t)(shim_linux_range_end - shim_linux_range_begin));
    if (rr != 0 && rr != -EEXIST) {
        fail(err, err_size, "the shim's Linux range: %ld", rr);
        return -1;
    }
    for (int i = 0; i < eh.e_phnum; ++i) {
        if (ph[i].p_type != PT_LOAD || !(ph[i].p_flags & PF_X)) continue;
        const uintptr_t start = PAGE_DOWN(ph[i].p_vaddr), end = PAGE_UP(ph[i].p_vaddr + ph[i].p_memsz);
        rr = zdex_linux_range_add(base + start, end - start);
        if (rr != 0) {
            fail(err, err_size, "the CDM's Linux range: %ld", rr);
            return -1;
        }
        shim_log("Linux code range %p-%p", (void*)(base + start), (void*)(base + end));
    }
#endif

    if (ehf && register_eh_frames(B + ehf->p_vaddr, err, err_size) != 0) return -1;

    /* The exports Chromium calls. */
    void** const slots[] = {&gCdm.initialize_cdm_module, &gCdm.deinitialize_cdm_module, &gCdm.create_cdm_instance,
                            &gCdm.get_cdm_version, &gCdm.verify_cdm_host};
    const char* const names[] = {"InitializeCdmModule_4", "DeinitializeCdmModule", "CreateCdmInstance",
                                 "GetCdmVersion", "VerifyCdmHost_0"};
    for (uint32_t i = 1; i < nsyms; ++i) {
        const Elf64_Sym* s = &symtab[i];
        if (s->st_shndx == SHN_UNDEF || ELF64_ST_TYPE(s->st_info) != STT_FUNC) continue;
        for (int k = 0; k < 5; ++k) {
            if (strcmp(strtab + s->st_name, names[k]) == 0) *slots[k] = (void*)(B + s->st_value);
        }
    }
    if (!gCdm.initialize_cdm_module || !gCdm.create_cdm_instance || !gCdm.get_cdm_version) {
        fail(err, err_size, "%s does not export the CDM interface", path);
        return -1;
    }
    gCdm.base = B;

    /* Constructors, with glibc's arguments. */
    shim_set_stack_end(__builtin_frame_address(0));
    static char* argv[] = {(char*)"chrome", NULL};
    extern char** environ;
    typedef void (*InitFn)(int, char**, char**);
    if (init) ((InitFn)init)(1, argv, environ);
    for (size_t i = 0; i < init_array_size / sizeof(uintptr_t); ++i) {
        const uintptr_t fn = ((const uintptr_t*)init_array)[i];
        if (fn && fn != (uintptr_t)-1) ((InitFn)fn)(1, argv, environ);
    }
    shim_log("constructors run; CDM %s", ((const char* (*)(void))gCdm.get_cdm_version)());
    return 0;
}

__attribute__((visibility("default"))) int zandex_cdm_load(const char* path, struct zandex_cdm* out, char* err,
                                                    size_t err_size) {
    pthread_mutex_lock(&gLoadLock);
    int r = 0;
    if (!gLoaded) {
        r = do_load(path, err, err_size);
        if (r == 0) gLoaded = 1;
    }
    if (r == 0 && out) *out = gCdm;
    pthread_mutex_unlock(&gLoadLock);
    return r;
}
