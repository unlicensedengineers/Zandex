# root's half of tools/tz-check: the time zone as programs see it. Runs on both
# boots; the second finds the zone the first one left.
PATH=/bin:/usr/bin
say() { echo "[tzcheck] $*" > /dev/console; }
pass=0 fail=0
is() { # NAME WANT GOT
  if [ "$2" = "$3" ]; then pass=$((pass + 1)); say "PASS $1: $3"
  else fail=$((fail + 1)); say "FAIL $1: wanted '$2', got '$3'"; fi
}
winter=1768478400 summer=1784116800   # 2026-01-15 and 2026-07-15, 12:00 UTC
if [ ! -e /second ]; then
  : > /second
  cp /autorun.old /autorun.sh   # login runs it once
  is "UTC at first" "12:00 UTC" "$(date -d @$summer '+%H:%M %Z')"
  is "the link" /System/Assets/zoneinfo/UTC "$(readlink /etc/localtime)"
  printf -v before '%(%H:%M)T' $summer
  setting set time.zone Europe/Amsterdam
  sleep 2
  printf -v after '%(%H:%M %Z)T' $summer
  is "a running program follows" "12:00 -> 14:00 CEST" "$before -> $after"
  is "winter" "13:00 CET +0100" "$(date -d @$winter '+%H:%M %Z %z')"
  is "the link changed" /System/Assets/zoneinfo/Europe/Amsterdam "$(readlink /etc/localtime)"
  is "its real path" yes "$(readlink -f /etc/localtime | grep -q '/zoneinfo/Europe/Amsterdam$' && echo yes)"
  is "/etc/timezone" Europe/Amsterdam "$(cat /etc/timezone)"
  is "local time read" $summer "$(date -d '2026-07-15 14:00' +%s)"
  is "day of the year" "196 74" "$(date -d @$summer +%j) $(date -u -d '2026-03-15' +%j | sed 's/^0*//')"
  is "zoneinfo by its Unix name" yes "$([ -s /usr/share/zoneinfo/Asia/Tokyo ] && echo yes)"
  is "TZ wins" "08:00 EDT" "$(TZ=America/New_York date -d @$summer '+%H:%M %Z')"
  is "a POSIX TZ" "21:00 JST" "$(TZ=JST-9 date -d @$summer '+%H:%M %Z')"
  is "an unknown TZ" "12:00" "$(TZ=No/Such date -d @$summer '+%H:%M')"
  now=$(date +%s); date -s "@$((now - 100))" > /dev/null; later=$(date +%s)
  is "date -s @N" yes "$([ $((later - now + 100)) -ge 0 ] && [ $((later - now + 100)) -le 3 ] && echo yes || echo "off by $((later - now + 100)) s")"
  date -s '2026-07-15 14:00:00' > /dev/null; later=$(date +%s)
  is "date -s local time" yes "$([ $((later - summer)) -ge 0 ] && [ $((later - summer)) -le 3 ] && echo yes || echo "off by $((later - summer)) s")"
  setting set time.zone ../../config/settings.conf; sleep 1
  is "a bad name is UTC" /System/Assets/zoneinfo/UTC "$(readlink /etc/localtime)"
  setting set time.zone America/New_York
  sleep 2   # written to the disk half a second after the change
  say "SCORE first pass=$pass fail=$fail"
else
  is "kept over a restart" /System/Assets/zoneinfo/America/New_York "$(readlink /etc/localtime)"
  is "and used" "08:00 EDT" "$(date -d @$summer '+%H:%M %Z')"
  say "SCORE second pass=$pass fail=$fail"
fi
sync; reboot
