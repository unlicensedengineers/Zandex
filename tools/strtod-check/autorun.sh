# mlibc's float parsing checked in the OS (tools/run-strtod-check.sh): login
# runs this as /autorun.sh once the desktop is up.
exec > /autorun.log 2>&1
export PATH=/usr/bin:/bin HOME=/root LANG=en_US.UTF-8
echo STRTOD_BEGIN > /dev/console
/strtod-check > /tmp/strtod.out 2>&1; echo "STRTOD exit $?" >> /tmp/strtod.out
cat /tmp/strtod.out
cat /tmp/strtod.out > /dev/console
echo STRTOD_DONE > /dev/console
