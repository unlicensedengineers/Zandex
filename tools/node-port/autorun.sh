# Node.js checked inside InstantOS (tools/run-node-check.sh): login runs this
# as /autorun.sh once the desktop is up. It gets node (and with it libcxx)
# from the Store, runs tools/node-port/js and uses npm.
exec > /autorun.log 2>&1
say() { echo "$*"; echo "$*" > /dev/console; }
export PATH=/usr/bin:/bin HOME=/root USER=root
pass=0; fail=0
check() { if eval "$2"; then pass=$((pass+1)); say "NODECHECK ok $1"; else fail=$((fail+1)); say "NODECHECK FAIL $1"; fi; }
say NODECHECK_BEGIN
for n in 1 2 3 4 5 6 7 8 9 10; do store refresh > /tmp/refresh.out 2>&1 && break; sleep 2; done
cat /tmp/refresh.out
store install node --progress > /tmp/install.out 2>&1; grep -v "^@progress" /tmp/install.out
check "installed from the Store"        'grep -q "^@installed node" /tmp/install.out && grep -q "^@done" /tmp/install.out'
check "its C++ runtime came with it"    'grep -q "^@installed libcxx" /tmp/install.out && [ -f /usr/lib/libc++.so.1 ]'
cd /nodetest
check "version"                         '[ "$(node --version)" = v24.23.0 ]'
check "one-liner"                       '[ "$(node -p "6*7 + [1,2,3].map(x => x*x).join()")" = 421,4,9 ]'
for t in core proc net; do
  node $t.js > /tmp/$t.out 2>&1; cat /tmp/$t.out
  grep -v "^ok \|^   " /tmp/$t.out | while read -r line; do say "NODETEST $t: $line"; done
done
check "files, zlib, crypto, modules, Intl" 'grep -q "^CORE_OK" /tmp/core.out'
check "child processes, signals, worker threads" 'grep -q "^PROC_OK" /tmp/proc.out'
check "a shell as a child"              'grep -q "^ok a shell" /tmp/proc.out'
check "TCP, HTTP, fetch, UDP, unix sockets" 'grep -q "^NET_OK" /tmp/net.out'
check "stdin as the script"             '[ "$(echo "console.log(40 + 2)" | node)" = 42 ]'
check "a pipe from a command"           '[ "$(echo hello | node -e "process.stdin.on(\"data\", d => process.stdout.write(String(d).toUpperCase()))")" = HELLO ]'
check "exit code"                       'node -e "process.exit(7)"; [ $? = 7 ]'
check "an error goes to stderr"         'node -e "throw new Error(\"boom\")" 2>&1 >/dev/null | grep -q "Error: boom"'
check "npm runs"                        'npm --version | grep -q "^[0-9]*\.[0-9]*\.[0-9]*$"'
mkdir -p /root/proj && cd /root/proj
npm init -y > /tmp/init.out 2>&1
npm install --no-audit --no-fund is-number > /tmp/npm.out 2>&1; cat /tmp/npm.out
check "npm install from the registry"   'grep -q "^added 1 package" /tmp/npm.out && [ -f node_modules/is-number/package.json ]'
check "the package loads"               '[ "$(node -p "require(\"is-number\")(5)")" = true ]'
check "package.json lists it"           'grep -q "is-number" package.json'
echo '{"name":"proj","version":"1.0.0","scripts":{"hi":"echo from a script"},"dependencies":{"is-number":"*"}}' > package.json
check "npm run starts a script"         'npm run hi 2>/dev/null | grep -q "^from a script"'
check "npx runs a package"              '[ "$(npx --yes cowsay@1.6.0 moo 2>/dev/null | grep -c moo)" = 1 ]'
check "https to a real site"            '[ "$(node -e "fetch(\"https://example.com\").then(r => console.log(r.status))")" = 200 ]'
say "NODECHECK SCORE pass=$pass fail=$fail"
say NODECHECK_DONE
