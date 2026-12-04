#ifndef _INSTANTOS_SYS_STATFS_H
#define _INSTANTOS_SYS_STATFS_H
typedef struct { int __val[2]; } fsid_t;
struct statfs {
    unsigned long f_type;
    unsigned long f_bsize;
    unsigned long f_blocks;
    unsigned long f_bfree;
    unsigned long f_bavail;
    unsigned long f_files;
    unsigned long f_ffree;
    fsid_t f_fsid;
    unsigned long f_namelen;
    unsigned long f_frsize;
    unsigned long f_flags;
    unsigned long f_spare[4];
};
#ifdef __cplusplus
extern "C" {
#endif
int statfs(const char *__path, struct statfs *__buf);
int fstatfs(int __fd, struct statfs *__buf);
#ifdef __cplusplus
}
#endif
#endif
