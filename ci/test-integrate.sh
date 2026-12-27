#!/usr/bin/env bash
# Hermetic unit and integration tests for ci/integrate.py.
set -euo pipefail

INTEGRATE_PY="$(cd "$(dirname "$0")" && pwd)/integrate.py"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

export GIT_AUTHOR_NAME="Test Bot"
export GIT_AUTHOR_EMAIL="bot@example.com"
export GIT_COMMITTER_NAME="Test Bot"
export GIT_COMMITTER_EMAIL="bot@example.com"

echo "=== 1. Setting up synthetic bare origin + working repo ==="
git init -q --bare "$WORK/origin.git"
git init -q -b master "$WORK/repo"
cd "$WORK/repo"
git remote add origin "$WORK/origin.git"

mkdir -p drivers/clk drivers/thermal arch/arm64/boot/dts
echo "clk-v1" > drivers/clk/clk.c
echo "thermal-v1" > drivers/thermal/thermal.c
echo "dts-v1" > arch/arm64/boot/dts/board.dts
git add .
git commit -q -m "Linux v7.4-rc2"
git tag v7.4-rc2
git branch upstream/base v7.4-rc2

# Branch 1: soc/test/clk (will land upstream in v7.4-rc3)
git checkout -q -b soc/test/clk v7.4-rc2
echo "clk-v2-fix" >> drivers/clk/clk.c
git commit -q -am "clk: test: fix rate parent"

# Branch 2 + stacked branch 3: soc/test/thermal -> dts/test-board
git checkout -q -b soc/test/thermal v7.4-rc2
echo "thermal-v2" >> drivers/thermal/thermal.c
git commit -q -am "thermal: test: add sensor"

git checkout -q -b dts/test-board soc/test/thermal
echo "dts-v2-with-thermal" >> arch/arm64/boot/dts/board.dts
git commit -q -am "arm64: dts: add test board"

# Excluded legacy branch (should never be merged or rebased)
git checkout -q -b legacy-old v7.4-rc2
echo "legacy-should-not-appear" > drivers/clk/legacy.c
git add drivers/clk/legacy.c
git commit -q -m "legacy: ignored"

# local-ci branch
git checkout -q -b local-ci v7.4-rc2
mkdir -p ci .github/workflows
cp "$INTEGRATE_PY" ci/integrate.py
chmod +x ci/integrate.py
echo "name: rebase" > .github/workflows/rebase.yml
cat > ci/integrate.toml << 'EOF'
base_ref = "upstream/base"
integration_branch = "lab/integration"
include_prefixes = ["soc/", "dts/", "feat/", "fix/", "drv/", "local-"]
exclude = ["local-ci", "legacy-*", "master", "main", "upstream/*"]
merge_only = ["local-ci"]
EOF
git add ci/ .github/
git commit -q -m "ci: initial config"
INITIAL_LOCAL_CI_SHA="$(git rev-parse local-ci)"

# Push initial branches to bare origin
git push -q origin upstream/base soc/test/clk soc/test/thermal dts/test-board legacy-old local-ci
git fetch -q --tags --prune origin "+refs/heads/*:refs/remotes/origin/*"

echo "=== 2. Testing verify, apply, and status ==="
./ci/integrate.py verify
./ci/integrate.py apply
./ci/integrate.py status

git checkout -q lab/integration
grep -q "clk-v2-fix" drivers/clk/clk.c
grep -q "thermal-v2" drivers/thermal/thermal.c
grep -q "dts-v2-with-thermal" arch/arm64/boot/dts/board.dts
test -f .github/workflows/rebase.yml
test ! -f drivers/clk/legacy.c

echo "=== 3. Testing conflict detection (--extra-branch) ==="
git checkout -q -b pr/conflict v7.4-rc2
echo "clk-conflicting-change" >> drivers/clk/clk.c
git commit -q -am "clk: conflict"
BEFORE_SHA="$(git rev-parse lab/integration)"
if ./ci/integrate.py verify --extra-branch pr/conflict 2>/dev/null; then
  echo "FAIL: expected conflicting extra branch to fail verify" >&2
  exit 1
fi
test "$(git rev-parse lab/integration)" = "$BEFORE_SHA"
git checkout -q local-ci
git branch -D -q pr/conflict

echo "=== 4. Testing git replay rebase + auto-drop + atomic push ==="
git checkout -q master
echo "clk-v2-fix" >> drivers/clk/clk.c
git commit -q -am "clk: test: fix rate parent (merged upstream)"
echo "unrelated-upstream-change" > README
git add README
git commit -q -m "Linux v7.4-rc3"
git tag v7.4-rc3

git checkout -q local-ci
REFSPECS="$WORK/refspecs.txt"
./ci/integrate.py rebase v7.4-rc3 --push-refspecs-file "$REFSPECS"

# Verify local-ci was completely untouched (no rebase, no new commit)
test "$(git rev-parse local-ci)" = "$INITIAL_LOCAL_CI_SHA"

# Verify upstream/base moved to v7.4-rc3
test "$(git rev-parse upstream/base)" = "$(git rev-parse v7.4-rc3^{commit})"

# Verify soc/test/clk was dropped locally and both stacked branches were replayed
if git show-ref --verify --quiet refs/heads/soc/test/clk; then
  echo "FAIL: expected upstreamed branch soc/test/clk to be deleted locally" >&2
  exit 1
fi
git merge-base --is-ancestor v7.4-rc3 soc/test/thermal
git merge-base --is-ancestor soc/test/thermal dts/test-board

# Verify atomic push updates origin and deletes soc/test/clk on origin
mapfile -t REFS < "$REFSPECS"
git push -q --atomic --force-with-lease origin "${REFS[@]}"
if git --git-dir="$WORK/origin.git" show-ref --verify --quiet refs/heads/soc/test/clk; then
  echo "FAIL: expected upstreamed branch soc/test/clk to be deleted on origin" >&2
  exit 1
fi

# Verify lab/integration contains upstream + replayed branches + workflows
git checkout -q lab/integration
git merge-base --is-ancestor v7.4-rc3 lab/integration
test -f .github/workflows/rebase.yml
grep -q "unrelated-upstream-change" README
grep -q "clk-v2-fix" drivers/clk/clk.c
grep -q "thermal-v2" drivers/thermal/thermal.c
grep -q "dts-v2-with-thermal" arch/arm64/boot/dts/board.dts
test ! -f drivers/clk/legacy.c

echo "ALL INTEGRATE TESTS PASSED"
