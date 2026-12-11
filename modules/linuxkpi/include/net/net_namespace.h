/* SPDX-License-Identifier: GPL-2.0 */
/* One network namespace: init_net. Its sockets are markers the layer's
 * netlink_unicast/netlink_broadcast tell protocols by. */
#ifndef _LKPI_NET_NET_NAMESPACE_H
#define _LKPI_NET_NET_NAMESPACE_H
#include <lkpi/lkpi.h>
struct sock;
struct net {
    struct sock* rtnl;
    struct sock* genl_sock;
    unsigned int ifindex;
    struct list_head dev_base_head;
    struct { int sysctl_txrehash; } core;
    void* gen[8];
};
extern struct net init_net;
typedef struct { struct net* net; } possible_net_t;
static inline struct net* read_pnet(const possible_net_t* pnet) { return pnet->net ? pnet->net : &init_net; }
static inline void write_pnet(possible_net_t* pnet, struct net* net) { pnet->net = net; }
static inline bool net_eq(const struct net* a, const struct net* b) { return a == b; }
static inline struct net* get_net(struct net* net) { return net; }
static inline void put_net(struct net* net) { (void)net; }
static inline struct net* maybe_get_net(struct net* net) { return net; }
static inline int check_net(const struct net* net) { (void)net; return 1; }
static inline struct net* get_net_ns_by_pid(int pid) { (void)pid; return &init_net; }
static inline struct net* get_net_ns_by_fd(int fd) { (void)fd; return (struct net*)ERR_PTR(-EINVAL); }
#define for_each_net(VAR) for ((VAR) = &init_net; (VAR); (VAR) = NULL)
#define for_each_net_rcu for_each_net
#define net_generic(net, id) ((net)->gen[(id)])
struct pernet_operations {
    struct list_head list;
    int (*init)(struct net* net);
    void (*pre_exit)(struct net* net);
    void (*exit)(struct net* net);
    void (*exit_batch)(struct list_head* net_exit_list);
    unsigned int* id;
    size_t size;
};
/* One namespace: each ops' id is a slot of init_net.gen, its size allocated there. */
int register_pernet_subsys(struct pernet_operations* ops);
void unregister_pernet_subsys(struct pernet_operations* ops);
#define register_pernet_device register_pernet_subsys
#define unregister_pernet_device unregister_pernet_subsys
#endif
