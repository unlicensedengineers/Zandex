# POSIX timers checked in the OS (tools/run-timer-check.sh): login runs this
# as /autorun.sh once the desktop is up.
exec > /autorun.log 2>&1
export PATH=/usr/bin:/bin HOME=/root LANG=en_US.UTF-8
echo TIMER_BEGIN > /dev/console
/timer-check 2>&1 | tee /tmp/timer.out > /dev/console; echo "TIMER exit ${PIPESTATUS[0]}" >> /tmp/timer.out
# coreutils' timeout makes a POSIX timer (it aborted without them).
start=$(date +%s)
timeout 1 sleep 5; rc=$?
took=$(( $(date +%s) - start ))
if [ "$rc" = 124 ] && [ "$took" -le 3 ]; then echo "TIMER ok timeout ends a program (rc $rc, $took s)"; else echo "TIMER FAIL timeout ends a program (rc $rc, $took s)"; fi >> /tmp/timer.out
timeout 5 true; rc=$?
if [ "$rc" = 0 ]; then echo "TIMER ok timeout passes on the status"; else echo "TIMER FAIL timeout passes on the status (rc $rc)"; fi >> /tmp/timer.out
cat /tmp/timer.out
grep -a "timeout\|TIMER exit" /tmp/timer.out > /dev/console
echo TIMER_DONE > /dev/console
