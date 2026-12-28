# Started by login (root): chrome from the disk with its DevTools port passed
# on to the host, then the host's commands (probe.py serves them), one at a
# time, each answered with its output.
export PATH=/usr/bin:/bin HOME=/root USER=root LANG=en_US.UTF-8
/probe/relay 9223 9222 &
(
  last=
  while :; do
    if curl -s -m 5 http://10.0.2.2:PROBE_PORT/cmd -o /tmp/cmd && [ -s /tmp/cmd ]; then
      id=$(head -n 1 /tmp/cmd)
      if [ "$id" != "$last" ]; then
        last=$id
        sh /tmp/cmd > /tmp/cmd.out 2>&1
        curl -s -m 5 --data-binary @/tmp/cmd.out "http://10.0.2.2:PROBE_PORT/done"
      fi
    fi
    sleep 1
  done
) &
echo "[probe] starting chromium" > /dev/console
/Apps/Chromium/stuff/bin/chromium --autoplay-policy=no-user-gesture-required --enable-logging=stderr \
  --remote-debugging-port=9222 '--remote-allow-origins=*' --user-data-dir=/tmp/profile $PROBE_FLAGS about:blank > /dev/console 2>&1
echo "[probe] chrome ended: $?" > /dev/console
