#!/usr/bin/env bash
# Builds a Linux module target with -k 0 on hippo's tree and summarizes the
# compile errors: per message, how often, and the first place.
#   tools/linux-port/errs.sh TARGET [N]
cd "$(dirname "$0")/../.."
export PATH=/usr/lib/llvm-20/bin:$PATH
ninja -C build "$1" -k 0 > build/errs.log 2>&1
grep -E "error:" build/errs.log | sed -E 's/^([^:]+):([0-9]+):[0-9]+: error: (.*)$/\3\t\1:\2/' |
    awk -F'\t' '{ if (!($1 in n)) { first[$1] = $2; order[++k] = $1 } n[$1]++ } END { for (i = 1; i <= k; i++) printf "%4d  %s   [%s]\n", n[order[i]], order[i], first[order[i]] }' |
    sed "s#$PWD/build/linux-src/linux-6.12.121/##; s#$PWD/##" | sort -rn | head -"${2:-60}"
echo "files failing: $(grep -c "^FAILED" build/errs.log)"
