#!/bin/bash
# Runs in the OS (login's autorun): unmodified Ubuntu programs from /Linux.
L=/linux.log
t() { echo "== $*" >> $L; "$@" >> $L 2>&1; echo "rc=$?" >> $L; }
echo START > $L
t /Linux/usr/bin/echo hello from glibc
t /Linux/usr/bin/uname -a
t /Linux/usr/bin/ls -la /
t /Linux/usr/bin/ls /usr/lib/x86_64-linux-gnu
t /Linux/usr/bin/cp /Linux/etc/os-release /tmp/osr
t /Linux/usr/bin/md5sum /tmp/osr /Linux/etc/os-release
t /Linux/usr/bin/cat /etc/os-release
t /Linux/bin/bash -c 'echo "bash $BASH_VERSION"; echo $((6*7)); x=$(echo sub); echo "subst $x"; ls /usr/bin | wc -l; cd /etc && pwd; echo a b c | tr a-z A-Z; for i in 1 2 3; do echo -n $i; done; echo'
t /Linux/bin/sh -c 'echo dash ok; type ls'
t /Linux/usr/bin/sort /Linux/etc/passwd -o /tmp/sorted
t /Linux/usr/bin/head -3 /tmp/sorted
t /Linux/usr/bin/python3 -c 'import sys, os; print(sys.version); print(sorted(os.listdir("/"))[:6]); print(sum(range(100)))'
t /Linux/usr/bin/python3 -c 'import subprocess; print(subprocess.run(["echo", "child"], capture_output=True, text=True).stdout.strip())'
t /Linux/usr/bin/python3 -c 'import threading; r=[]; ts=[threading.Thread(target=r.append, args=(i,)) for i in range(4)]; [t.start() for t in ts]; [t.join() for t in ts]; print(sorted(r))'
/bin/dmesg | grep -E "\[linux\]|crash|\[signal\]" >> $L 2>&1
echo END >> $L
sync
/bin/poweroff
