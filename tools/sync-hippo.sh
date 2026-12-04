#!/bin/bash
# Copies the source files changed since its last run to hippo (~/InstantOS), where
# the heavy builds and their tests run (CLAUDE.md). Run it from Git Bash on Windows.
cd /d/projects/InstantOS
MARK=build/.hippo-sync
[ -f $MARK ] || touch -d "2026-11-25 14:30" $MARK
find . -path ./build -prune -o -path ./.git -prune -o -path ./.claude -prune -o -path ./.vscode -prune -o -path ./.bash-cache -prune -o -name '.git' -prune -o -type f -newer $MARK -print > build/.hippo-files
echo "$(wc -l < build/.hippo-files) changed files"
[ -s build/.hippo-files ] || exit 0
touch build/.hippo-sync.new
tar -cf - -T build/.hippo-files | ssh -o BatchMode=yes hippo 'cd ~/InstantOS && tar -xf - && find tools -type f \( -name "*.sh" -o -name mlibc-cc \) -exec chmod +x {} +' && mv build/.hippo-sync.new $MARK
