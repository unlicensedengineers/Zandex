// SPDX-License-Identifier: BSD-3-Clause
/*
 * hostap's layer-2 packet interface for Zandex (CONFIG_L2_PACKET=zandex,
 * copied into src/l2_packet by tools/linux-port/build-hostap.sh). There is no
 * AF_PACKET yet: EAPOL goes over nl80211's control port, so this only knows
 * the interface's address (SIOCGIFHWADDR) and refuses to send.
 */
#include "includes.h"
#include <net/if.h>
#include <sys/ioctl.h>

#include "common.h"
#include "l2_packet.h"

struct l2_packet_data {
	char ifname[IFNAMSIZ + 1];
	u8 own_addr[ETH_ALEN];
};

static int read_hwaddr(const char *ifname, u8 *addr)
{
	struct ifreq ifr;
	int s = socket(AF_INET, SOCK_DGRAM, 0);

	if (s < 0)
		return -1;
	os_memset(&ifr, 0, sizeof(ifr));
	os_strlcpy(ifr.ifr_name, ifname, sizeof(ifr.ifr_name));
	if (ioctl(s, SIOCGIFHWADDR, &ifr) < 0) {
		wpa_printf(MSG_ERROR, "l2_packet: SIOCGIFHWADDR %s: %s", ifname, strerror(errno));
		close(s);
		return -1;
	}
	close(s);
	os_memcpy(addr, ifr.ifr_hwaddr.sa_data, ETH_ALEN);
	return 0;
}

int l2_packet_get_own_addr(struct l2_packet_data *l2, u8 *addr)
{
	os_memcpy(addr, l2->own_addr, ETH_ALEN);
	return 0;
}

int l2_packet_send(struct l2_packet_data *l2, const u8 *dst_addr, u16 proto,
		   const u8 *buf, size_t len)
{
	wpa_printf(MSG_DEBUG, "l2_packet: no layer-2 sockets on Zandex; use the control port");
	return -1;
}

struct l2_packet_data * l2_packet_init(
	const char *ifname, const u8 *own_addr, unsigned short protocol,
	void (*rx_callback)(void *ctx, const u8 *src_addr,
			    const u8 *buf, size_t len),
	void *rx_callback_ctx, int l2_hdr)
{
	struct l2_packet_data *l2 = os_zalloc(sizeof(*l2));

	if (!l2)
		return NULL;
	os_strlcpy(l2->ifname, ifname, sizeof(l2->ifname));
	if (own_addr && !is_zero_ether_addr(own_addr))
		os_memcpy(l2->own_addr, own_addr, ETH_ALEN);
	else if (read_hwaddr(ifname, l2->own_addr) < 0) {
		os_free(l2);
		return NULL;
	}
	if (rx_callback)
		wpa_printf(MSG_DEBUG, "l2_packet: %s: frames are not received here (control port)", ifname);
	return l2;
}

struct l2_packet_data * l2_packet_init_bridge(
	const char *br_ifname, const char *ifname, const u8 *own_addr,
	unsigned short protocol,
	void (*rx_callback)(void *ctx, const u8 *src_addr,
			    const u8 *buf, size_t len),
	void *rx_callback_ctx, int l2_hdr)
{
	return l2_packet_init(br_ifname, own_addr, protocol, rx_callback,
			      rx_callback_ctx, l2_hdr);
}

void l2_packet_deinit(struct l2_packet_data *l2)
{
	os_free(l2);
}

int l2_packet_get_ip_addr(struct l2_packet_data *l2, char *buf, size_t len)
{
	return -1;
}

void l2_packet_notify_auth_start(struct l2_packet_data *l2)
{
}

int l2_packet_set_packet_filter(struct l2_packet_data *l2,
				enum l2_packet_filter_type type)
{
	return 0;
}
