# YouTube with sound in Chromium from the Store, inside InstantOS on this PC's
# own connection (tools/chromium-port/run-youtube-win.sh; YouTube sends no
# video to hippo's datacenter address, whatever the browser). login runs this
# as /autorun.sh: it installs the chromium app from the real Store and starts
# it on the host's page (http://10.0.2.2:PORT/youtube.html), chrome's log on
# the console (the serial log), where youtube_check.py on the host follows it.
exec > /autorun.log 2>&1
say() { echo "$*"; echo "$*" > /dev/console; }
export PATH=/usr/bin:/bin HOME=/root USER=root LANG=en_US.UTF-8
say YTCHECK_BEGIN
for n in 1 2 3 4 5 6 7 8 9 10; do store refresh > /tmp/refresh.out 2>&1 && break; sleep 2; done
t0=$(date +%s)
store install chromium --progress > /tmp/install.out 2>&1; grep -v "^@progress" /tmp/install.out
say "YTCHECK install took $(( $(date +%s) - t0 )) s: $(grep -c '^@installed chromium' /tmp/install.out) installed"
url=$(cat /ytcheck/url)
say YTCHECK_GO
/Apps/Chromium/stuff/bin/chromium --autoplay-policy=no-user-gesture-required --enable-logging=stderr \
  --no-first-run "$url" > /dev/console 2>&1
say "YTCHECK chrome ended: $?"
