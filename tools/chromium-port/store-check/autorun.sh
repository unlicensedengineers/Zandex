# Chromium from the Store, checked inside InstantOS
# (tools/run-chromium-check.sh): login runs this as /autorun.sh once the
# desktop is up. It installs the chromium app from the real Store, starts it
# as the start menu would (the bundle's chromium.app) on a local page, then
# asks the running browser for a real site in a new window. The host takes a
# screendump at each CRCHECK_SHOT line.
exec > /autorun.log 2>&1
say() { echo "$*"; echo "$*" > /dev/console; }
export PATH=/usr/bin:/bin HOME=/root USER=root LANG=en_US.UTF-8
pass=0; fail=0
check() { if eval "$2"; then pass=$((pass+1)); say "CRCHECK ok $1"; else fail=$((fail+1)); say "CRCHECK FAIL $1"; fi; }
windows() {   # windows N SECONDS: the compositor has made N windows (a new
  # window's title is "Untitled" until its page has one, so they are counted)
  local i=0
  while [ $i -lt "$2" ]; do [ "$(dmesg | grep -c "window id=.*Chromium")" -ge "$1" ] && return 0; sleep 1; i=$((i+1)); done
  return 1
}
say CRCHECK_BEGIN
for n in 1 2 3 4 5 6 7 8 9 10; do store refresh > /tmp/refresh.out 2>&1 && break; sleep 2; done
cat /tmp/refresh.out
store info chromium > /tmp/info.out 2>&1; cat /tmp/info.out
check "the catalog has it"              'grep -q "Chromium" /tmp/info.out'
t0=$(date +%s)
store install chromium --progress > /tmp/install.out 2>&1; grep -v "^@progress" /tmp/install.out
say "CRCHECK install took $(( $(date +%s) - t0 )) s"
check "installed from the Store"        'grep -q "^@installed chromium" /tmp/install.out && grep -q "^@done" /tmp/install.out'
check "the bundle is in /Apps"          '[ -x /Apps/Chromium/chromium.app ] && [ -x /Apps/Chromium/stuff/bin/chrome ] && [ -f /Apps/Chromium/app.json ]'
check "store list --installed has it"   'store list --installed 2>/dev/null | grep -q chromium'

t0=$(date +%s)
/Apps/Chromium/chromium.app file:///crcheck/page.html > /tmp/chrome.out 2>&1 &
browser=$!
check "a browser window"                'windows 1 420'
say "CRCHECK first window after $(( $(date +%s) - t0 )) s"
sleep 60
say CRCHECK_SHOT page
sleep 10
check "the profile is in the home folder" '[ -d /root/.config/chromium/Default ]'

/Apps/Chromium/chromium.app --new-window https://example.com > /tmp/chrome2.out 2>&1
rc=$?; cat /tmp/chrome2.out
check "the running browser takes a second start" '[ $rc = 0 ] && windows 2 240'
sleep 90
say CRCHECK_SHOT site
sleep 10
check "the browser is still running"    'kill -0 $browser 2>/dev/null'
cat /tmp/chrome.out | grep -v "^\[.*:INFO:" | head -40
say "CRCHECK SCORE pass=$pass fail=$fail"
say CRCHECK_DONE
