#!/bin/bash
# Runs in the OS (login's autorun): apt in the Ubuntu tree at /Linux.
L=/linux.log
t() { echo "== $*" >> $L; "$@" >> $L 2>&1; echo "rc=$?" >> $L; }
echo START > $L
t /Linux/usr/bin/python3 /root/sys.py
echo 'deb http://archive.ubuntu.com/ubuntu noble main universe' > /Linux/etc/apt/sources.list
echo 'APT::Sandbox::User "root";' > /Linux/etc/apt/apt.conf.d/99zandex
for i in $(seq 1 60); do grep -q nameserver /etc/resolv.conf 2>/dev/null && break; sleep 1; done
t /Linux/usr/bin/getent hosts archive.ubuntu.com
t /Linux/usr/bin/apt-get -o Acquire::Languages=none update
t /Linux/usr/bin/apt-get install -y --no-install-recommends hello cowsay tree
t /Linux/usr/bin/hello
t /Linux/usr/games/cowsay "apt on Zandex"
t /Linux/usr/bin/tree -L 1 /Linux/usr
t /Linux/usr/bin/perl -e "print qq(perl \$^V\\n)"
t /Linux/usr/bin/sh -c "dpkg -l hello cowsay tree perl | tail -4; tail -3 /var/log/dpkg.log"
/bin/dmesg | grep -E "\[linux\]|crash|\[signal\]" >> $L 2>&1
echo END >> $L
sync
/bin/poweroff
