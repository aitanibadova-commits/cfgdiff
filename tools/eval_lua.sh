#!/bin/sh
# Real-world accuracy check: builds two Lua releases, strips them, matches the stripped
# binaries with names ignored, and scores the result against the symbols of the unstripped
# builds. Fails if precision or recall drops below the given thresholds.
#
#   tools/eval_lua.sh <cfgdiff-eval> [old-version] [new-version] [min-precision] [min-recall]
set -e
EVAL=$(realpath "$1")
OLD=${2:-5.4.6}
NEW=${3:-5.4.7}
MIN_P=${4:-99}
MIN_R=${5:-98}
WORK=$(mktemp -d)
cd "$WORK"
git clone -q https://github.com/lua/lua.git src
for v in "$OLD" "$NEW"; do
    git -C src worktree add -q -f "../lua-$v" "v$v"
    (cd "lua-$v" && cc -O2 -std=gnu99 -DLUA_USE_LINUX -w -o "../bin-$v" \
        $(ls *.c | grep -v -E '^(onelua|luac|ltests)\.c$') -lm -ldl)
    cp "bin-$v" "bin-$v.stripped" && strip "bin-$v.stripped"
done
"$EVAL" "bin-$OLD.stripped" "bin-$NEW.stripped" "bin-$OLD" "bin-$NEW" | tee report.txt
P=$(awk '/^precision:/ {sub("%", "", $2); print $2}' report.txt)
R=$(awk '/^recall:/ {sub("%", "", $2); print $2}' report.txt)
echo "precision $P% (minimum $MIN_P%), recall $R% (minimum $MIN_R%)"
awk -v p="$P" -v r="$R" -v mp="$MIN_P" -v mr="$MIN_R" 'BEGIN { exit !(p >= mp && r >= mr) }'
