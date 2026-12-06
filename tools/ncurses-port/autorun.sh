# ncurses and readline checked inside InstantOS (tools/run-ncurses-check.sh):
# login runs this as /autorun.sh once the desktop is up. Programs run on a
# pseudo-terminal (/nctest/ptyrun) with keys typed at them. Without
# /usr/bin/tput on the disk the items come from the Store first (FROM_STORE);
# with /nctest/with-gcc gcc comes from there too and compiles the demos here.
exec > /autorun.log 2>&1
say() { echo "$*"; echo "$*" > /dev/console; }
export PATH=/usr/bin:/bin HOME=/root USER=root LANG=en_US.UTF-8
pass=0; fail=0
check() { if eval "$2"; then pass=$((pass+1)); say "NCCHECK ok $1"; else fail=$((fail+1)); say "NCCHECK FAIL $1"; fi; }
show() { cat -v "$1" | tail -n "${2:-8}" | cut -c1-300 | while read -r line; do say "NCOUT $line"; done; }
has() { grep -a -q -F -- "$2" "$1"; }
allkeys() { for k in UP DOWN LEFT RIGHT F2 PGUP PGDN HOME END DELETE BACKSPACE; do has "$1" "key=$k" || return 1; done; }
E=$(printf '\033')
say NCCHECK_BEGIN
if [ ! -x /usr/bin/tput ]; then
  for n in 1 2 3 4 5 6 7 8 9 10; do store refresh > /tmp/refresh.out 2>&1 && break; sleep 2; done
  store install readline lua --progress > /tmp/install.out 2>&1; cat /tmp/install.out
  check "readline brings ncurses from the Store" 'grep -q "^@installed ncurses" /tmp/install.out && grep -q "^@installed readline" /tmp/install.out && grep -q "^@installed lua 5.4.8-" /tmp/install.out'
fi
mkdir -p /work; cd /work

# The commands and the database.
check "tput reads the database"        '[ "$(tput -T xterm-256color colors)" = 256 ] && [ "$(tput -T xterm-256color cup 3 4 | cat -v)" = "^[[4;5H" ] && [ "$(tput -T vt100 cols)" = 80 ]'
check "clear"                          'clear -T xterm | cat -v | grep -q "\^\[\[H\^\[\[2J"'
check "infocmp"                        'infocmp xterm-256color > /tmp/ic.out 2>&1 && grep -q "smcup=.E\[?1049h" /tmp/ic.out && infocmp linux | grep -q "colors#8"'
tic -o /tmp/ti /nctest/myterm.ti > /tmp/tic.out 2>&1; r=$?
c=$(TERMINFO=/tmp/ti tput -T myterm cols 2> /tmp/tput.err); TERMINFO=/tmp/ti infocmp myterm > /tmp/ic2.out 2> /tmp/ic2.err
[ $r = 0 ] && [ "$c" = 132 ] || say "NCOUT tic: exit $r cols=$c $(cat /tmp/tic.out /tmp/tput.err /tmp/ic2.err | head -c 300)"
check "tic compiles an entry"          '[ $r = 0 ] && [ "$c" = 132 ] && grep -q "lines#43" /tmp/ic2.out'
check "toe lists the database"         'toe -a 2>/dev/null | grep -q "^xterm-256color" && [ "$(toe -a 2>/dev/null | wc -l)" -ge 30 ]'
check "an unknown terminal is refused" '! tput -T nosuchterm cols 2>/dev/null'

