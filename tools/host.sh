#!/usr/bin/env bash
# Builds SPARKADE for the PC (no hardware, no window): tools/host.c drives it
# with a script and saves frames.
#
#   tools/host.sh [OUT] [extra.c ...]     OUT: the program to write, default build-host/host
#
# Extra files are linked in, e.g. a test that plays by itself (sp_test_buttons).
#
#   ONLY=serpex tools/host.sh OUT          only this game (it is game 0 then): the other
#                                          games' files are not compiled, so one that
#                                          someone else is working on cannot break the build
set -eu
HIER="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${1:-$HIER/build-host/host}"
[ $# -gt 0 ] && shift
mkdir -p "$(dirname "$OUT")"
if [ -n "${ONLY:-}" ]; then
    TABLE="$(dirname "$OUT")/games_only_$ONLY.c"
    printf '#include "sp.h"\nextern const sp_game_t game_%s;\nconst sp_game_t *const sp_games[] = { &game_%s };\nconst int sp_game_count = 1;\n' "$ONLY" "$ONLY" > "$TABLE"
    GAMES=("$HIER/src/games/$ONLY.c" "$TABLE")
else
    GAMES=("$HIER"/src/games/*.c)
fi
gcc -O2 -g -Wall -Wextra -Wno-unused-parameter -Wdouble-promotion -Werror -fsingle-precision-constant \
    -DSP_HOST -fsanitize=address,undefined -fno-omit-frame-pointer -I"$HIER/src" \
    "$HIER"/src/sp_core.c "$HIER"/src/sp_gfx.c "$HIER"/src/sp_snd.c "${GAMES[@]}" \
    "$HIER/tools/host.c" "$@" -lm -o "$OUT"
