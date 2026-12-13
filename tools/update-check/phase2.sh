#!/bin/bash
# The second start of tools/run-update-check.sh: the kernel installed the
# update before anything ran. Then asks for Go back (the file Troubleshoot's
# Go back leaves) for the third start.
export PATH=/bin:/usr/bin
pass=0 fail=0
ok() { echo "UPDCHECK PASS: $1"; pass=$((pass + 1)); }
no() { echo "UPDCHECK FAIL: $1"; fail=$((fail + 1)); }
V=0.1.0-test.2
grep -q "version=$V" /System/version && ok "the system is $V" || no "version ($(cat /System/version))"
grep -q "^version $V" /System/manifest && ok "the manifest is $V's" || no "manifest"
good=1
while read -r path sum; do
  [ -n "$path" ] || continue
  got=$(sha256sum "/$path" 2>/dev/null | cut -d' ' -f1)
  [ "$got" = "$sum" ] || { good=0; echo "  /$path: $got, want $sum"; }
done < /updtest/expect
[ $good = 1 ] && ok "every changed file is in place" || no "files in place"
[ ! -e /bin/net-smoke ] && ok "the removed file is gone" || no "net-smoke still there"
[ -e /config/update/previous/files/bin/net-smoke ] && [ -e /config/update/previous/files/bin/kernel.map ] \
  && ok "the old files are kept" || no "previous ($(ls -R /config/update/previous 2>&1 | head))"
[ ! -e /config/update/apply ] && [ ! -e /config/update/staged/$V ] && ok "apply and staged are cleared" || no "left over"
grep -q "installed $V" /config/update/history && ok "history: installed" || no "history ($(cat /config/update/history 2>&1))"
dmesg 2>/dev/null | grep -aq "\[update\] installed Zandex $V" && ok "the kernel says so" || no "kernel log"
for i in $(seq 1 20); do [ "$(setting get update.current)" = "$V" ] && break; sleep 1; done
[ "$(setting get update.current)" = "$V" ] && ok "update-manager runs $V" || no "update.current $(setting get update.current)"
[ ! -e /config/update/pending ] && ok "nothing pending" || no "pending ($(cat /config/update/pending))"
dmesg 2>/dev/null | grep -a "\[update\]" | tail -6
printf 'version=back\n' > /config/update/rollback
cp /updtest/phase3.sh /autorun.sh
sync
echo "UPDCHECK SCORE2 pass=$pass fail=$fail"
echo UPDCHECK2_DONE
