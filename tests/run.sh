#!/usr/bin/env bash
# gitgud test suite. Uses the real `git` (if installed) as an independent oracle:
# repositories written by gitgud must pass `git fsck`, and repositories written by git
# must be readable by gitgud.
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
G="${GITGUD:-$HERE/../gitgud}"
[ -x "$G" ] || { echo "build gitgud first (make)"; exit 2; }
command -v git >/dev/null || { echo "real git not found; skipping interop tests"; ORACLE=0; }
ORACLE=${ORACLE:-1}

TMP="$(mktemp -d)"; trap 'rm -rf "$TMP"' EXIT
export HOME="$TMP/home"; mkdir -p "$HOME"
export GIT_AUTHOR_NAME="Test User" GIT_AUTHOR_EMAIL="test@example.com"
export GIT_COMMITTER_NAME="Test User" GIT_COMMITTER_EMAIL="test@example.com"
export GIT_CONFIG_NOSYSTEM=1 TZ=UTC
PASS=0; FAIL=0
ok()   { PASS=$((PASS+1)); }
bad()  { FAIL=$((FAIL+1)); echo "  FAIL: $1"; [ -n "${2:-}" ] && echo "$2" | sed 's/^/        /'; }
eq()   { if [ "$2" == "$3" ]; then ok; else bad "$1" "expected: $3
actual:   $2"; fi; }
yes_() { if eval "$2"; then ok; else bad "$1 [$2]"; fi; }
no_()  { if eval "$2"; then bad "$1 [$2]"; else ok; fi; }
section() { echo "== $1"; }
newrepo() { rm -rf "$TMP/$1"; mkdir -p "$TMP/$1"; cd "$TMP/$1" || exit 1; }
fsck() { [ "$ORACLE" = 1 ] || return 0; local out; out="$(git fsck --strict 2>&1 | grep -v '^dangling ')"; if [ -z "$out" ]; then ok; else bad "git fsck ($1)" "$out"; fi; }
date_n() { export GIT_AUTHOR_DATE="$((1700000000 + $1)) +0000" GIT_COMMITTER_DATE="$((1700000000 + $1)) +0000"; }

section "sha1 / hash-object parity"
newrepo h; $G init >/dev/null
printf '' > empty; head -c 1000000 /dev/urandom > big.bin; printf 'a\0b\n' > nul; printf 'no newline' > nn
for f in empty big.bin nul nn; do
  eq "hash-object $f" "$($G hash-object $f)" "$(git hash-object $f 2>/dev/null || sha1sum < /dev/null)"
done
w="$($G hash-object -w big.bin)"
eq "cat-file -s" "$($G cat-file -s $w)" "1000000"
yes_ "stored blob roundtrips" "[ \"\$($G cat-file blob $w | sha1sum)\" = \"\$(sha1sum < big.bin)\" ]"
eq "cat-file -t" "$($G cat-file -t $w)" "blob"
[ "$ORACLE" = 1 ] && eq "git can read our blob" "$(git cat-file -s $w)" "1000000"

section "init / add / commit / log, verified by git"
newrepo a; $G init >/dev/null
eq "HEAD points at main" "$(cat .git/HEAD)" "ref: refs/heads/main"
echo hello > a.txt; mkdir -p src/deep; echo 'int main(){}' > src/main.c; echo x > src/deep/y.txt
printf '#!/bin/sh\necho hi\n' > run.sh; chmod +x run.sh; ln -s a.txt link
$G add . ; date_n 0; out="$($G commit -m "first commit")"
yes_ "commit message printed" "echo '$out' | grep -q 'root-commit'"
fsck "after first commit"
if [ "$ORACLE" = 1 ]; then
  eq "git sees commit subject" "$(git log --format=%s)" "first commit"
  eq "git sees exec bit" "$(git ls-tree HEAD run.sh | cut -d' ' -f1)" "100755"
  eq "git sees symlink" "$(git ls-tree HEAD link | cut -d' ' -f1)" "120000"
  eq "git status clean (index valid)" "$(git status --porcelain)" ""
  eq "git author" "$(git log --format='%an <%ae>')" "Test User <test@example.com>"
fi
eq "our status clean" "$($G status | tail -1)" "nothing to commit, working tree clean"
echo more >> a.txt; date_n 10; $G commit -a -m "second" >/dev/null
echo three > c.txt; $G add c.txt; date_n 20; $G commit -m "third" >/dev/null
eq "log --oneline count" "$($G log --oneline | wc -l | tr -d ' ')" "3"
eq "log -n 1" "$($G log -n 1 --oneline | wc -l | tr -d ' ')" "1"
eq "log order" "$($G log --oneline | sed 's/^[0-9a-f]* //' | tr '\n' ,)" "third,second,first commit,"
[ "$ORACLE" = 1 ] && eq "log matches git" "$($G log --oneline)" "$(git log --oneline --no-decorate)"
eq "HEAD~1 subject" "$($G log -n1 --oneline HEAD~1 | sed 's/^[0-9a-f]* //')" "second"
eq "HEAD~2 via rev-parse" "$($G rev-parse HEAD~2)" "$($G log --oneline | tail -1 | cut -d' ' -f1 | xargs $G rev-parse)"
fsck "after three commits"
out="$($G commit -m again 2>&1)"; rc=$?
eq "empty commit refused" "$rc" "1"
yes_ "empty commit message" "echo \"$out\" | grep -q 'nothing to commit'"
$G commit --allow-empty -m "empty ok" >/dev/null; eq "allow-empty" "$?" "0"
date_n 30; $G commit --amend -m "amended" >/dev/null
eq "amend replaced subject" "$($G log -n1 --oneline | sed 's/^[0-9a-f]* //')" "amended"
eq "amend kept history length" "$($G log --oneline | wc -l | tr -d ' ')" "4"
fsck "after amend"

section "status (long & short) vs git"
newrepo s; $G init >/dev/null
echo 1 > tracked; echo 2 > gone; echo 3 > mod; $G add . ; date_n 0; $G commit -m base >/dev/null
echo changed >> mod; rm gone; echo new > added; $G add added; echo u > untracked; mkdir ud; echo f > ud/f
echo "tracked-change" >> tracked; $G add tracked; echo "again" >> tracked
if [ "$ORACLE" = 1 ]; then
  eq "short status == git porcelain" "$($G status -s)" "$(git status --porcelain)"
fi
yes_ "long: staged section" "$($G status | grep -q 'Changes to be committed')"
yes_ "long: untracked collapses dir" "$($G status | grep -q $'^\tud/$')"
printf 'build/\n*.log\n!keep.log\n' > .gitignore; mkdir -p build; echo x > build/o; echo l > a.log; echo k > keep.log
out="$($G status -s)"
no_ "ignored dir hidden" "echo '$out' | grep -q 'build'"
no_ "ignored glob hidden" "echo '$out' | grep -q 'a.log'"
yes_ "negation honoured" "echo '$out' | grep -q 'keep.log'"
[ "$ORACLE" = 1 ] && eq "short status with .gitignore == git" "$out" "$(git status --porcelain)"

section "diff vs git"
newrepo d; $G init >/dev/null
seq 1 30 > nums; printf 'alpha\nbeta\ngamma\n' > words; echo bin > b.dat
$G add . ; date_n 0; $G commit -m base >/dev/null
sed -i 's/^5$/five/; s/^20$/twenty/' nums; printf 'alpha\nBETA\ngamma\ndelta' > words; rm b.dat; echo n > newfile; $G add newfile
chmod +x words
if [ "$ORACLE" = 1 ]; then
  eq "diff (worktree)" "$($G diff)" "$(git diff)"
  eq "diff --cached" "$($G diff --cached)" "$(git diff --cached)"
  $G add . ; eq "diff --cached after add all" "$($G diff --cached)" "$(git diff --cached)"
  date_n 5; $G commit -m two >/dev/null
  eq "diff rev rev" "$($G diff HEAD~1 HEAD)" "$(git diff HEAD~1 HEAD)"
  seq 1 200 > big; $G add big; $G commit -m big >/dev/null
  seq 1 200 | sed 's/^50$/X/;s/^51$//;s/^120$/a\nb\nc/' > big
  eq "multi-hunk diff" "$($G diff)" "$(git diff)"
  printf '\0\1\2' > bin1; $G add bin1; $G commit -m bin >/dev/null; printf '\0\1\3' > bin1
  eq "binary diff" "$($G diff)" "$(git diff)"
  seq 1 40 > ctx; $G add ctx; $G commit -m ctx >/dev/null
  sed '1d;40d' ctx > ctx2; mv ctx2 ctx
  eq "diff at file edges" "$($G diff)" "$(git diff)"
fi

section "branches, checkout, safety"
newrepo b; $G init >/dev/null
echo base > f; mkdir d; echo in > d/g; $G add . ; date_n 0; $G commit -m base >/dev/null
$G branch feature; eq "branch listed" "$($G branch | tr -d ' \n')" "feature*main"
yes_ "git sees branch" "[ \"$ORACLE\" = 0 ] || git rev-parse --verify -q refs/heads/feature >/dev/null"
$G checkout feature >/dev/null; echo "on feature" > f; echo new > d/h; $G add . ; date_n 1; $G commit -m feat >/dev/null
$G checkout main >/dev/null
eq "checkout restored file" "$(cat f)" "base"
no_ "feature-only file removed" "[ -e d/h ]"
$G checkout feature >/dev/null
eq "checkout back" "$(cat f)" "on feature"
yes_ "added file back" "[ -e d/h ]"
echo dirty >> f
out="$($G checkout main 2>&1)"; rc=$?
eq "dirty checkout refused" "$rc" "1"
yes_ "mentions file" "echo \"$out\" | grep -q 'f'"
eq "dirty file untouched" "$(tail -1 f)" "dirty"
eq "still on feature" "$(cat .git/HEAD)" "ref: refs/heads/feature"
git checkout -q -- f 2>/dev/null || $G checkout -- f
eq "checkout -- restores" "$(cat f)" "on feature"
$G checkout main >/dev/null; echo "untracked" > d/h
out="$($G checkout feature 2>&1)"; rc=$?
eq "untracked-overwrite refused" "$rc" "1"
rm d/h
$G checkout -b topic >/dev/null; eq "checkout -b" "$(cat .git/HEAD)" "ref: refs/heads/topic"
$G checkout main >/dev/null; $G branch -d topic >/dev/null; eq "delete merged branch" "$($G branch | grep -c topic)" "0"
$G checkout feature >/dev/null; echo z > z; $G add z; date_n 2; $G commit -m z >/dev/null; $G checkout main >/dev/null
out="$($G branch -d feature 2>&1)"; rc=$?; eq "unmerged delete refused" "$rc" "128"
$G branch -D feature >/dev/null; eq "force delete" "$($G branch | grep -c feature)" "0"
$G checkout "$($G rev-parse HEAD)" >/dev/null 2>&1
eq "detached HEAD is a hash" "$(wc -c < .git/HEAD | tr -d ' ')" "41"
yes_ "status says detached" "$G status | head -1 | grep -q detached"
fsck "branch ops"

section "merge"
newrepo m; $G init >/dev/null
echo a > a; echo b > b; $G add . ; date_n 0; $G commit -m base >/dev/null
$G branch side; echo a2 >> a; $G add a; date_n 1; $G commit -m "main edits a" >/dev/null
$G checkout side >/dev/null; echo c > c; echo b2 >> b; $G add . ; date_n 2; $G commit -m "side edits b, adds c" >/dev/null
$G checkout main >/dev/null
date_n 3; out="$($G merge side 2>&1)"; rc=$?
eq "three-way merge ok" "$rc" "0"
yes_ "merged a (ours)" "grep -q a2 a"; yes_ "merged b (theirs)" "grep -q b2 b"; yes_ "merged c" "[ -e c ]"
eq "merge commit has 2 parents" "$($G cat-file -p HEAD | grep -c '^parent')" "2"
[ "$ORACLE" = 1 ] && eq "git agrees on parents" "$(git rev-list --parents -n1 HEAD | wc -w | tr -d ' ')" "3"
[ "$ORACLE" = 1 ] && eq "git status clean after merge" "$(git status --porcelain)" ""
fsck "after merge"
eq "merge again is no-op" "$($G merge side)" "Already up to date."
$G checkout -b ff >/dev/null; echo f > ff; $G add ff; date_n 4; $G commit -m ffc >/dev/null; $G checkout main >/dev/null
out="$($G merge ff)"; yes_ "fast-forward" "echo \"$out\" | grep -q Fast-forward"
yes_ "ff brought file" "[ -e ff ]"
eq "ff keeps linear history" "$($G rev-parse main)" "$($G rev-parse ff)"
$G branch cx; echo m > clash; $G add clash; date_n 5; $G commit -m m1 >/dev/null
$G checkout cx >/dev/null; echo x > clash; $G add clash; date_n 6; $G commit -m x1 >/dev/null; $G checkout main >/dev/null
before="$($G rev-parse HEAD)"
out="$($G merge cx 2>&1)"; rc=$?; eq "conflict aborts" "$rc" "1"
eq "conflict leaves HEAD alone" "$($G rev-parse HEAD)" "$before"
eq "conflict leaves file alone" "$(cat clash)" "m"

section "reset"
newrepo r; $G init >/dev/null
echo 1 > f; $G add f; date_n 0; $G commit -m one >/dev/null
echo 2 > f; $G add f; date_n 1; $G commit -m two >/dev/null
echo 3 > f; $G add f
$G reset --soft HEAD~1 >/dev/null
eq "soft: HEAD moved" "$($G log --oneline | wc -l | tr -d ' ')" "1"
eq "soft: file untouched" "$(cat f)" "3"
eq "soft: still staged" "$($G status -s)" "M  f"
$G reset HEAD >/dev/null
eq "mixed: unstaged" "$($G status -s)" " M f"
eq "mixed: file untouched" "$(cat f)" "3"
$G add f; $G reset -- f >/dev/null; eq "reset -- path unstages" "$($G status -s)" " M f"
$G reset --hard >/dev/null
eq "hard: file restored" "$(cat f)" "1"
eq "hard: clean" "$($G status -s)" ""
fsck "after resets"

section "rm"
newrepo rm; $G init >/dev/null
echo 1 > f; mkdir d; echo 2 > d/g; $G add . ; date_n 0; $G commit -m base >/dev/null
$G rm f >/dev/null; no_ "rm deletes file" "[ -e f ]"; eq "rm stages deletion" "$($G status -s | head -1)" "D  f"
out="$($G rm d 2>&1)"; eq "rm dir needs -r" "$?" "128"
$G rm -r d >/dev/null; no_ "rm -r deletes dir" "[ -e d ]"
$G reset --hard >/dev/null; echo mod >> f
out="$($G rm f 2>&1)"; eq "rm refuses modified" "$?" "128"
$G rm --cached f >/dev/null; yes_ "--cached keeps file" "[ -e f ]"; eq "--cached unstages" "$($G status -s | head -1)" "D  f"

section "tags, config, rev-parse"
newrepo t; $G init >/dev/null
echo 1 > f; $G add f; date_n 0; $G commit -m one >/dev/null
$G tag v1; $G tag -a -m "release two" v2; eq "tag list" "$($G tag | tr '\n' ' ')" "v1 v2 "
eq "light tag -> commit" "$($G rev-parse v1)" "$($G rev-parse HEAD)"
eq "annotated tag is a tag object" "$($G cat-file -t v2)" "tag"
eq "annotated tag peels" "$($G rev-parse v2^{commit})" "$($G rev-parse HEAD)"
[ "$ORACLE" = 1 ] && eq "git reads our annotated tag" "$(git cat-file -t v2)" "tag"
fsck "tags"
$G tag -d v1 >/dev/null; eq "tag -d" "$($G tag | tr '\n' ' ')" "v2 "
$G config user.name "Cfg Name"; $G config user.email cfg@x.io; eq "config get" "$($G config user.name)" "Cfg Name"
[ "$ORACLE" = 1 ] && eq "git reads our config" "$(git config user.name)" "Cfg Name"
eq "rev-parse abbrev" "$($G rev-parse $($G rev-parse HEAD | cut -c1-8))" "$($G rev-parse HEAD)"
eq "rev-parse HEAD^{tree}" "$($G rev-parse 'HEAD^{tree}')" "$($G cat-file -p HEAD | head -1 | cut -d' ' -f2)"
no_ "bad rev fails" "$G rev-parse nosuchthing >/dev/null 2>&1"
(cd "$TMP" && mkdir -p notrepo && cd notrepo && no_ "outside repo fails" "$G status >/dev/null 2>&1")
mkdir -p sub/dir; (cd sub/dir && echo q > q && $G add q && eq "add from subdir" "$($G ls-files | grep q)" "sub/dir/q")

section "reading repositories written by real git"
if [ "$ORACLE" = 1 ]; then
  newrepo g; git init -q -b trunk .; git config user.name Gitter; git config user.email g@x.io
  echo one > a; mkdir sub; echo two > sub/b; printf '#!/bin/sh\n' > x.sh; chmod +x x.sh; ln -s a lnk
  git add . ; GIT_COMMITTER_DATE="1700000000 +0000" GIT_AUTHOR_DATE="1700000000 +0000" git commit -q -m "git one"
  git checkout -q -b other; echo three > sub/c; git add . ; GIT_COMMITTER_DATE="1700000100 +0000" GIT_AUTHOR_DATE="1700000100 +0000" git commit -q -m "git two"
  git tag -a -m annotated rel; git checkout -q trunk
  eq "log reads git history" "$($G log --oneline other)" "$(git log --oneline --no-decorate other)"
  eq "status clean on git repo" "$($G status | tail -1)" "nothing to commit, working tree clean"
  eq "ls-files matches" "$($G ls-files -s)" "$(git ls-files -s)"
  eq "ls-tree -r matches" "$($G ls-tree -r other)" "$(git ls-tree -r other)"
  $G checkout other >/dev/null
  eq "checkout of git branch" "$(cat sub/c)" "three"
  eq "git agrees we are on other" "$(git rev-parse --abbrev-ref HEAD)" "other"
  eq "git status clean after our checkout" "$(git status --porcelain)" ""
  $G checkout trunk >/dev/null
  no_ "file gone after checkout trunk" "[ -e sub/c ]"
  eq "git status clean again" "$(git status --porcelain)" ""
  eq "symlink preserved" "$(readlink lnk)" "a"
  eq "exec bit preserved" "$([ -x x.sh ] && echo yes)" "yes"
  eq "annotated tag peels" "$($G rev-parse rel^{commit})" "$(git rev-parse rel^{commit})"
  eq "diff between git branches" "$($G diff trunk other)" "$(git diff trunk other)"
  echo edit >> a; eq "diff matches on git repo" "$($G diff)" "$(git diff)"
  # git writes the index with extensions (TREE); we must tolerate them and rewrite cleanly
  git add a; $G add sub; eq "git ok after our index rewrite" "$(git status --porcelain)" "M  a"
  # D/F transitions
  newrepo df; $G init >/dev/null; echo f > p; $G add p; date_n 0; $G commit -m file >/dev/null
  $G checkout -b dir >/dev/null; $G rm p >/dev/null; mkdir p; echo in > p/q; $G add p; date_n 1; $G commit -m dir >/dev/null
  $G checkout main >/dev/null; yes_ "dir->file switch" "[ -f p ]"
  $G checkout dir >/dev/null; yes_ "file->dir switch" "[ -f p/q ]"
  fsck "d/f transitions"
fi

section "packfiles (OFS deltas, REF deltas, clones)"
if [ "$ORACLE" = 1 ]; then
  newrepo pk; git init -q -b main .
  for i in $(seq 1 40); do seq 1 300 | sed "s/^$((i*5))\$/changed-$i/" > big.txt; echo "line $i" >> log.txt; mkdir -p d$((i%4)); echo "v$i" > d$((i%4))/f$i
    git add -A; date_n $i; git commit -q -m "commit $i"; done
  git branch side HEAD~20; git tag -a -m rel v1 HEAD~5
  git repack -adf --depth=50 -q; find .git/objects -type f -path '*/??/*' -delete
  eq "no loose objects remain" "$(find .git/objects -type f -path '*/??/*' | wc -l | tr -d ' ')" "0"
  eq "packed log" "$($G log --oneline)" "$(git log --oneline --no-decorate)"
  eq "packed ls-tree -r" "$($G ls-tree -r HEAD)" "$(git ls-tree -r HEAD)"
  bad=0; for o in $(git rev-list --objects --all | cut -d' ' -f1); do
    [ "$($G cat-file -p $o 2>&1 | sha1sum)" = "$(git cat-file -p $o 2>&1 | sha1sum)" ] || bad=$((bad+1)); done
  eq "every packed object matches git" "$bad" "0"
  h=$(git rev-parse HEAD~7); eq "abbrev hash of packed object" "$($G rev-parse ${h:0:7})" "$h"
  eq "diff across packed history (incl. funcname)" "$($G diff HEAD~15 HEAD)" "$(git diff HEAD~15 HEAD)"
  $G checkout side >/dev/null; eq "checkout from pack" "$(git rev-parse HEAD)" "$(git rev-parse side)"
  eq "git status clean after pack checkout" "$(git status --porcelain)" ""
  $G checkout main >/dev/null; echo more >> log.txt; date_n 99; $G commit -a -m "on packed" >/dev/null
  fsck "gitgud commit on packed repo"
  eq "merge into packed history" "$($G merge side 2>&1)" "Already up to date."
  cd "$TMP" && rm -rf refd cl && git -c repack.useDeltaBaseOffset=false clone -q --no-local "file://$TMP/pk" refd
  cd refd && git -c repack.useDeltaBaseOffset=false repack -adf -q; find .git/objects -type f -path '*/??/*' -delete
  eq "REF_DELTA pack log" "$($G log --oneline)" "$(git log --oneline --no-decorate)"
  bad=0; for o in $(git rev-list --objects --all | cut -d' ' -f1); do
    [ "$($G cat-file -p $o 2>&1 | sha1sum)" = "$(git cat-file -p $o 2>&1 | sha1sum)" ] || bad=$((bad+1)); done
  eq "every REF_DELTA object matches git" "$bad" "0"
  cd "$TMP" && git -c transfer.unpackLimit=1 clone -q --no-local "file://$TMP/pk" cl && cd cl
  yes_ "clone kept a pack" "ls .git/objects/pack/*.pack >/dev/null 2>&1"
  eq "cloned repo log" "$($G log --oneline)" "$(git log --oneline --no-decorate)"
  eq "cloned repo status" "$($G status | tail -1)" "nothing to commit, working tree clean"
fi

section "robustness"
newrepo e; $G init >/dev/null
no_ "unknown command" "$G frobnicate >/dev/null 2>&1"
no_ "add missing file" "$G add nope >/dev/null 2>&1"
no_ "log on empty repo" "$G log >/dev/null 2>&1"
echo '  weird name' > 'sp ace'; echo u > 'ünï'; $G add . ; date_n 0; $G commit -m names >/dev/null
fsck "odd filenames"
[ "$ORACLE" = 1 ] && eq "unicode+space names" "$($G ls-files)" "$(git -c core.quotepath=false ls-files)"
printf 'a\r\nb\r\n' > crlf; $G add crlf; $G commit -m crlf >/dev/null
eq "crlf roundtrip" "$($G cat-file blob HEAD:crlf 2>/dev/null | od -c | head -1 | tr -s ' ')" "$(od -c crlf | head -1 | tr -s ' ')"

echo
echo "passed: $PASS   failed: $FAIL"
[ "$FAIL" = 0 ]
