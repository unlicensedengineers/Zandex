# The user half: u.sh SECONDS NAME makes /tmp/crash-NAME after SECONDS.
(sleep "$1"; : > /tmp/crash-"$2") &
