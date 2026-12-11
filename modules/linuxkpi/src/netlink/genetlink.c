// SPDX-License-Identifier: GPL-2.0
/*
 * Linux's generic netlink for drivers (net/genetlink.h), over the kernel's
 * AF_NETLINK (IdrvKernelApi::genlRegister): a family registered here is one
 * of the kernel's, whose requests come back to genl_receive as whole
 * messages. Attributes are parsed and validated by Linux's lib/nlattr.c with
 * the family's or the op's policy. A dump runs its dumpit until it says it is
 * done and each piece is sent at once (Linux sends the next only when the
 * reader has room: our socket queues are large). Netlink sockets are markers:
 * init_net.genl_sock and init_net.rtnl.
 */
#include <linux/netlink.h>
#include <net/genetlink.h>
#include <lkpi/glue.h>
#include <idrv/idrv.h>

static struct sock* const lkpi_genl_marker = (struct sock*)(uintptr_t)0x6e6c0010;
static struct sock* const lkpi_rtnl_marker = (struct sock*)(uintptr_t)0x6e6c0000;


static int protocol_of(struct sock* sk) {
    return sk == lkpi_rtnl_marker ? NETLINK_ROUTE : NETLINK_GENERIC;
}

void do_trace_netlink_extack(const char* msg) { (void)msg; }

/* ---- af_netlink's part --------------------------------------------------------- */
struct nlmsghdr* __nlmsg_put(struct sk_buff* skb, u32 portid, u32 seq, int type, int len, int flags) {
    struct nlmsghdr* nlh;
    int size = nlmsg_msg_size(len);
    nlh = skb_put(skb, NLMSG_ALIGN(size));
    nlh->nlmsg_type = type;
    nlh->nlmsg_len = size;
    nlh->nlmsg_flags = flags;
    nlh->nlmsg_pid = portid;
    nlh->nlmsg_seq = seq;
    if (!__builtin_constant_p(size) || NLMSG_ALIGN(size) - size != 0)
        memset(nlmsg_data(nlh) + len, 0, NLMSG_ALIGN(size) - size);
    return nlh;
}

int netlink_unicast(struct sock* ssk, struct sk_buff* skb, u32 portid, int nonblock) {
    (void)nonblock;
    int r = lkpi_api->netlinkUnicast(protocol_of(ssk), portid, skb->data, skb->len);
    int len = skb->len;
    kfree_skb(skb);
    return r < 0 ? r : len;
}

int netlink_broadcast_filtered(struct sock* ssk, struct sk_buff* skb, u32 portid, u32 group, gfp_t allocation,
                               netlink_filter_fn filter, void* filter_data) {
    (void)portid; (void)allocation; (void)filter; (void)filter_data;
    int reached = lkpi_api->netlinkMulticast(protocol_of(ssk), group, skb->data, skb->len);
    kfree_skb(skb);
    return reached > 0 ? 0 : -ESRCH;
}

int netlink_broadcast(struct sock* ssk, struct sk_buff* skb, u32 portid, u32 group, gfp_t allocation) {
    return netlink_broadcast_filtered(ssk, skb, portid, group, allocation, NULL, NULL);
}

int netlink_has_listeners(struct sock* sk, unsigned int group) { (void)sk; (void)group; return 1; }
int netlink_set_err(struct sock* ssk, u32 portid, u32 group, int code) { (void)ssk; (void)portid; (void)group; (void)code; return 0; }
bool netlink_strict_get_check(struct sk_buff* skb) { (void)skb; return false; }

int nlmsg_notify(struct sock* sk, struct sk_buff* skb, u32 portid, unsigned int group, int report, gfp_t flags) {
    int err = 0;
    if (group) {
        int exclude_portid = report ? portid : 0;
        refcount_inc(&skb->users);
        err = nlmsg_multicast(sk, skb, exclude_portid, group, flags);
        if (err == -ESRCH) err = 0;
    }
    if (report) {
        int err2 = nlmsg_unicast(sk, skb, portid);
        if (!err) err = err2;
    } else {
        kfree_skb(skb);
    }
    return err;
}

/* NETLINK_URELEASE: who registered, hears of every closed socket. */
static struct notifier_block* lkpi_netlink_chain;

int netlink_register_notifier(struct notifier_block* nb) {
    nb->next = lkpi_netlink_chain;
    lkpi_netlink_chain = nb;
    return 0;
}

