# Ninja checked inside InstantOS (tools/run-ninja-check.sh): login runs this as
# /autorun.sh once the desktop is up. With no /usr/bin/ninja on the disk it
# first gets Ninja from the Store (FROM_STORE runs); with /ninjatest/with-gcc
# it also gets gcc there and builds a C project with header dependencies.
exec > /autorun.log 2>&1
say() { echo "$*"; echo "$*" > /dev/console; }
export PATH=/usr/bin:/bin HOME=/root USER=root
pass=0; fail=0
check() { if eval "$2"; then pass=$((pass+1)); say "NINJACHECK ok $1"; else fail=$((fail+1)); say "NINJACHECK FAIL $1"; fi; }
show() { tail -n "${2:-12}" "$1" | while read -r line; do say "NINJAOUT $line"; done; }
say NINJACHECK_BEGIN
if [ ! -x /usr/bin/ninja ]; then
  for n in 1 2 3 4 5 6 7 8 9 10; do store refresh > /tmp/refresh.out 2>&1 && break; sleep 2; done
  cat /tmp/refresh.out
  store install ninja --progress > /tmp/install.out 2>&1; cat /tmp/install.out
  check "installed from the Store"     'grep -q "^@installed ninja" /tmp/install.out && grep -q "^@done" /tmp/install.out'
fi
check "version"                        '[ "$(ninja --version)" = 1.13.1 ]'

# Ninja's own unit tests (GoogleTest), when the disk has them. Known to fail:
# five that compare an error text with glibc's ("No such file or directory";
# mlibc's ends in " (ENOENT)"), and the FIFO jobserver client while a FIFO
# opened O_RDWR cannot be written (the GAP line below).
known="BuildTest.DyndepMissingAndNoRule GraphTest.DyndepLoadMissingFile GraphTest.DyndepFileMissing ParserTest.MissingInput ParserTest.MissingSubNinja Jobserver.PosixFifoClient"
if [ -x /ninjatest/ninja_test ]; then
  mkdir -p /work/unit; cd /work/unit
  /ninjatest/ninja_test > /tmp/unit.out 2>&1; unit=$?
  grep -a "^\[  PASSED  \]" /tmp/unit.out | while read -r line; do say "NINJAUNIT $line"; done
  [ -s /tmp/unit.out ] || say "NINJAUNIT no output, exit $unit"
  grep -a "^\[  FAILED  \] [A-Za-z0-9_.]* (" /tmp/unit.out | sed "s/^\[  FAILED  \] //; s/ (.*//" > /tmp/unit.failed
  new=0
  while read -r t; do
    case " $known " in
      *" $t "*) say "NINJAUNIT known: $t" ;;
      *) new=$((new+1))
         sed -n "/^\[ RUN      \] $t\$/,/^\[  FAILED  \] $t /p" /tmp/unit.out | head -14 | while read -r line; do say "NINJAUNIT : $line"; done ;;
    esac
  done < /tmp/unit.failed
  passed=$(grep -a "^\[  PASSED  \]" /tmp/unit.out | sed "s/[^0-9]//g")
  check "its own unit tests (400 or more, none new failing)" '[ "${passed:-0}" -ge 400 ] && [ $new = 0 ] && grep -a -q "test suites ran" /tmp/unit.out'
fi
if mkfifo /tmp/fifo.probe 2>/dev/null && exec 3<>/tmp/fifo.probe; then
  if echo x >&3 2>/tmp/fifo.err; then say "NINJAOUT a FIFO opened O_RDWR takes writes"
  else say "GAP: a FIFO opened O_RDWR cannot be written ($(head -n 1 /tmp/fifo.err)): ninja under make's --jobserver-style=fifo gets no slots"; fi
  exec 3>&-
else say "GAP: no FIFO could be made or opened O_RDWR"; fi

