#!/bin/bash
# A PPPoE-like internet connection for a QEMU guest, on Linux as root: the guest
# is on a tap device in the network namespace "ios-rt", which routes it to the
# internet over a link of MTU 1492 (IP packets that may not be fragmented and
# do not fit get an ICMP "fragmentation needed", others are fragmented). No
# slirp, so the guest's own TCP talks to the real servers.
#
#   pppoe.sh up [EXTRA_DNS]   make it (router.py gives the guest 10.77.0.2)
#   pppoe.sh run COMMAND...   run COMMAND in the namespace; its QEMU takes
#                             -netdev tap,id=net0,ifname=ios-tap,script=no,downscript=no
#   pppoe.sh down             remove it all
#   MTU=1492  CLAMP=1 (the router clamps the MSS of SYNs, as good ones do)
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
NS=ios-rt; EXT="$(ip route show default | sed -n 's/.* dev \([^ ]*\).*/\1/p' | head -1)"
case "$1" in
up)
  ip netns add $NS
  ip link add ios-up type veth peer name ios-wan netns $NS
  ip addr add 10.99.0.1/24 dev ios-up; ip link set ios-up mtu "${MTU:-1492}" up
  ip netns exec $NS ip addr add 10.99.0.2/24 dev ios-wan
  ip netns exec $NS ip link set ios-wan mtu "${MTU:-1492}" up
  ip netns exec $NS ip link set lo up
  ip netns exec $NS ip route add default via 10.99.0.1
  ip netns exec $NS ip tuntap add ios-tap mode tap
  ip netns exec $NS ip addr add 10.77.0.1/24 dev ios-tap
  ip netns exec $NS ip link set ios-tap up
  ip netns exec $NS sysctl -qw net.ipv4.ip_forward=1
  ip netns exec $NS iptables -t nat -A POSTROUTING -o ios-wan -j MASQUERADE
  [ "${CLAMP:-0}" = 1 ] && ip netns exec $NS iptables -t mangle -A FORWARD -p tcp --tcp-flags SYN,RST SYN -j TCPMSS --clamp-mss-to-pmtu
  sysctl -n net.ipv4.ip_forward > /run/ios-rt.forward
  iptables -t nat -A POSTROUTING -s 10.99.0.0/24 -o "$EXT" -j MASQUERADE
  iptables -A FORWARD -s 10.99.0.0/24 -i ios-up -j ACCEPT
  iptables -A FORWARD -d 10.99.0.0/24 -o ios-up -m conntrack --ctstate ESTABLISHED,RELATED -j ACCEPT
  iptables -A FORWARD ! -i ios-up -j DROP
  sysctl -qw net.ipv4.ip_forward=1
  mkdir -p /etc/netns/$NS
  ip netns exec $NS setsid python3 "$here/router.py" ios-tap 10.77.0.1 10.77.0.2 1.1.1.1 ${2:-} > /run/ios-rt.log 2>&1 < /dev/null &
  echo $! > /run/ios-rt.pid ;;
run) shift; exec ip netns exec $NS "$@" ;;
down)
  pkill -f "[r]outer.py ios-tap" || true
  iptables -D FORWARD ! -i ios-up -j DROP || true
  iptables -D FORWARD -d 10.99.0.0/24 -o ios-up -m conntrack --ctstate ESTABLISHED,RELATED -j ACCEPT || true
  iptables -D FORWARD -s 10.99.0.0/24 -i ios-up -j ACCEPT || true
  iptables -t nat -D POSTROUTING -s 10.99.0.0/24 -o "$EXT" -j MASQUERADE || true
  [ -f /run/ios-rt.forward ] && sysctl -qw net.ipv4.ip_forward="$(cat /run/ios-rt.forward)"
  ip link del ios-up 2>/dev/null || true
  ip netns del $NS 2>/dev/null || true; rm -rf /etc/netns/$NS /run/ios-rt.* ;;
esac
