#!/bin/sh
# Real-world accuracy check: builds two Lua releases, strips them, matches the stripped
# binaries with names ignored, and scores the result against the symbols of the unstripped
# builds. Fails if precision or recall drops below the given thresholds.
#
#   tools/eval_lua.sh <cfgdiff-eval> [old-version] [new-version] [min-precision] [min-recall] [linux|windows]
#
# "windows" cross-compiles with MinGW-w64 and diffs the stripped .exe files.
set -e
EVAL=$(realpath "$1")
OLD=${2:-5.4.6}
NEW=${3:-5.4.7}
MIN_P=${4:-99}
MIN_R=${5:-98}
TARGET=${6:-linux}
if [ "$TARGET" = windows ]; then CC=x86_64-w64-mingw32-gcc; STRIP=x86_64-w64-mingw32-strip; DEFS=""; LIBS=""; EXT=.exe
else CC=cc; STRIP=strip; DEFS="-DLUA_USE_LINUX"; LIBS="-lm -ldl"; EXT=""; fi
WORK=$(mktemp -d)
cd "$WORK"
git clone -q https://github.com/lua/lua.git src
for v in "$OLD" "$NEW"; do
    git -C src worktree add -q -f "../lua-$v" "v$v"
    (cd "lua-$v" && $CC -O2 -std=gnu99 $DEFS -w -o "../bin-$v$EXT" \
        $(ls *.c | grep -v -E '^(onelua|luac|ltests)\.c$') $LIBS)
    cp "bin-$v$EXT" "bin-$v.stripped$EXT" && $STRIP "bin-$v.stripped$EXT"
done
"$EVAL" "bin-$OLD.stripped$EXT" "bin-$NEW.stripped$EXT" "bin-$OLD$EXT" "bin-$NEW$EXT" | tee report.txt
P=$(awk '/^precision:/ {sub("%", "", $2); print $2}' report.txt)
R=$(awk '/^recall:/ {sub("%", "", $2); print $2}' report.txt)
echo "precision $P% (minimum $MIN_P%), recall $R% (minimum $MIN_R%)"
awk -v p="$P" -v r="$R" -v mp="$MIN_P" -v mr="$MIN_R" 'BEGIN { exit !(p >= mp && r >= mr) }'
