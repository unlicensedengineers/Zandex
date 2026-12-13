#!/bin/bash
# Runs inside Zandex (login's /autorun.sh) for tools/run-update-check.sh:
# zupdate against the fake release server on the host (10.0.2.2).
export PATH=/bin:/usr/bin
pass=0 fail=0
ok() { echo "UPDCHECK PASS: $1"; pass=$((pass + 1)); }
no() { echo "UPDCHECK FAIL: $1"; fail=$((fail + 1)); }
srv=http://10.0.2.2:18480
V=0.1.0-test.2
for i in $(seq 1 60); do netcfg 2>/dev/null | grep -q "10.0.2" && break; sleep 1; done

out=$(zupdate status 2>&1); echo "$out"
echo "$out" | grep -q "^Zandex " && ok "status names the installed version" || no "status ($out)"

# a list changed after signing is refused
out=$(UPDATE_URL=$srv/badsig zupdate check --progress 2>&1); echo "$out"
echo "$out" | grep -q "@error the list of releases is not signed" && ok "a tampered list is refused" || no "tampered list ($out)"

out=$(zupdate check --progress 2>&1); echo "$out"
echo "$out" | grep -q "@available $V " && ok "check finds $V" || no "check ($out)"
grep -q "serial=1900000000" /config/update/state && ok "the serial is kept" || no "serial ($(cat /config/update/state))"

# a correctly signed but older list is refused
out=$(UPDATE_URL=$srv/old zupdate check --progress 2>&1); echo "$out"
echo "$out" | grep -q "@error the server sent an older list" && ok "an older list is refused" || no "older list ($out)"

out=$(zupdate download --progress 2>&1); echo "$out" | grep -v "^@progress"
echo "$out" | grep -q "@ready $V 4" && ok "download stages 4 files" || no "download"
good=1
while read -r path sum; do
  [ -n "$path" ] || continue
  got=$(sha256sum "/config/update/staged/$V/files/$path" 2>/dev/null | cut -d' ' -f1)
  [ "$got" = "$sum" ] || { good=0; echo "  $path: $got, want $sum"; }
done < /updtest/expect
[ $good = 1 ] && ok "every staged file has the manifest's hash" || no "staged hashes"
grep -q "version=$V" /config/update/pending && ok "the update is pending" || no "pending ($(cat /config/update/pending 2>&1))"
[ ! -e "/config/update/staged/$V/files/bin/net-smoke" ] && ok "nothing staged for the removed file" || no "removed file staged"

# again: everything is there already
out=$(zupdate download --progress 2>&1)
echo "$out" | grep -q "@ready $V 0" && ok "a second download fetches nothing" || no "second download ($(echo "$out" | grep -v progress))"

# the daemon, through the settings store
[ "$(setting get update.current)" != "" ] && ok "update-manager publishes the installed version ($(setting get update.current))" || no "update.current"
zupdate cancel
setting set update.request "check 1"
for i in $(seq 1 30); do [ "$(setting get update.state)" = available ] && break; sleep 1; done
[ "$(setting get update.state)" = available ] && [ "$(setting get update.version)" = "$V" ] && ok "update-manager checks when asked" || no "daemon check ($(setting get update.state) $(setting get update.error))"
setting set update.request "download 2"
for i in $(seq 1 60); do [ "$(setting get update.state)" = ready ] && break; sleep 1; done
[ "$(setting get update.state)" = ready ] && ok "update-manager downloads when asked" || no "daemon download ($(setting get update.state) $(setting get update.error))"
setting set update.channel beta
setting set update.request "check 3"
for i in $(seq 1 30); do [ "$(setting get update.state)" = none ] && break; sleep 1; done
[ "$(setting get update.state)" = none ] && ok "an empty channel says so" || no "beta channel ($(setting get update.state))"
setting set update.channel alpha

# the restart button, without the restart (the host boots the disk again)
out=$(zupdate install --no-restart 2>&1); echo "$out"
grep -q "version=$V" /config/update/apply && ok "install marks the update for the next start" || no "install ($out)"
cp /updtest/phase2.sh /autorun.sh
sync

dmesg 2>/dev/null | grep -a "\[update\]" | tail -5
echo "UPDCHECK SCORE pass=$pass fail=$fail"
echo UPDCHECK_DONE
