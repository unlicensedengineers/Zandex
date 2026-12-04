#!/usr/bin/env bash
# The Store's window, checked (Git Bash on Windows; QEMU with WHPX): makes
# test keys, five items (an app that needs a tool that needs a library, a
# driver, a theme) and an ext4 root in WSL, serves them with server.py on
# Windows' Python (10.0.2.2 to the guest) and runs window-check.py.
# Passes only with "[store-window] SCORE ... fail=0". Screendumps and the
# serial log land in build/store-window.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && cd .. && pwd)"
OUT="$ROOT/build/store-window"
QEMU_DIR="${QEMU_DIR:-/c/Program Files/qemu}"
mkdir -p "$OUT"
[ -f "$ROOT/build/iboot.iso" ] || { echo "missing build/iboot.iso" >&2; exit 2; }

wsl -e bash -lc '
set -e
cd /mnt/d/projects/InstantOS
w=$(mktemp -d ~/store-window.XXXXXX); trap "rm -rf $w" EXIT
bash tools/store/make-keys.sh $w/keys 10.0.2.2 >/dev/null
item() { mkdir -p $w/items/$1/files; printf "kind=%s\nname=%s\nversion=1.0\nsummary=%s\ndescription=%s\ncategory=%s\npublisher=InstantOS\nlicense=MIT\nicon=%s\ntone=%s\n" "$2" "$3" "$4" "$5" "$6" "$7" "$8" > $w/items/$1/meta; [ -z "${9:-}" ] || echo "depends=$9" >> $w/items/$1/meta; }
item liba package "Lib A" "A small library" "A library other things need. It holds one file." Libraries layers grey
mkdir -p $w/items/liba/files/lib $w/items/liba/files/share; echo a1 > $w/items/liba/files/lib/liba.txt; head -c 3000000 /dev/urandom > $w/items/liba/files/share/big.bin
item tool package "Tool" "A command for the terminal" "Prints a line. It needs Lib A." Compilers terminal grey liba
mkdir -p $w/items/tool/files/bin; printf "#!/bin/sh\necho tool 1\n" > $w/items/tool/files/bin/tool; chmod +x $w/items/tool/files/bin/tool
item hello app "Hello" "A greeting that spins" "Hello is the cube under another name: the window check gets it, opens it and removes it. It needs Tool, which needs Lib A, so three things are installed in order." Graphics cube violet tool
mkdir -p $w/items/hello/files/Hello; cp build/cube $w/items/hello/files/Hello/hello.app; cp assets/icons/cube.svg $w/items/hello/files/Hello/hello.svg
printf "{ \"name\": \"Hello\", \"description\": { \"default\": \"A greeting that spins\" }, \"launch\": \"hello.app\", \"icon\": \"hello.svg\" }\n" > $w/items/hello/files/Hello/app.json
item nic driver "Test network driver" "Not a real driver" "A file that is not a module, to show the Drivers page." Network network blue
echo not-a-module > $w/items/nic/files/nic.idrv
item dusk theme "Dusk" "A warm dark theme" "Not a real theme file yet." Themes palette amber
echo "{}" > $w/items/dusk/files/Dusk.json
rm -rf build/store-window/root; python3 tools/store/publish.py --items $w/items --out build/store-window/root --key $w/keys/signing.key
cp $w/keys/server.pem $w/keys/server.key build/store-window/
mkdir -p $w/stage/storetest $w/stage/tmp $w/stage/root $w/stage/Apps $w/stage/config
cp $w/keys/public/store-ca.pem $w/keys/public/store-key.pem $w/stage/storetest/
printf "url=https://10.0.2.2:18444\nca=/storetest/store-ca.pem\nkey=/storetest/store-key.pem\n" > $w/stage/config/store.conf
truncate -s 512M $w/disk.img
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d $w/stage $w/disk.img
cp $w/disk.img build/store-window/disk.img
' || exit 1

cd "$OUT"
cp "$ROOT/build/iboot.iso" iboot.iso
rm -f server.pid
python.exe "$(cygpath -w "$ROOT/tools/store/server.py")" --root root --cert server.pem --key server.key \
  --port 18444 --bind 127.0.0.1 --pidfile server.pid 2> server.log &
trap '[ -f server.pid ] && taskkill //F //PID "$(cat server.pid)" >/dev/null 2>&1' EXIT
python.exe "$(cygpath -w "$ROOT/tools/store/window-check.py")" --qemu "$(cygpath -w "$QEMU_DIR/qemu-system-x86_64.exe")" \
  --firmware "$(cygpath -w "$QEMU_DIR/share")" --iso iboot.iso --disk disk.img --out . --whpx
