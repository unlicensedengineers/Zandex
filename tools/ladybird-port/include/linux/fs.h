/* What the ports take from Linux's linux/fs.h. FICLONE gets ENOTTY/EINVAL. */
#ifndef _INSTANTOS_LINUX_FS_H
#define _INSTANTOS_LINUX_FS_H
#define FICLONE 0x40049409
#define FS_IOC_GETFLAGS 0x80086601
#define FS_IOC_SETFLAGS 0x40086602
#define RENAME_NOREPLACE 1
#define RENAME_EXCHANGE 2
#define RENAME_WHITEOUT 4
#endif
