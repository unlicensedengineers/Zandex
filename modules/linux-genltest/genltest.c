// SPDX-License-Identifier: GPL-2.0
/*
 * A generic netlink family written as a Linux module would be, to check the
 * layer's genetlink (plans/linux-drivers.md step 3): "lkpi_test" with an echo
 * command (a u32 and a string, checked by the policy; the answer adds them up
 * and is also sent to the "events" group), a dump of 300 entries over several
 * messages, and a command only an administrator may use.
 */
#include <linux/module.h>
#include <net/genetlink.h>

enum {
    LKPI_TEST_ATTR_UNSPEC,
    LKPI_TEST_ATTR_VALUE,     /* u32 */
    LKPI_TEST_ATTR_TEXT,      /* string, at most 31 bytes */
    LKPI_TEST_ATTR_INDEX,     /* u32, in dumps */
    __LKPI_TEST_ATTR_MAX,
};
#define LKPI_TEST_ATTR_MAX (__LKPI_TEST_ATTR_MAX - 1)

enum {
    LKPI_TEST_CMD_UNSPEC,
    LKPI_TEST_CMD_ECHO,
    LKPI_TEST_CMD_LIST,
    LKPI_TEST_CMD_ADMIN,
};

static const struct nla_policy lkpi_test_policy[LKPI_TEST_ATTR_MAX + 1] = {
    [LKPI_TEST_ATTR_VALUE] = { .type = NLA_U32 },
    [LKPI_TEST_ATTR_TEXT] = { .type = NLA_NUL_STRING, .len = 31 },
    [LKPI_TEST_ATTR_INDEX] = NLA_POLICY_MAX(NLA_U32, 1000),
};

static struct genl_family lkpi_test_family;

static int lkpi_test_echo(struct sk_buff* skb, struct genl_info* info) {
    if (GENL_REQ_ATTR_CHECK(info, LKPI_TEST_ATTR_VALUE)) return -EINVAL;
    u32 value = nla_get_u32(info->attrs[LKPI_TEST_ATTR_VALUE]);
    const char* text = info->attrs[LKPI_TEST_ATTR_TEXT] ? nla_data(info->attrs[LKPI_TEST_ATTR_TEXT]) : "";
    struct sk_buff* msg = genlmsg_new(NLMSG_GOODSIZE, GFP_KERNEL);
    if (!msg) return -ENOMEM;
    void* hdr = genlmsg_put_reply(msg, info, &lkpi_test_family, 0, LKPI_TEST_CMD_ECHO);
    if (!hdr || nla_put_u32(msg, LKPI_TEST_ATTR_VALUE, value + 1) || nla_put_string(msg, LKPI_TEST_ATTR_TEXT, text)) {
        nlmsg_free(msg);
        return -EMSGSIZE;
    }
    genlmsg_end(msg, hdr);
    struct sk_buff* event = skb_copy(msg, GFP_KERNEL);
    int err = genlmsg_reply(msg, info);
    if (event) genlmsg_multicast(&lkpi_test_family, event, 0, 0, GFP_KERNEL);
    return err;
}

static int lkpi_test_list(struct sk_buff* skb, struct netlink_callback* cb) {
    long i = cb->args[0];
    for (; i < 300; ++i) {
        void* hdr = genlmsg_put(skb, NETLINK_CB(cb->skb).portid, cb->nlh->nlmsg_seq, &lkpi_test_family, NLM_F_MULTI,
                                LKPI_TEST_CMD_LIST);
        if (!hdr) break;
        if (nla_put_u32(skb, LKPI_TEST_ATTR_INDEX, (u32)i) || nla_put_string(skb, LKPI_TEST_ATTR_TEXT, "entry")) {
            genlmsg_cancel(skb, hdr);
            break;
        }
        genlmsg_end(skb, hdr);
    }
    cb->args[0] = i;
    return i < 300 ? skb->len : 0;
}

static int lkpi_test_admin(struct sk_buff* skb, struct genl_info* info) { return 0; }

static const struct genl_ops lkpi_test_ops[] = {
    { .cmd = LKPI_TEST_CMD_ECHO, .doit = lkpi_test_echo },
    { .cmd = LKPI_TEST_CMD_LIST, .dumpit = lkpi_test_list },
    { .cmd = LKPI_TEST_CMD_ADMIN, .doit = lkpi_test_admin, .flags = GENL_ADMIN_PERM },
};

static const struct genl_multicast_group lkpi_test_groups[] = {
    { .name = "events" },
};

static struct genl_family lkpi_test_family = {
    .name = "lkpi_test",
    .version = 1,
    .maxattr = LKPI_TEST_ATTR_MAX,
    .policy = lkpi_test_policy,
    .ops = lkpi_test_ops,
    .n_ops = ARRAY_SIZE(lkpi_test_ops),
    .mcgrps = lkpi_test_groups,
    .n_mcgrps = ARRAY_SIZE(lkpi_test_groups),
    .resv_start_op = LKPI_TEST_CMD_ADMIN + 1,
    .module = THIS_MODULE,
};

static int __init lkpi_test_init(void) {
    int err = genl_register_family(&lkpi_test_family);
    if (!err) pr_info("lkpi_test: family %d, events group %u\n", lkpi_test_family.id, lkpi_test_family.mcgrp_offset);
    return err;
}
module_init(lkpi_test_init);
MODULE_LICENSE("GPL");
