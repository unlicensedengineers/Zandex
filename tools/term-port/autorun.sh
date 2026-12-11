# The terminal essentials checked inside Zandex (tools/run-term-check.sh):
# login runs this as /autorun.sh once the desktop is up. nano, vim, less, tmux
# and the sqlite3 prompt run on a pseudo-terminal (/termtest/ptyrun) with keys
# typed at them; jq and the rest from the shell. Without /usr/bin/nano on the
# disk the items come from the Store first (FROM_STORE).
exec > /autorun.log 2>&1
say() { echo "$*"; echo "$*" > /dev/console; }
export PATH=/usr/bin:/bin HOME=/root USER=root LANG=en_US.UTF-8 TERM=xterm-256color
pass=0; fail=0
check() { if eval "$2"; then pass=$((pass+1)); say "TERMCHECK ok $1"; else fail=$((fail+1)); say "TERMCHECK FAIL $1"; fi; }
show() { cat -v "$1" | tail -n "${2:-8}" | cut -c1-300 | while read -r line; do say "TERMOUT $line"; done; }
has() { grep -a -q -F -- "$2" "$1"; }
pty() { # NAME KEYS PROGRAM ARGS...: runs it, shows the tail when it fails
  local n=$1 k=$2; shift 2
  /termtest/ptyrun -s 30x100 /tmp/$n.out /termtest/$k "$@" 2> /tmp/$n.err; local r=$?
  [ $r = 0 ] || { say "TERMOUT $n: exit $r $(cat /tmp/$n.err)"; show /tmp/$n.out 10; }
  return $r
}
E=$(printf '\033')
say TERMCHECK_BEGIN
if [ ! -x /usr/bin/nano ]; then
  for n in 1 2 3 4 5 6 7 8 9 10; do store refresh > /tmp/refresh.out 2>&1 && break; sleep 2; done
  store install nano less vim tmux jq sqlite --progress > /tmp/install.out 2>&1; tail -20 /tmp/install.out
  check "the Store installs all six" 'for i in nano less vim tmux jq sqlite; do grep -q "^@installed $i " /tmp/install.out || exit 1; done'
fi
mkdir -p /work; cd /work

# nano: type, save, quit; then the colours of a C file
pty nano nano.keys nano /work/n.txt; r=$?
check "nano writes what was typed"       '[ $r = 0 ] && [ "$(head -1 /work/n.txt)" = "Hello from Zandex" ] && [ "$(sed -n 2p /work/n.txt)" = "second line" ]'
printf 'int main(void) { return 0; }\n' > /work/c.c
pty nanoc quit-nano.keys nano /work/c.c; r=$?
check "nano colours C (its nanorc files)" '[ $r = 0 ] && grep -a -q "$E\[[0-9;]*3[0-9]m\|$E\[38;5;[0-9]*m" /tmp/nanoc.out'

# vim: insert, :help (the runtime files), :wq; then ex mode from a script
pty vim vim.keys vim /work/v.txt; r=$?
check "vim writes what was typed"        '[ $r = 0 ] && [ "$(cat /work/v.txt)" = "hello vim" ]'
check "vim finds its help"               'has /tmp/vim.out "main help file"'
printf 'apple\nbanana\n' > /work/e.txt
vim -es -c '%s/a/o/g' -c 'wq' /work/e.txt; r=$?
check "vim -es edits from a script"      '[ $r = 0 ] && [ "$(cat /work/e.txt | tr "\n" " ")" = "opple bonono " ]'
check "vi is vim, xxd is there"          'vi --version | head -1 | grep -q "VIM - Vi IMproved 9" && [ "$(printf AB | xxd -p)" = 4142 ]'

# less: paging, search, end, quit
for i in $(seq 1 500); do echo "line $i"; done > /work/l.txt
pty less less.keys less /work/l.txt; r=$?
check "less pages, searches and quits"   '[ $r = 0 ] && has /tmp/less.out "line 300"'
check "less passes a pipe through"       '[ "$(echo piped | less)" = piped ]'

# tmux: a server with a detached session driven by commands, then attached
tmux new-session -d -s t -x 80 -y 24 > /tmp/tmux1.out 2>&1; r=$?
tmux send-keys -t t 'echo hi-$((6*7))' Enter; sleep 1
tmux capture-pane -p -t t > /tmp/cap.out 2>&1
check "tmux runs a detached session"     '[ $r = 0 ] && tmux ls 2>/dev/null | grep -q "^t:"'
check "send-keys and capture-pane"       'grep -q "^hi-42" /tmp/cap.out' || show /tmp/cap.out
tmux kill-server 2>/dev/null; sleep 1
pty tmux tmux.keys tmux; r=$?
check "tmux attaches, runs a shell, detaches" '[ $r = 0 ] && has /tmp/tmux.out "tmux-42" && has /tmp/tmux.out "detached"'
tmux kill-server 2>/dev/null

# jq
check "jq computes"                      '[ "$(echo "{\"a\":[1,2,3]}" | jq ".a | add")" = 6 ]'
check "jq regular expressions"           '[ "$(jq -n "\"Zandex 1.0\" | test(\"^Z[a-z]+ [0-9.]+$\")")" = true ]'
check "jq -r and maps"                   '[ "$(echo "[{\"n\":\"a\"},{\"n\":\"b\"}]" | jq -r "map(.n) | join(\",\")")" = "a,b" ]'

# sqlite3
sqlite3 /work/db.sqlite "create table p(name, n); insert into p values ('x', 20), ('y', 22);" ; r=$?
check "sqlite3 makes a database file"    '[ $r = 0 ] && [ "$(sqlite3 /work/db.sqlite "select sum(n) from p")" = 42 ]'
cat > /work/fts.sql <<'SQL'
create virtual table f using fts5(t);
insert into f values ('the quick fox'), ('a slow dog');
select count(*) from f where f match 'quick';
select json_extract('{"a":7}', '$.a');
SQL
check "full-text search and JSON"        '[ "$(sqlite3 :memory: < /work/fts.sql | tr "\n" " ")" = "1 7 " ]'
pty sqlite sqlite.keys sqlite3; r=$?
check "the sqlite3 prompt edits and recalls" '[ $r = 0 ] && [ "$(grep -a -o "42" /tmp/sqlite.out | wc -l)" -ge 2 ]'

say "TERMCHECK SCORE pass=$pass fail=$fail"
say TERMCHECK_DONE
