# Insty checked inside Zandex (tools/run-insty-check.sh): login runs this as
# /autorun.sh once the desktop is up. With no /usr/bin/insty on the disk it
# first gets Insty from the Store (FROM_STORE runs). Then: a program using
# std::io/fs/os, Insty's own test corpus (/instytest/corpus: every case at -O0
# and -O2, the generated programs at -O2; each main returns 42, or must fail
# with the code its `// expect-error:` names), and a cloud project.
exec > /autorun.log 2>&1
say() { echo "$*"; echo "$*" > /dev/console; }
export PATH=/usr/bin:/bin HOME=/root USER=root TMPDIR=/tmp
pass=0; fail=0
check() { if eval "$2"; then pass=$((pass+1)); say "INSTYCHECK ok $1"; else fail=$((fail+1)); say "INSTYCHECK FAIL $1"; fi; }
show() { tail -n "${2:-12}" "$1" | while read -r line; do say "INSTYOUT $line"; done; }
say INSTYCHECK_BEGIN
if [ ! -x /usr/bin/insty ]; then
  for n in 1 2 3 4 5 6 7 8 9 10; do store refresh > /tmp/refresh.out 2>&1 && break; sleep 2; done
  store install insty --progress > /tmp/install.out 2>&1; cat /tmp/install.out
  check "installed from the Store" 'grep -q "^@installed insty" /tmp/install.out && grep -q "^@done" /tmp/install.out'
fi
insty --help > /tmp/help.out 2>&1; head -3 /tmp/help.out
check "insty starts" 'grep -qi usage /tmp/help.out'

# A program on std::io, fs and os, built with the defaults (Zandex's target).
mkdir -p /work/hello; cd /work/hello; cp /instytest/hello.ins .
insty hello.ins -o hello > /tmp/hello-build.out 2>&1; r=$?
[ $r = 0 ] || show /tmp/hello-build.out
./hello one two > /tmp/hello.out 2>&1; hr=$?; cat /tmp/hello.out
check "hello builds by default for Zandex and runs" '[ $r = 0 ] && [ $hr = 42 ] && grep -q "^hello from Insty$" /tmp/hello.out'
check "std::fs writes and reads back" 'grep -q "^read back: written$" /tmp/hello.out && [ "$(cat /tmp/insty-out.txt)" = written ]'
check "std::os args, cwd, env, exe" 'grep -q "^args: 3$" /tmp/hello.out && grep -q "^cwd: /work/hello$" /tmp/hello.out && grep -q "^HOME=/root$" /tmp/hello.out && grep -q "^exe: .*hello$" /tmp/hello.out'

# Float bits as Zandex computes them (Linux gives mul = want, div = third).
cp /instytest/probe.ins /work/hello/; insty /work/hello/probe.ins -o /work/hello/probe > /tmp/probe.build 2>&1
/work/hello/probe > /tmp/probe.out 2>&1; show /tmp/probe.out 8

# The corpus.
# Directives as tests/corpus/run.py reads them (the hand-written cases have CRLF).
directive() { head -n 30 "$1" | tr -d '\r' | sed -n "s|^[[:space:]]*//[[:space:]]*$2:[[:space:]]*||p" | head -n 1 | sed 's/[[:space:]]*$//'; }
cpass=0; cfail=0; cskip=0
mkdir -p /work/corpus; cd /work/corpus
run_case() { # FILE OPT
  local f="$1" o="$2" exe=/work/corpus/case.out want err flags targets st
  head -n 30 "$f" | tr -d '\r' | grep -q '^[[:space:]]*//[[:space:]]*helper-module' && return
  targets="$(directive "$f" targets)"
  if [ -n "$targets" ]; then case " $targets " in *" linux "*|*" instantos "*) ;; *) cskip=$((cskip+1)); return ;; esac; fi
  opts="$(directive "$f" opts)"
  if [ -n "$opts" ]; then case " $opts " in *" $o "*) ;; *) return ;; esac; fi
  want="$(directive "$f" expect)"; err="$(directive "$f" expect-error)"; flags="$(directive "$f" flags)"
  rm -f "$exe"
  insty -"$o" $flags -o "$exe" "$f" > /tmp/case.log 2>&1; st=$?
  if [ -n "$err" ]; then
    if [ $st != 0 ] && grep -q "$err" /tmp/case.log; then cpass=$((cpass+1)); else cfail=$((cfail+1)); say "INSTYCASE FAIL $f -$o: expected $err"; fi
    return
  fi
  if [ $st != 0 ]; then cfail=$((cfail+1)); say "INSTYCASE FAIL $f -$o: does not compile"; show /tmp/case.log 6; return; fi
  # No per-program time limit: coreutils' timeout needs timer_create, which
  # mlibc lacks here; a hang ends the whole check at its own timeout.
  (cd "$(dirname "$f")" && "$exe" > /tmp/case.run 2>&1); st=$?
  if [ "$st" = "${want:-42}" ]; then cpass=$((cpass+1)); else cfail=$((cfail+1)); say "INSTYCASE FAIL $f -$o: exit $st, expected ${want:-42}"; show /tmp/case.run 4; fi
}
for f in /instytest/corpus/cases/*.ins /instytest/corpus/cases/modules/*.ins; do
  [ -f "$f" ] || continue; run_case "$f" O0; run_case "$f" O2
done
for f in /instytest/corpus/generated/*/*.ins; do run_case "$f" O2; done
say "INSTYCORPUS pass=$cpass fail=$cfail skipped=$cskip"
check "the corpus passes ($cpass runs)" '[ $cfail = 0 ] && [ $cpass -gt 900 ]'

# A cloud project: init, build, run, clean.
mkdir -p /work/proj; cd /work/proj
export CLOUD_NO_UPDATE_CHECK=1
cloud init demo --yes > /tmp/init.out 2>&1; r=$?; cat /tmp/init.out
[ $r = 0 ] || show /tmp/init.out
cd /work/proj/demo 2>/dev/null || cd /work/proj
check "cloud init makes a project" '[ $r = 0 ] && [ -f config.toml ] && [ -f src/main.ins ]'
cloud build > /tmp/cbuild.out 2>&1; r=$?; cat /tmp/cbuild.out
[ $r = 0 ] || show /tmp/cbuild.out
check "cloud build" '[ $r = 0 ]'
cloud run > /tmp/crun.out 2>&1; r=$?; cat /tmp/crun.out
check "cloud run" '[ $r = 0 ] && [ -s /tmp/crun.out ]'
cloud upgrade > /tmp/cup.out 2>&1
check "cloud upgrade points at the Store" 'grep -q "store update insty" /tmp/cup.out'
cloud clean > /tmp/cclean.out 2>&1; r=$?
check "cloud clean" '[ $r = 0 ] && [ -f config.toml ]'

say "INSTYCHECK SCORE pass=$pass fail=$fail"
say INSTYCHECK_DONE
sync