int netlink_unregister_notifier(struct notifier_block* nb) {
    for (struct notifier_block** p = &lkpi_netlink_chain; *p; p = &(*p)->next) {
        if (*p == nb) { *p = nb->next; return 0; }
    }
    return -ENOENT;
}

/* ---- families -------------------------------------------------------------------- */
#define LKPI_MAX_FAMILIES 4
struct lkpi_genl {
    struct genl_family* family;
    IdrvGenlFamily desc;
    IdrvGenlOp ops[256];
    const char* groups[16];
};
static struct lkpi_genl lkpi_families[LKPI_MAX_FAMILIES];

/* The op for cmd, as a split op: do or dump. */
static bool find_op(const struct genl_family* f, u8 cmd, bool dump, struct genl_split_ops* out) {
    memset(out, 0, sizeof(*out));
    for (int i = 0; i < f->n_split_ops; ++i) {
        const struct genl_split_ops* s = &f->split_ops[i];
        if (s->cmd == cmd && !!(s->flags & GENL_CMD_CAP_DUMP) == dump) { *out = *s; return true; }
    }
    for (int i = 0; i < f->n_ops; ++i) {
        const struct genl_ops* o = &f->ops[i];
        if (o->cmd != cmd) continue;
        if (dump ? !o->dumpit : !o->doit) return false;
        out->cmd = o->cmd;
        out->internal_flags = o->internal_flags;
        out->flags = o->flags | (dump ? GENL_CMD_CAP_DUMP : GENL_CMD_CAP_DO);
        out->validate = o->validate;
        out->policy = o->policy;
        out->maxattr = o->maxattr;
        if (dump) { out->start = o->start; out->dumpit = o->dumpit; out->done = o->done; }
        else { out->pre_doit = f->pre_doit; out->doit = o->doit; out->post_doit = f->post_doit; }
        if (!out->policy) { out->policy = f->policy; out->maxattr = f->maxattr; }
        return true;
    }
    for (int i = 0; i < f->n_small_ops; ++i) {
        const struct genl_small_ops* o = &f->small_ops[i];
        if (o->cmd != cmd) continue;
        if (dump ? !o->dumpit : !o->doit) return false;
        out->cmd = o->cmd;
        out->internal_flags = o->internal_flags;
        out->flags = o->flags | (dump ? GENL_CMD_CAP_DUMP : GENL_CMD_CAP_DO);
        out->validate = o->validate;
        out->policy = f->policy;
        out->maxattr = f->maxattr;
        if (dump) out->dumpit = o->dumpit;
        else { out->pre_doit = f->pre_doit; out->doit = o->doit; out->post_doit = f->post_doit; }
        return true;
    }
    return false;
}

/* The family's commands for the controller: each cmd once, its flags and do/dump. */
static u32 collect_ops(struct lkpi_genl* g) {
    const struct genl_family* f = g->family;
    u32 n = 0;
    for (int cmd = 0; cmd < 256; ++cmd) {
        struct genl_split_ops op;
        u32 caps = 0, flags = 0;
        if (find_op(f, (u8)cmd, false, &op)) { caps |= GENL_CMD_CAP_DO; flags |= op.flags; }
        if (find_op(f, (u8)cmd, true, &op)) { caps |= GENL_CMD_CAP_DUMP; flags |= op.flags; }
        if (!caps) continue;
        if (op.policy) caps |= GENL_CMD_CAP_HASPOL;
        g->ops[n].cmd = (u8)cmd;
        g->ops[n].flags = (flags & (GENL_ADMIN_PERM | GENL_UNS_ADMIN_PERM)) | caps;
        n++;
    }
    return n;
}

static int parse_attrs(const struct genl_family* f, const struct genl_split_ops* op, const struct nlmsghdr* nlh,
                       struct nlattr*** attrbuf, struct netlink_ext_ack* extack, bool dump) {
    *attrbuf = NULL;
    if (!op->maxattr) return 0;
    struct nlattr** tb = kcalloc(op->maxattr + 1, sizeof(struct nlattr*), GFP_KERNEL);
    if (!tb) return -ENOMEM;
    enum netlink_validation validate = NL_VALIDATE_STRICT;
    if (op->validate & GENL_DONT_VALIDATE_STRICT) validate = NL_VALIDATE_LIBERAL;
    if (dump && (op->validate & GENL_DONT_VALIDATE_DUMP_STRICT)) validate = NL_VALIDATE_LIBERAL;
    int hdrlen = f->hdrsize + GENL_HDRLEN;
    int err = 0;
    if (!(dump && (op->validate & GENL_DONT_VALIDATE_DUMP))) {
        err = __nlmsg_parse(nlh, hdrlen, tb, op->maxattr, op->policy, validate, extack);
    }
    if (err) {
        kfree(tb);
        return err;
    }
    *attrbuf = tb;
    return 0;
}

