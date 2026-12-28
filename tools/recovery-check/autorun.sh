# Root's half of tools/recovery-check: crashes the desktop (SIGSEGV to
# graphics-compositor) each time a file /tmp/crash* appears, and after
# /tmp/crash-loop until login gives up. The desktop's user makes them.
compositor() {
  pid=
  for p in /proc/[0-9]*; do
    read -r name < "$p/comm" 2>/dev/null || continue
    case "$name" in graphics-compos*) pid=${p#/proc/};; esac
  done
}
crash() {
  echo "[recovery] crashing the desktop" > /dev/console
  kill -SEGV "$pid"
}
echo "[recovery] watching" > /dev/console
while :; do
  for f in /tmp/crash-[0-9]*; do
    [ -e "$f" ] || continue
    rm -f "$f"; compositor; crash
  done
  [ -e /tmp/crash-loop ] && break
  sleep 1
done
for i in 1 2 3 4 5 6 7 8; do
  compositor
  [ -n "$pid" ] || { sleep 3; compositor; }
  [ -n "$pid" ] || break
  crash; sleep 5
done
echo "[recovery] loop done after $i" > /dev/console
