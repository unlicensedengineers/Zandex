// SPDX-License-Identifier: GPL-2.0
/* Functions Linux's networking headers declare for the Wi-Fi stack and the
 * layer has nothing behind: drop reasons are not traced. */
#include <lkpi/lkpi.h>
#include <net/dropreason.h>

void drop_reasons_register_subsys(enum skb_drop_reason_subsys subsys, const struct drop_reason_list* list) {
    (void)subsys; (void)list;
}

void drop_reasons_unregister_subsys(enum skb_drop_reason_subsys subsys) { (void)subsys; }