static int run_dump(struct lkpi_genl* g, u32 portid, const struct nlmsghdr* nlh, struct sk_buff* in,
                    const struct genl_split_ops* op, struct netlink_ext_ack* extack) {
    struct genl_dumpit_info* info = kzalloc(sizeof(*info), GFP_KERNEL);
    struct netlink_callback* cb = kzalloc(sizeof(*cb), GFP_KERNEL);
    if (!info || !cb) { kfree(info); kfree(cb); return -ENOMEM; }
    struct nlattr** attrs = NULL;
    int err = parse_attrs(g->family, op, nlh, &attrs, extack, true);
    if (err) { kfree(info); kfree(cb); return err; }
    info->op = *op;
    info->info.family = g->family;
    info->info.snd_seq = nlh->nlmsg_seq;
    info->info.snd_portid = portid;
    info->info.nlhdr = nlh;
    info->info.genlhdr = nlmsg_data(nlh);
    info->info.attrs = attrs;
    info->info.extack = extack;
    genl_info_net_set(&info->info, &init_net);
    cb->skb = in;
    cb->nlh = nlh;
    cb->dump = op->dumpit;
    cb->done = op->done;
    cb->data = info;
    cb->extack = extack;
    cb->family = NETLINK_GENERIC;
    cb->seq = nlh->nlmsg_seq;
    cb->strict_check = true;
    NETLINK_CB(in).portid = portid;
    err = op->start ? op->start(cb) : 0;
    int rounds = 0;
    while (!err) {
        struct sk_buff* skb = alloc_skb(NLMSG_GOODSIZE, GFP_KERNEL);
        if (!skb) { err = -ENOMEM; break; }
        NETLINK_CB(skb).portid = portid;
        int r = op->dumpit(skb, cb);
        if (skb->len) lkpi_api->netlinkUnicast(NETLINK_GENERIC, portid, skb->data, skb->len);
        kfree_skb(skb);
        if (r <= 0) { err = r; break; }
        if (++rounds > 100000) { err = -EMSGSIZE; break; }
    }
    /* NLMSG_DONE with the dump's status */
    struct sk_buff* done = alloc_skb(NLMSG_HDRLEN + sizeof(int) + 16, GFP_KERNEL);
    if (done) {
        struct nlmsghdr* d = __nlmsg_put(done, portid, nlh->nlmsg_seq, NLMSG_DONE, sizeof(int), NLM_F_MULTI);
        *(int*)nlmsg_data(d) = err;
        lkpi_api->netlinkUnicast(NETLINK_GENERIC, portid, done->data, done->len);
        kfree_skb(done);
    }
    if (op->done) op->done(cb);
    kfree(attrs);
    kfree(info);
    kfree(cb);
    return 1;
}

static int genl_receive(void* context, uint32_t portid, const void* message, size_t length) {
    lkpi_jiffies();
    lkpi_rcu_run();
    struct lkpi_genl* g = context;
    const struct genl_family* f = g->family;
    if (length < NLMSG_HDRLEN + GENL_HDRLEN + f->hdrsize) return -EINVAL;
    struct sk_buff* skb = alloc_skb(length, GFP_KERNEL);
    if (!skb) return -ENOMEM;
    skb_put_data(skb, message, length);
    NETLINK_CB(skb).portid = portid;
    struct nlmsghdr* nlh = (struct nlmsghdr*)skb->data;
    struct genlmsghdr* hdr = nlmsg_data(nlh);
    bool dump = (nlh->nlmsg_flags & NLM_F_DUMP) == NLM_F_DUMP;
    struct genl_split_ops op;
    struct netlink_ext_ack extack;
    memset(&extack, 0, sizeof(extack));
    int err;
    if (!find_op(f, hdr->cmd, dump, &op)) {
        err = -EOPNOTSUPP;
    } else if (dump) {
        err = run_dump(g, portid, nlh, skb, &op, &extack);
    } else {
        struct nlattr** attrs = NULL;
        err = parse_attrs(f, &op, nlh, &attrs, &extack, false);
        if (!err) {
            struct genl_info info;
            memset(&info, 0, sizeof(info));
            info.snd_seq = nlh->nlmsg_seq;
            info.snd_portid = portid;
            info.family = f;
            info.nlhdr = nlh;
            info.genlhdr = hdr;
            info.attrs = attrs;
            info.extack = &extack;
            genl_info_net_set(&info, &init_net);
            if (op.pre_doit) err = op.pre_doit(&op, skb, &info);
            if (!err) {
                err = op.doit(skb, &info);
                if (op.post_doit) op.post_doit(&op, skb, &info);
            }
            kfree(attrs);
        }
    }
    if (err < 0 && extack._msg) printk(KERN_DEBUG "%s: genl %s cmd %u: %s (%d)\n", lkpi_module_name, f->name,
                                       hdr->cmd, extack._msg, err);
    kfree_skb(skb);
    return err < 0 ? err : (err == 1 ? 1 : 0);
}

