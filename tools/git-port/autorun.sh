# Git checked inside InstantOS (tools/run-git-check.sh): login runs this as
# /autorun.sh once the desktop is up. With no /usr/bin/git on the disk it
# first gets Git from the Store (FROM_STORE runs). NET=0 on the kernel side
# is not known here: the https checks need the internet (github.com).
exec > /autorun.log 2>&1
say() { echo "$*"; echo "$*" > /dev/console; }
export PATH=/usr/bin:/bin HOME=/root USER=root LANG=en_US.UTF-8
pass=0; fail=0
check() { if eval "$2"; then pass=$((pass+1)); say "GITCHECK ok $1"; else fail=$((fail+1)); say "GITCHECK FAIL $1"; fi; }
say GITCHECK_BEGIN
if [ ! -x /usr/bin/git ]; then
  for n in 1 2 3 4 5 6 7 8 9 10; do store refresh > /tmp/refresh.out 2>&1 && break; sleep 2; done
  store install git --progress > /tmp/install.out 2>&1; cat /tmp/install.out
  check "installed from the Store"     'grep -q "^@installed git" /tmp/install.out && grep -q "^@done" /tmp/install.out'
fi
check "version"                        'git --version | grep -q "^git version 2\."'
check "helpers found from the program" '[ "$(git --exec-path)" = /usr/libexec/git-core ]'
check "the system configuration"       '[ "$(git config --system --get http.sslcainfo)" = /etc/ssl/certs/ca-certificates.crt ]'
git config --global user.name "Check Bot"; git config --global user.email bot@example.invalid
check "global configuration in HOME"   'grep -q "Check Bot" /root/.gitconfig'

rm -rf /tmp/g; mkdir -p /tmp/g; cd /tmp/g
git init -q repo; cd repo
check "init (branch main)"             '[ "$(git symbolic-ref --short HEAD)" = main ] && [ -d .git/objects ]'
printf 'one\ntwo\nthree\n' > a.txt; echo hello > b.txt; mkdir -p dir/sub; echo deep > dir/sub/c.txt
git add -A && git commit -qm first
check "add and commit"                 '[ "$(git rev-list --count HEAD)" = 1 ] && [ -z "$(git status --porcelain)" ]'
echo four >> a.txt
check "status sees a change"           '[ "$(git status --porcelain)" = " M a.txt" ]'
check "diff"                           'git diff | grep -q "^+four"'
git commit -qam second
check "log"                            '[ "$(git log --format=%s | tr "\n" ,)" = "second,first," ]'
check "show and cat-file"              'git show HEAD:a.txt | grep -q four && [ "$(git cat-file -t HEAD)" = commit ]'
git switch -qc feature; echo feat > f.txt; git add f.txt; git commit -qm feature
git switch -q main; echo top > t.txt; git add t.txt; git commit -qm top
git merge -q --no-edit feature
check "a real merge"                   '[ "$(git rev-list --count --merges HEAD)" = 1 ] && [ -f f.txt ] && [ -f t.txt ]'
git switch -qc left; echo L > a.txt; git commit -qam left
git switch -q main; echo M > a.txt; git commit -qam main-side
git merge -q left > /tmp/conflict.out 2>&1
check "a conflict is reported"         'git status --porcelain | grep -q "^UU a.txt" && grep -q "^<<<<<<<" a.txt'
echo resolved > a.txt; git add a.txt; git commit -qm merged --no-edit
check "and resolved"                   '[ -z "$(git status --porcelain)" ] && [ "$(cat a.txt)" = resolved ]'
git switch -qc topic HEAD~2 2>/dev/null || git switch -qc topic main~2
echo r > r.txt; git add r.txt; git commit -qm rebased-one
git rebase -q main
check "rebase"                         'git merge-base --is-ancestor main topic && [ "$(git log -1 --format=%s)" = rebased-one ]'
git switch -q main
echo wip >> b.txt; git stash -q
check "stash"                          '[ -z "$(git status --porcelain)" ] && git stash pop -q && grep -q wip b.txt'
git checkout -q -- b.txt
git tag -a v1.0 -m "release one"
check "annotated tag and describe"     '[ "$(git describe)" = v1.0 ]'
check "grep"                           'git grep -q deep -- dir'
check "blame"                          'git blame b.txt | grep -q "Check Bot"'
check "archive"                        'git archive --format=tar HEAD | tar -t | grep -q dir/sub/c.txt'
git worktree add -q ../wt feature
check "worktree"                       '[ -f ../wt/f.txt ] && git worktree list | grep -q wt'
git gc -q
check "gc and fsck"                    'git fsck --full 2>&1 | grep -v "^Checking" | grep -qv . ; [ -n "$(ls .git/objects/pack/*.pack 2>/dev/null)" ]'
check "the graph"                      'git log --graph --oneline --all | grep -q "|"'
git bisect start HEAD "$(git rev-list --max-parents=0 HEAD)" > /tmp/bisect.out 2>&1
git bisect run sh -c "! [ -f t.txt ]" >> /tmp/bisect.out 2>&1
check "bisect run"                     'grep -q "first .*bad.* commit" /tmp/bisect.out || { cat /tmp/bisect.out; false; }'
git bisect reset > /dev/null 2>&1

cd /tmp/g
git init -q --bare remote.git
git -C repo remote add origin /tmp/g/remote.git
check "push to a bare repository"      'git -C repo push -q origin main 2>/dev/null && [ "$(git -C remote.git rev-parse main)" = "$(git -C repo rev-parse main)" ]'
check "clone (file://)"                'git clone -q file:///tmp/g/remote.git clone1 && [ -f clone1/f.txt ]'
echo later > repo/later.txt; git -C repo add later.txt; git -C repo commit -qm later
git -C repo push origin main > /tmp/push2.out 2>&1
check "fetch and pull"                 'git -C clone1 pull --ff-only > /tmp/pull.out 2>&1 && [ -f clone1/later.txt ] || { cat /tmp/push2.out /tmp/pull.out; git -C clone1 log --oneline -3; git -C remote.git log --oneline -3; false; }'
mkdir sm; git -C sm init -q; echo x > sm/x; git -C sm add x; git -C sm commit -qm sm
check "submodule"                      'git -C repo -c protocol.file.allow=always submodule add -q /tmp/g/sm lib/sm >/dev/null 2>&1 && [ -f repo/lib/sm/x ] && grep -q lib/sm repo/.gitmodules'

if [ "${GITCHECK_NET:-1}" = 1 ]; then
  check "ls-remote over https"         'git ls-remote https://github.com/octocat/Hello-World.git HEAD > /tmp/lsr.out 2>&1; grep -q HEAD /tmp/lsr.out || { cat /tmp/lsr.out; false; }'
  check "clone over https"             'git clone -q https://github.com/octocat/Hello-World.git /tmp/g/hello > /tmp/clone.out 2>&1 && [ -f /tmp/g/hello/README ] || { cat /tmp/clone.out; false; }'
  check "a bad certificate is refused" '! git ls-remote https://expired.badssl.com/ > /tmp/bad.out 2>&1 && grep -qi "certificate\|SSL" /tmp/bad.out'
fi
check "nothing crashed"                '! grep -q "Segmentation\|Aborted\|core dumped" /autorun.log'
say "GITCHECK SCORE pass=$pass fail=$fail"
say GITCHECK_DONE
