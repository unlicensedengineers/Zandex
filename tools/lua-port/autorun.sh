# Lua checked inside InstantOS (tools/run-lua-check.sh): login runs this as
# /autorun.sh once the desktop is up. With no /usr/bin/lua on the disk it
# first gets Lua from the Store (FROM_STORE runs).
exec > /autorun.log 2>&1
say() { echo "$*"; echo "$*" > /dev/console; }
export PATH=/usr/bin:/bin HOME=/root USER=root
pass=0; fail=0
check() { if eval "$2"; then pass=$((pass+1)); say "LUACHECK ok $1"; else fail=$((fail+1)); say "LUACHECK FAIL $1"; fi; }
say LUACHECK_BEGIN
if [ ! -x /usr/bin/lua ]; then
  for n in 1 2 3 4 5 6 7 8 9 10; do store refresh > /tmp/refresh.out 2>&1 && break; sleep 2; done
  cat /tmp/refresh.out
  store install lua --progress > /tmp/install.out 2>&1; cat /tmp/install.out
  check "installed from the Store"   'grep -q "^@installed lua" /tmp/install.out && grep -q "^@done" /tmp/install.out'
  check "the Store lists it installed" 'store list --installed | grep -qi lua'
fi
cd /luatest
check "version"                'lua -v | grep -q "^Lua 5\.4\.8"'
check "one-liner"              '[ "$(lua -e "print(6*7, 2^53, 10//3, 7.0/2)")" = "$(printf "42\t9.007199254741e+15\t3\t3.5")" ]'
lua suite.lua > /tmp/suite.out 2>&1; cat /tmp/suite.out
grep -v "^ok " /tmp/suite.out | while read -r line; do say "LUASUITE $line"; done
check "the suite script"       'grep -q "^SUITE ok" /tmp/suite.out && ! grep -q "^not ok" /tmp/suite.out'
check "require from /usr/share/lua/5.4" 'grep -q "/usr/share/lua/5.4/?.lua" /tmp/suite.out'
echo 'print(#arg, arg[0], arg[2]); os.exit(tonumber(arg[1]))' > /tmp/args.lua
check "script arguments and exit code"  '[ "$(lua /tmp/args.lua 7 "two words" | tr "	" :)" = "2:/tmp/args.lua:two words" ] && { lua /tmp/args.lua 7 x >/dev/null; [ $? = 7 ]; }'
check "stdin as the script"    '[ "$(echo "print(#io.read(\"a\"))" > /tmp/s.lua; echo hello | lua /tmp/s.lua)" = 6 ]'
check "an error goes to stderr with a traceback" 'lua -e "error(\"boom\")" 2>&1 | grep -q "stack traceback"; lua -e "error(1)" 2>/dev/null; [ $? = 1 ]'
luac -o /tmp/fib.luac fib.lua
check "luac compiles, lua runs the bytecode" '[ "$(lua /tmp/fib.luac)" = 832040 ]'
check "luac -l lists"          'luac -l fib.lua | grep -q RETURN'
check "luac -p catches a syntax error" 'echo "x = = 1" > /tmp/bad.lua; ! luac -p /tmp/bad.lua 2>/dev/null'
check "a missing C module fails cleanly" 'lua -e "print(pcall(require, \"nothere\"))" | grep -q "^false"'
check "the prompt reads lines" '[ "$(printf "x = 20\nprint(x + 1)\n" | lua -i 2>/dev/null | grep -c 21)" = 1 ]'
check "headers and library are there" '[ -f /usr/include/lua.h ] && [ -f /usr/lib/liblua.a ] && [ -f /usr/lib/pkgconfig/lua.pc ]'
say "LUACHECK SCORE pass=$pass fail=$fail"
say LUACHECK_DONE
