#!/bin/bash
# Continue a stopped `git am` in repo $1. Each failing patch: skipped when it is
# already in (reverses cleanly), else applied with --reject; rejects only in
# macOS/Windows/Android files are dropped, any other stops the loop.
export GIT_COMMITTER_NAME="Electron Scripts" GIT_COMMITTER_EMAIL=scripts@electron
cd "$1" || exit 1
clean() {
  git reset -q --hard HEAD
  find . -name '*.rej' -not -path './out/*' -delete 2>/dev/null
  # files the patch creates, left over from an earlier try
  awk '/^--- \/dev\/null/{n=1;next} n&&/^\+\+\+ b\//{print substr($0,7)} {n=0}' /tmp/eam.diff | while read f; do
    git ls-files --error-unmatch "$f" >/dev/null 2>&1 || rm -f "$f"
  done
}
while [ -d "$(git rev-parse --git-path rebase-apply)" ]; do
  name=$(git am --show-current-patch=raw 2>/dev/null | sed -n 's/^Subject: //p' | head -1)
  git am --show-current-patch=diff > /tmp/eam.diff
  clean
  if git apply --reverse --check /tmp/eam.diff >/dev/null 2>&1; then
    echo "already in: $name"; git am --skip >/dev/null 2>&1; continue
  fi
  git apply --reject --whitespace=nowarn /tmp/eam.diff > /tmp/eam.out 2>&1
  rejs=$(find . -name '*.rej' -not -path './out/*' 2>/dev/null)
  bad=$(echo "$rejs" | grep -vE '(_mac|_apple|_win|_android|/mac/|/win/|/android/|cocoa|\.mm\.rej|web_tests/)' | grep -v '^$')
  if [ -n "$bad" ]; then
    echo "STOP at: $name"; echo "$bad"; exit 2
  fi
  [ -n "$rejs" ] && { echo "dropped rejects in: $name"; echo "$rejs" | sed 's/^/   /'; echo "$rejs" | xargs rm -f; }
  git add -A . >/dev/null 2>&1
  if git diff --cached --quiet; then
    echo "empty: $name"; git am --skip >/dev/null 2>&1
  elif ! git am --continue > /tmp/eam.cont 2>&1; then
    echo "continue failed at: $name"; tail -3 /tmp/eam.cont; exit 3
  fi
done
echo "done: $(git log --oneline -1)"
