# Python checked inside Zandex (tools/run-python-check.sh): login runs this as
# /autorun.sh once the desktop is up. The interpreter, its modules, a
# selection of CPython's own test suite (regrtest; a test module that fails
# only in known ways is a GAP line, see KNOWN below) and pip from PyPI.
# Without /usr/bin/python3 on the disk Python comes from the Store first.
exec > /autorun.log 2>&1
say() { echo "$*"; echo "$*" > /dev/console; }
export PATH=/usr/bin:/bin HOME=/root USER=root LANG=en_US.UTF-8 TERM=xterm-256color
pass=0; fail=0
check() { if eval "$2"; then pass=$((pass+1)); say "PYCHECK ok $1"; else fail=$((fail+1)); say "PYCHECK FAIL $1"; fi; }
show() { tail -n "${2:-8}" "$1" | cut -c1-300 | while read -r line; do say "PYOUT $line"; done; }
say PYCHECK_BEGIN
if [ ! -x /usr/bin/python3 ]; then
  for n in 1 2 3 4 5 6 7 8 9 10; do store refresh > /tmp/refresh.out 2>&1 && break; sleep 2; done
  store install python --progress > /tmp/install.out 2>&1; tail -5 /tmp/install.out
  check "the Store installs python" 'grep -q "^@installed python " /tmp/install.out'
fi
mkdir -p /work /pyout; cd /work

python3 -c 'print(6*7)' > /tmp/p.out 2>&1; r=$?
[ $r = 0 ] || show /tmp/p.out
check "python3 runs"                      '[ $r = 0 ] && [ "$(cat /tmp/p.out)" = 42 ]'
python3 - > /tmp/mods.out 2>&1 <<'EOF'
import importlib
bad = []
for m in ["ssl", "hashlib", "sqlite3", "zlib", "bz2", "lzma", "ctypes", "readline", "curses", "_curses_panel",
          "json", "socket", "select", "subprocess", "threading", "multiprocessing", "asyncio", "decimal",
          "_ctypes", "uuid", "mmap", "fcntl", "termios", "pty", "resource", "grp", "pwd", "unicodedata",
          "_datetime", "zoneinfo", "csv", "struct", "array", "math", "cmath", "_posixsubprocess", "_queue"]:
    try: importlib.import_module(m)
    except Exception as e: bad.append(f"{m}: {e}")
print("MODULES_BAD", len(bad)); [print(b) for b in bad]
EOF
grep -q "MODULES_BAD 0" /tmp/mods.out || show /tmp/mods.out 20
check "every built-in module imports"     'grep -q "MODULES_BAD 0" /tmp/mods.out'
check "ssl has OpenSSL 3 and the CA bundle" 'python3 -c "import ssl; assert ssl.OPENSSL_VERSION.startswith(\"OpenSSL 3\"); c=ssl.create_default_context(); assert c.cert_store_stats()[\"x509_ca\"] > 50" 2>/tmp/ssl.err' || show /tmp/ssl.err
check "sys.prefix is where python is"     '[ "$(python3 -c "import sys; print(sys.prefix)")" = /usr ]'
check "sqlite3, ctypes and lzma work"     'python3 -c "
import sqlite3, ctypes, ctypes.util, lzma, bz2, zlib
c = sqlite3.connect(\":memory:\"); assert c.execute(\"select 6*7\").fetchone()[0] == 42
libc = ctypes.CDLL(None); assert libc.strlen(b\"zandex\") == 6
d = b\"x\" * 10000
assert lzma.decompress(lzma.compress(d)) == d and bz2.decompress(bz2.compress(d)) == d and zlib.decompress(zlib.compress(d)) == d
" 2>/tmp/m.err' || show /tmp/m.err

# CPython's own tests: each module run alone, its result line kept.
# KNOWN: modules with failures understood and recorded as GAPs (not counted).
KNOWN=""
[ -f /pytest/known ] && KNOWN=$(sed 's/#.*//' /pytest/known | tr '\n' ' ')
for t in test_os test_socket test_ssl test_subprocess test_threading test_sqlite3 test_json test_ctypes \
         test_zlib test_bz2 test_lzma test_hashlib test_select test_selectors test_signal test_fcntl \
         test_pty test_time test_datetime test_math test_str test_re test_asyncio test_urllib \
         test_tempfile test_shutil test_pathlib test_io test_mmap test_struct test_decimal test_csv \
         test_zipfile test_tarfile test_logging test_dict test_list test_set test_string test_float; do
  timeout 900 python3 -m test "$t" -j0 --timeout 300 -q -W > /pyout/$t.out 2>&1; r=$?
  res=$(grep -a "^Result:\|^== Tests result:\|Tests result:" /pyout/$t.out | tail -1)
  if [ $r = 0 ]; then
    pass=$((pass+1)); say "PYCHECK ok $t ($res)"
  elif echo " $KNOWN " | grep -q " $t "; then
    say "GAP: $t $res: $(grep -a -o "^[a-z_]*\.[A-Za-z_.]*: [A-Z][a-z]*" /pyout/$t.out | head -3 | tr '\n' ' ')"
  else
    fail=$((fail+1)); say "PYCHECK FAIL $t (exit $r) $res"; grep -a -E "^(FAIL|ERROR):|Error:" /pyout/$t.out | head -6 | while read -r l; do say "PYOUT $l"; done
  fi
done

# pip from PyPI
pip3 install --root-user-action=ignore --no-cache-dir six > /tmp/pip.out 2>&1; r=$?
[ $r = 0 ] || show /tmp/pip.out 12
check "pip installs a package from PyPI"  '[ $r = 0 ] && python3 -c "import six; print(six.__version__)"'
check "pip lists it"                      'pip3 list 2>/dev/null | grep -q "^six "'
say "PYCHECK SCORE pass=$pass fail=$fail"
say PYCHECK_DONE