# A project of shell commands: 40 copies, a join, a generated file, a pool.
mkdir -p /work; cp -r /ninjatest/proj /work/proj; cd /work/proj
i=1; while [ $i -le 40 ]; do echo "part $i" > in$i.txt; i=$((i+1)); done
ninja > /tmp/n1.out 2>&1; r=$?; cat /tmp/n1.out
[ $r = 0 ] || show /tmp/n1.out
check "a first build runs everything"  '[ $r = 0 ] && [ "$(wc -l < out/all.txt)" = 40 ] && grep -q "^part 40$" out/all.txt && [ "$(cat out/count.txt)" = 40 ]'
check "the pool ran one at a time"     '[ "$(cat out/serial.log | tr "\n" " ")" = "begin end begin end begin end " ]'
check "a response file reaches the command" '[ "$(cat out/rsp.txt)" = "alpha beta gamma" ]'
ninja > /tmp/n2.out 2>&1
check "nothing to do the second time"  'grep -q "no work to do" /tmp/n2.out'
sleep 1; echo "part 7 changed" > in7.txt
ninja -v > /tmp/n3.out 2>&1; cat /tmp/n3.out
check "one input changed, its chain reruns" '[ "$(grep -c "^\[" /tmp/n3.out)" = 3 ] && grep -q "part 7 changed" out/all.txt'
sleep 1; touch in9.txt
ninja -d explain -n > /tmp/n4.out 2>&1
check "a dry run explains and changes nothing" 'grep -q "in9.txt" /tmp/n4.out && ninja -n | grep -q "^\[" && [ out/in9.o -ot in9.txt ]'
ninja > /dev/null 2>&1
check "restat stops the chain"         'sleep 1; touch same.in; ninja -v > /tmp/n5.out 2>&1; [ "$(grep -c "^\[" /tmp/n5.out)" = 1 ]'
check "-t targets and -t commands"     'ninja -t targets all | grep -q "^out/all.txt: join" && ninja -t commands out/in3.o | grep -q "cp in3.txt out/in3.o"'
check "-t query and -t graph"          'ninja -t query out/all.txt | grep -q "out/in1.o" && ninja -t graph out/count.txt | grep -q "^digraph ninja"'
check "-t compdb is JSON"              'ninja -t compdb copy | grep -q "\"command\": \"cp in1.txt out/in1.o\""'
check "a missing input is reported"    'ninja nothere 2>&1 | grep -q "unknown target"'
check "-t clean removes the outputs"   'ninja -t clean > /tmp/clean.out 2>&1; grep -q "Cleaning" /tmp/clean.out && [ ! -e out/all.txt ] && [ ! -e out/in1.o ]'
check "-C and a default target"        'cd /; ninja -C /work/proj out/count.txt > /tmp/n6.out 2>&1; cd /work/proj; [ "$(cat out/count.txt)" = 40 ]'

# Failures: the status, the output of the command that failed, -k.
cd /work; cp -r /ninjatest/fail /work/fail; cd /work/fail
ninja > /tmp/f1.out 2>&1; r=$?
[ $r = 3 ] || { say "NINJAOUT failing build: exit $r"; show /tmp/f1.out; }
check "a failing command fails the build with its status" '[ $r = 3 ] && grep -q "^FAILED: \[code=3\] bad" /tmp/f1.out && grep -q "this one breaks" /tmp/f1.out && grep -q "subcommand failed" /tmp/f1.out'
ninja -k 0 > /tmp/f2.out 2>&1
check "-k 0 builds what it still can"  '[ -f good1 ] && [ -f good2 ] && [ -f good3 ] && [ ! -f bad ] && [ ! -f after ]'
check "a syntax error names the line"  'echo "rule x" > /tmp/bad.ninja; ninja -f /tmp/bad.ninja 2>&1 | grep -q "bad.ninja:2: expected .command =. line"'

# Running at once: eight 2-second commands on four jobs take about 4 s, on one job 16.
cd /work; cp -r /ninjatest/par /work/par; cd /work/par
t0=$(date +%s); ninja -j 4 > /tmp/p1.out 2>&1; r=$?; t1=$(date +%s)
say "NINJAOUT -j 4: $((t1 - t0)) s"
check "-j 4 runs four at once"         '[ $r = 0 ] && [ $((t1 - t0)) -ge 4 ] && [ $((t1 - t0)) -le 10 ]'
ninja -t clean > /dev/null; t0=$(date +%s); ninja -j 1 s1 s2 > /dev/null 2>&1; t1=$(date +%s)
check "-j 1 runs one at a time"        '[ $((t1 - t0)) -ge 4 ]'
check "many short commands"            'cd /work; cp -r /ninjatest/many /work/many; cd /work/many; ninja > /tmp/m.out 2>&1 && [ "$(ls out | wc -l)" = 300 ] && ninja | grep -q "no work to do"'

# A C project with gcc from the Store: depfiles, deps = gcc, a header edit.
if [ -f /ninjatest/with-gcc ]; then
  [ -x /usr/bin/gcc ] || { store install gcc --progress > /tmp/gcc.out 2>&1; tail -3 /tmp/gcc.out; }
  check "gcc is there"                 '[ -x /usr/bin/gcc ]'
  cd /work; cp -r /ninjatest/cproj /work/cproj; cd /work/cproj
  ninja > /tmp/c1.out 2>&1; r=$?; [ $r = 0 ] || show /tmp/c1.out 30
  check "a C project builds and runs"  '[ $r = 0 ] && [ "$(./build/app)" = "shapes: 3 total area: 47" ]'
  check "nothing to do after it"       'ninja | grep -q "no work to do"'
  check "the deps log knows the headers" 'ninja -t deps build/square.o | grep -q "shape.h"'
  sleep 1; touch square.h
  ninja -v > /tmp/c2.out 2>&1
  check "a header edit recompiles its users only" '[ "$(grep -c " -c " /tmp/c2.out)" = 2 ] && grep -q "square.c" /tmp/c2.out && grep -q "main.c" /tmp/c2.out && ! grep -q "circle.c" /tmp/c2.out'
  sleep 1; sed -i "s/total area/sum of areas/" main.c
  check "a source edit relinks"        'ninja > /dev/null 2>&1 && [ "$(./build/app)" = "shapes: 3 sum of areas: 47" ]'
fi
say "NINJACHECK SCORE pass=$pass fail=$fail"
say NINJACHECK_DONE
