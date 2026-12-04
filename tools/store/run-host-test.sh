#!/bin/bash
# The store command against a real server.py, on the host (Linux): store.c is
# plain POSIX + OpenSSL, so the catalog, signature, dependency and record
# logic is checked here in seconds; the in-OS run checks the rest.
# Passes only with "[store-host] SCORE ... fail=0".
set -u
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
work=$(mktemp -d /tmp/store-test.XXXXXX)
port=${STORE_TEST_PORT:-18443}
pass=0; fail=0
ok()  { pass=$((pass+1)); echo "  ok   $1"; }
bad() { fail=$((fail+1)); echo "  FAIL $1"; }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }
cleanup() { [ -f "$work/pid" ] && kill "$(cat "$work/pid")" 2>/dev/null; rm -rf "$work"; }
trap cleanup EXIT

cc -O1 -Wall -o "$work/store" "$repo/outside/iUserApps/net-tools/src/store.c" -lcrypto || { echo "store.c does not build"; exit 1; }
bash "$here/make-keys.sh" "$work/keys" 127.0.0.1 >/dev/null || exit 1

item() {  # id kind version depends
  mkdir -p "$work/items/$1/files"
  printf 'kind=%s\nname=%s\nversion=%s\nsummary=Test item %s\ncategory=Tests\npublisher=InstantOS\nlicense=MIT\n' "$2" "$1" "$3" "$1" > "$work/items/$1/meta"
  [ -z "${4:-}" ] || echo "depends=$4" >> "$work/items/$1/meta"
}
item liba package 1.0;        mkdir -p "$work/items/liba/files/lib";  echo a1 > "$work/items/liba/files/lib/liba.txt"
item tool package 1.0 liba;   mkdir -p "$work/items/tool/files/bin";  echo t1 > "$work/items/tool/files/bin/tool"; echo old > "$work/items/tool/files/bin/tool-old"
item hello app 1.0 tool;      mkdir -p "$work/items/hello/files/Hello"; echo '{}' > "$work/items/hello/files/Hello/app.json"
item nic driver 1.0;          echo x > "$work/items/nic/files/nic.idrv"
publish() { python3 "$here/publish.py" --items "$work/items" --out "$work/root" --key "$work/keys/signing.key"; }
publish >/dev/null || { echo "publish failed"; exit 1; }

python3 "$here/server.py" --root "$work/root" --cert "$work/keys/server.pem" --key "$work/keys/server.key" \
  --port "$port" --bind 127.0.0.1 --pidfile "$work/pid" 2>"$work/server.log" &
for _ in $(seq 50); do curl -s --cacert "$work/keys/ca.pem" "https://127.0.0.1:$port/catalog" >/dev/null && break; sleep 0.1; done

export HOME="$work/home" USER=tester STORE_URL="https://127.0.0.1:$port" STORE_CA="$work/keys/public/store-ca.pem" STORE_KEY="$work/keys/public/store-key.pem"
mkdir -p "$HOME"
run_store() {
  if [ "$(id -u)" = 0 ]; then   # as root the command would install into the machine: run as nobody
    setpriv --reuid nobody --regid nogroup --clear-groups env HOME="$HOME" USER=tester STORE_URL="$STORE_URL"       STORE_CA="$STORE_CA" STORE_KEY="$STORE_KEY" "$work/store" "$@"
  else
    "$work/store" "$@"
  fi
}
if [ "$(id -u)" = 0 ]; then chmod -R a+rX "$work"; chown -R nobody "$HOME"; fi
S=run_store

check "refresh"                         '$S refresh | grep -q "4 items"'
check "list shows the items"            '[ "$($S list --machine | wc -l)" = 4 ]'
check "search by word"                  '$S search hello | grep -q "^hello "'
out=$($S install hello --progress 2>&1)
check "install pulls its dependencies"  'echo "$out" | grep -q "@plan 3 "'
check "dependencies first"              '[ "$(echo "$out" | grep "^@installed" | cut -d" " -f2 | tr "\n" " ")" = "liba tool hello " ]'
check "the app is in ~/Apps"            '[ -f "$HOME/Apps/Hello/app.json" ]'
check "packages are in ~/.local"        '[ -f "$HOME/.local/bin/tool" ] && [ -f "$HOME/.local/lib/liba.txt" ]'
check "a program is executable"         '[ -x "$HOME/.local/bin/tool" ]'
check "dependencies marked automatic"   'grep -q "^auto=1" "$HOME/.local/share/store/liba" && grep -q "^auto=0" "$HOME/.local/share/store/hello"'
check "installed twice changes nothing" '$S install hello | grep -q "already installed"'
check "remove refuses what is needed"   '! $S remove liba 2>&1 | grep -q Removed && [ -f "$HOME/.local/lib/liba.txt" ]'
check "a driver needs root"             '$S install nic 2>&1 | grep -q "only root"'
check "an unknown item"                 '$S install nothere 2>&1 | grep -q "has no nothere"'

