/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LKPI_WRAP_SOCKET_H
#define _LKPI_WRAP_SOCKET_H
#include_next <linux/socket.h>
#ifndef _LKPI_SOCKADDR
#define _LKPI_SOCKADDR
typedef __kernel_sa_family_t sa_family_t;
struct sockaddr { sa_family_t sa_family; char sa_data[14]; };
struct sockaddr_storage_lkpi { sa_family_t ss_family; char data[126]; };
#define AF_UNSPEC 0
#define AF_UNIX 1
#define AF_INET 2
#define AF_INET6 10
#define AF_NETLINK 16
#define AF_PACKET 17
#define PF_NETLINK AF_NETLINK
#define SOL_NETLINK 270
#endif
#include <lkpi/lkpi.h>
#endif
