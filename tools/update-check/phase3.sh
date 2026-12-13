#!/bin/bash
# The third start of tools/run-update-check.sh: Go back put release A back.
export PATH=/bin:/usr/bin
pass=0 fail=0
ok() { echo "UPDCHECK PASS: $1"; pass=$((pass + 1)); }
no() { echo "UPDCHECK FAIL: $1"; fail=$((fail + 1)); }
V=0.1.0-test.2
! grep -q "version=$V" /System/version && ok "the system is back on $(sed -n 's/version=//p' /System/version)" || no "still $V"
! grep -q "^version $V" /System/manifest && ok "the old manifest is back" || no "manifest"
good=1
while read -r path sum; do
  [ -n "$path" ] || continue
  got=$(sha256sum "/$path" 2>/dev/null | cut -d' ' -f1)
  [ "$got" = "$sum" ] || { good=0; echo "  /$path: $got, want $sum"; }
done < /updtest/expect-old
[ $good = 1 ] && ok "the old files are back, the removed one too" || no "old files"
[ ! -e /System/update-test.txt ] && ok "the file the update added is gone" || no "update-test.txt still there"
[ ! -e /config/update/previous ] && [ ! -e /config/update/rollback ] && ok "previous and rollback are cleared" || no "left over"
grep -q "went back to" /config/update/history && ok "history: went back" || no "history"
for i in $(seq 1 20); do [ ! -e /config/update/rolled-back ] && break; sleep 1; done
[ ! -e /config/update/rolled-back ] && ok "update-manager finished going back" || no "rolled-back left"
dmesg 2>/dev/null | grep -a "\[update\]" | tail -6
echo "UPDCHECK SCORE3 pass=$pass fail=$fail"
echo UPDCHECK3_DONE