# A new version: one file changed, one gone.
sed -i 's/^version=.*/version=2.0/' "$work/items/tool/meta"; echo t2 > "$work/items/tool/files/bin/tool"; rm "$work/items/tool/files/bin/tool-old"
sleep 1; publish >/dev/null
check "list --updates sees it"          '$S refresh >/dev/null; $S list --updates --machine | grep -q "^tool	.*	update	1.0"'
check "update installs it"              '$S update | grep -q "tool 2.0" && [ "$(cat "$HOME/.local/bin/tool")" = t2 ]'
check "a file the new version dropped"  '[ ! -e "$HOME/.local/bin/tool-old" ]'
check "nothing left to update"          '$S update | grep -q "up to date"'

# Ratings.
check "rate"                            '$S rate hello 4 "Works well & fast" | grep -q "Rated hello 4"'
check "a second rating replaces"        'sleep 2; $S rate hello 2 >/dev/null; $S reviews hello | grep -q "^summary 20 1 0 1 0 0 0"'
check "ratings reach the list"          '$S list --machine | grep "^hello	" | cut -f12,13 | grep -q "^20	1$"'
check "rating needs the item installed" '$S rate nic 5 2>&1 | grep -q "install nic before"'

# Tampering.
cp "$work/root/catalog" "$work/catalog.good"
sed -i 's/^summary=Test item hello/summary=Evil/' "$work/root/catalog"
check "a changed catalog is refused"    '$S refresh 2>&1 | grep -q "signature is wrong" && $S info hello | grep -q "Test item hello"'
cp "$work/catalog.good" "$work/root/catalog"
echo junk >> "$work/root/pkg/nic-1.0.tar.gz"
item extra package 1.0; mkdir -p "$work/items/extra/files/bin"; echo e > "$work/items/extra/files/bin/extra"
sleep 1; publish >/dev/null; echo junk >> "$work/root/pkg/extra-1.0.tar.gz"
check "a changed download is refused"   '$S refresh >/dev/null; $S install extra 2>&1 | grep -q "checksum is wrong" && [ ! -e "$HOME/.local/bin/extra" ]'
serial=$(grep '^serial=' "$work/root/catalog")
cp "$work/root/catalog" "$work/catalog.new"; cp "$work/root/catalog.sig" "$work/sig.new"
# An old, correctly signed catalog played back.
cp "$work/catalog.good" "$work/root/catalog"; openssl pkeyutl -sign -inkey "$work/keys/signing.key" -rawin -in "$work/root/catalog" -out "$work/root/catalog.sig"
check "an older catalog is refused"     '$S refresh 2>&1 | grep -q "older catalog"'
cp "$work/catalog.new" "$work/root/catalog"; cp "$work/sig.new" "$work/root/catalog.sig"

# The wrong CA.
bash "$here/make-keys.sh" "$work/other" 127.0.0.1 >/dev/null
chmod -R a+rX "$work/other"
check "another CA's server is refused"  'STORE_CA=$work/other/public/store-ca.pem $S refresh 2>&1 | grep -q "certificate is not the one"'
export STORE_CA="$work/keys/public/store-ca.pem"

check "remove the app"                  '$S remove hello | grep -q "Removed hello" && [ ! -e "$HOME/Apps/Hello" ]'
check "then what it needed"             '$S remove tool >/dev/null && $S remove liba >/dev/null && [ ! -e "$HOME/.local/lib/liba.txt" ] && [ -z "$($S list --installed --machine)" ]'

# publish.py refuses a circle and a missing dependency.
echo "depends=hello" >> "$work/items/liba/meta"
check "publish refuses a circle"        'publish 2>&1 | grep -q "dependency circle"'
sed -i '$d' "$work/items/liba/meta"; echo "depends=ghost" >> "$work/items/liba/meta"
check "publish refuses a missing one"   'publish 2>&1 | grep -q "not an item"'

echo "[store-host] SCORE pass=$pass fail=$fail"
[ "$fail" = 0 ]
