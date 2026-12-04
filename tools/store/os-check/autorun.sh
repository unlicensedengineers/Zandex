# The Store's command checked inside InstantOS as root (tools/store/run-os-check.sh):
# login runs this as /autorun.sh once the desktop is up. The catalog comes
# from server.py on the host (10.0.2.2) with the test's own keys.
exec > /autorun.log 2>&1
say() { echo "$*"; echo "$*" > /dev/console; }
export PATH=/usr/bin:/bin HOME=/root USER=root
export STORE_URL=https://10.0.2.2:18443 STORE_CA=/storetest/store-ca.pem STORE_KEY=/storetest/store-key.pem
pass=0; fail=0
check() { if eval "$2"; then pass=$((pass+1)); say "STORECHECK ok $1"; else fail=$((fail+1)); say "STORECHECK FAIL $1"; fi; }
say STORECHECK_BEGIN
for n in 1 2 3 4 5 6 7 8 9 10; do store refresh > /tmp/refresh.out 2>&1 && break; sleep 2; done
cat /tmp/refresh.out
check "refresh"                        'grep -q "4 items" /tmp/refresh.out'
check "list"                           '[ "$(store list --machine | wc -l)" = 4 ]'
store install hello --progress > /tmp/install.out 2>&1; cat /tmp/install.out
check "install with dependencies"      'grep -q "^@plan 3 " /tmp/install.out && grep -q "^@done" /tmp/install.out'
check "dependencies first"             '[ "$(grep "^@installed" /tmp/install.out | cut -d" " -f2 | tr "\n" " ")" = "liba tool hello " ]'
check "download progress reported"     'grep -q "^@progress 100" /tmp/install.out'
check "root installs the app for all"  '[ -f /Apps/Hello/app.json ]'
check "packages go to /usr"            '[ -x /usr/bin/tool ] && [ "$(/usr/bin/tool)" = "tool 1" ] && [ -f /usr/lib/liba.txt ]'
check "records in /config/store/installed"      'grep -q "^f /usr/bin/tool" /config/store/installed/tool'
check "a big file arrives whole"       '[ "$(sha256sum < /usr/share/big.bin | cut -d" " -f1)" = "$(cat /storetest/big.sha256)" ]'
check "remove refuses what is needed"  'store remove liba 2>&1 | grep -q "needs liba"'
store install nic > /tmp/nic.out 2>&1; cat /tmp/nic.out
check "a driver lands in /drivers"     '[ -f /drivers/nic.idrv ] && grep -q "after a restart" /tmp/nic.out'
check "rate and read back"             'store rate hello 5 "Runs in InstantOS" | grep -q "Rated hello 5" && store reviews hello | grep -q "^summary 50 1"'
check "remove"                         'store remove hello | grep -q Removed && [ ! -e /Apps/Hello ] && store remove tool >/dev/null && [ ! -e /usr/bin/tool ]'
check "wrong key refuses the catalog"  'STORE_KEY=/storetest/other-key.pem store refresh 2>&1 | grep -q "signature is wrong"'
say "STORECHECK SCORE pass=$pass fail=$fail"
say STORECHECK_DONE