# A curses program at a 30x100 terminal.
export TERM=xterm-256color
/nctest/ptyrun -s 30x100 /tmp/demo.out /nctest/demo.keys /nctest/nc-demo 2> /tmp/demo.err; r=$?
[ $r = 0 ] || { say "NCOUT nc-demo: exit $r $(cat /tmp/demo.err)"; show /tmp/demo.out; }
check "a curses program runs to its end" '[ $r = 0 ] && has /tmp/demo.out "DEMO_DONE rows=20 cols=90 colours=256 keys=15 resized=1"'
check "it took the terminal's size"    'has /tmp/demo.out "nc-demo  30x100  colours 256"'
check "alternate screen, keypad mode, cursor" 'has /tmp/demo.out "$E[?1049h" && has /tmp/demo.out "$E[?1049l" && has /tmp/demo.out "$E[?1h" && has /tmp/demo.out "$E[?25l"'
check "attributes and colours"         'grep -a -q "$E\[[0-9;]*7m" /tmp/demo.out && grep -a -q "$E\[[0-9;]*1m" /tmp/demo.out && has /tmp/demo.out "$E[37m$E[44m colour4" && has /tmp/demo.out "$E[104m"'
check "keys by name"                   'allkeys /tmp/demo.out'
check "scrolling, insert and delete line" 'has /tmp/demo.out "scrolled line 12" && has /tmp/demo.out "inserted"'
check "SIGWINCH redraws at the new size" 'has /tmp/demo.out "nc-demo  20x90"'
check "Latin-1 text goes out as UTF-8" 'has /tmp/demo.out "caf$(printf "\303\251")" && has /tmp/demo.out "$(printf "\302\267")"'
check "characters beyond Latin-1 too"    'has /tmp/demo.out "$(printf "\342\234\223")" && has /tmp/demo.out "$(printf "\342\206\222")"'
TERM=vt100 /nctest/ptyrun /tmp/vt.out /nctest/quit.keys /nctest/nc-demo 2> /tmp/vt.err; r=$?
check "the same on a vt100"            '[ $r = 0 ] && has /tmp/vt.out "DEMO_DONE rows=24 cols=80" && ! has /tmp/vt.out "$E[?1049h"'
[ ! -d /usr/share/terminfo ] || mv /usr/share/terminfo /usr/share/terminfo.away
/nctest/ptyrun /tmp/fb.out /nctest/quit.keys /nctest/nc-demo 2> /tmp/fb.err; r=$?
[ ! -d /usr/share/terminfo.away ] || mv /usr/share/terminfo.away /usr/share/terminfo
check "xterm-256color is built in (no database)" '[ $r = 0 ] && has /tmp/fb.out "colours=256"'

# A readline prompt.
/nctest/ptyrun /tmp/rl.out /nctest/rl.keys /nctest/rl-demo 2> /tmp/rl.err; r=$?
[ $r = 0 ] || { say "NCOUT rl-demo: exit $r $(cat /tmp/rl.err)"; show /tmp/rl.out 12; }
check "readline edits, recalls, completes and searches" '[ $r = 0 ] && has /tmp/rl.out "RL_EOF history=7"'

# Lua's prompt.
if [ -x /usr/bin/lua ]; then
  /nctest/ptyrun /tmp/lua.out /nctest/lua.keys /usr/bin/lua 2> /tmp/lua.err; r=$?
  [ $r = 0 ] || { say "NCOUT lua: exit $r $(cat /tmp/lua.err)"; show /tmp/lua.out 12; }
  check "lua's prompt edits and has a history" '[ $r = 0 ] && [ "$(grep -a -o "1764" /tmp/lua.out | wc -l)" = 2 ]'
  check "lua still reads a pipe"       '[ "$(echo "print(6*7)" | lua -)" = 42 ] && [ "$(printf "x = 20\nprint(x + 1)\n" | lua -i 2>/dev/null | grep -c 21)" = 1 ]'
fi

# With gcc from the Store: the headers and libraries as a user gets them.
if [ -f /nctest/with-gcc ]; then
  [ -x /usr/bin/gcc ] || { store install gcc --progress > /tmp/gcc.out 2>&1; tail -3 /tmp/gcc.out; }
  gcc -O1 -Wall /nctest/nc-demo.c -o /work/nc-demo -lpanelw -lncursesw > /tmp/cc1.out 2>&1; r1=$?
  gcc -O1 -Wall /nctest/rl-demo.c -o /work/rl-demo -lreadline -lncurses > /tmp/cc2.out 2>&1; r2=$?
  [ $r1 = 0 ] || show /tmp/cc1.out; [ $r2 = 0 ] || show /tmp/cc2.out
  check "gcc compiles against the items" '[ $r1 = 0 ] && [ $r2 = 0 ]'
  /nctest/ptyrun -s 30x100 /tmp/demo2.out /nctest/demo.keys /work/nc-demo 2> /tmp/demo2.err; r=$?
  check "the curses program built here runs" '[ $r = 0 ] && has /tmp/demo2.out "DEMO_DONE rows=20 cols=90 colours=256 keys=15 resized=1"'
  /nctest/ptyrun /tmp/rl2.out /nctest/rl.keys /work/rl-demo 2> /tmp/rl2.err; r=$?
  check "the readline program built here runs" '[ $r = 0 ] && has /tmp/rl2.out "RL_EOF history=7"'
fi
say "NCCHECK SCORE pass=$pass fail=$fail"
say NCCHECK_DONE