static void genl_release(void* context, uint32_t portid) {
    (void)context;
    struct netlink_notify n = { .net = &init_net, .portid = portid, .protocol = NETLINK_GENERIC };
    for (struct notifier_block* nb = lkpi_netlink_chain; nb; nb = nb->next) {
        nb->notifier_call(nb, NETLINK_URELEASE, &n);
    }
}

int genl_register_family(struct genl_family* family) {
    struct lkpi_genl* g = NULL;
    for (int i = 0; i < LKPI_MAX_FAMILIES; ++i) {
        if (!lkpi_families[i].family) { g = &lkpi_families[i]; break; }
    }
    if (!g || family->n_mcgrps > 16) return -ENOSPC;
    memset(g, 0, sizeof(*g));
    g->family = family;
    for (int i = 0; i < family->n_mcgrps; ++i) g->groups[i] = family->mcgrps[i].name;
    g->desc.name = family->name;
    g->desc.version = family->version;
    g->desc.hdrsize = family->hdrsize;
    g->desc.maxattr = family->maxattr;
    g->desc.ops = g->ops;
    g->desc.opCount = collect_ops(g);
    g->desc.mcgrps = g->groups;
    g->desc.mcgrpCount = family->n_mcgrps;
    g->desc.receive = genl_receive;
    g->desc.release = genl_release;
    g->desc.context = g;
    uint16_t id = 0;
    uint32_t groupIds[16] = {0};
    int r = lkpi_api->genlRegister(&g->desc, &id, groupIds);
    if (r < 0) {
        g->family = NULL;
        printk(KERN_ERR "%s: generic netlink family %s: %d\n", lkpi_module_name, family->name, r);
        return r;
    }
    family->id = id;
    family->mcgrp_offset = family->n_mcgrps ? groupIds[0] : 0;
    return 0;
}

int genl_unregister_family(const struct genl_family* family) {
    for (int i = 0; i < LKPI_MAX_FAMILIES; ++i) {
        if (lkpi_families[i].family == family) {
            lkpi_api->genlUnregister((uint16_t)family->id);
            lkpi_families[i].family = NULL;
            return 0;
        }
    }
    return -ENOENT;
}

void* genlmsg_put(struct sk_buff* skb, u32 portid, u32 seq, const struct genl_family* family, int flags, u8 cmd) {
    struct nlmsghdr* nlh = nlmsg_put(skb, portid, seq, family->id, GENL_HDRLEN + family->hdrsize, flags);
    if (!nlh) return NULL;
    struct genlmsghdr* hdr = nlmsg_data(nlh);
    hdr->cmd = cmd;
    hdr->version = family->version;
    hdr->reserved = 0;
    return (char*)hdr + GENL_HDRLEN;
}

void genl_notify(const struct genl_family* family, struct sk_buff* skb, struct genl_info* info, u32 group, gfp_t flags) {
    struct sock* sk = init_net.genl_sock;
    if (WARN_ON_ONCE(group >= family->n_mcgrps)) { kfree_skb(skb); return; }
    group = family->mcgrp_offset + group;
    int report = info && info->nlhdr ? nlmsg_report(info->nlhdr) : 0;
    nlmsg_notify(sk, skb, info ? info->snd_portid : 0, group, report, flags);
}

int genlmsg_multicast_allns(const struct genl_family* family, struct sk_buff* skb, u32 portid, unsigned int group) {
    return genlmsg_multicast(family, skb, portid, group, GFP_KERNEL);
}

void genl_lock(void) {}
void genl_unlock(void) {}
