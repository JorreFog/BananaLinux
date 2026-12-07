#!/bin/sh
# banana-scrape against stand-ins of its servers (fake-art.py): each screen's source fetched into media/box-<source>,
# IGDB's login, search, cover, genre and year, its token kept and its misses remembered, a refused login asked once,
# and IGDB as Box art from. scrape-test.sh <banana-scrape> <out dir>; 0 when everything held
SCRAPE=$1
OUT=$2/scrape
HERE=$(cd "$(dirname "$0")" && pwd)
rm -rf "$OUT"; mkdir -p "$OUT/data/cache" "$OUT/run" "$OUT/roms/gba"
fail=0
bad() { echo "FAIL $*" >&2; fail=1; }

python3 "$HERE/fake-art.py" "$OUT/port" & SRV=$!
trap 'kill $SRV 2>/dev/null' EXIT INT TERM
i=0; while [ ! -s "$OUT/port" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i + 1)); done
[ -s "$OUT/port" ] || { echo "FAIL the stand-in server didn't start" >&2; exit 1; }
U=http://127.0.0.1:$(cat "$OUT/port")

printf '[gba]\nname = Game Boy Advance\next = gba\n' > "$OUT/systems.conf"
: > "$OUT/roms/gba/Yellow Planet (USA).gba"
: > "$OUT/roms/gba/Unknown Thing (USA).gba"
printf 'boxart_source = libretro\nboxart_twilight_url = %s/twilight\n' "$U" > "$OUT/etc-settings.conf"
printf 'boxart_top = igdb\nboxart_bottom.gba = twilight\n' > "$OUT/data/settings.conf"
printf 'ra_user=\nigdb_client_id=good-id\nigdb_client_secret=good-secret\n' > "$OUT/data/accounts.conf"

run() {
    BANANA_DATA="$OUT/data" BANANA_RUN="$OUT/run" BANANA_ROMS="$OUT/roms" BANANA_SYSTEMS="$OUT/systems.conf" \
    BANANA_SD2="$OUT/no-sd2" BANANA_ETC_SETTINGS="$OUT/etc-settings.conf" \
    BANANA_SCRAPE_LIBRETRO="$U/libretro" BANANA_SCRAPE_META="$U/meta" BANANA_SCRAPE_IGDB="$U/igdb" \
    BANANA_SCRAPE_IGDB_IMG="$U/img" BANANA_SCRAPE_TWITCH="$U/twitch/token" "$SCRAPE" "$@" 2>> "$OUT/scrape.err"
}
# the same, with the thumbnail site's listing gone (its root 404) and GitHub's repository serving the index and art
ghrun() {
    BANANA_DATA="$OUT/data" BANANA_RUN="$OUT/run" BANANA_ROMS="$OUT/roms" BANANA_SYSTEMS="$OUT/systems.conf" \
    BANANA_SD2="$OUT/no-sd2" BANANA_ETC_SETTINGS="$OUT/etc-settings.conf" \
    BANANA_SCRAPE_LIBRETRO="$U/nosite" BANANA_SCRAPE_LIBRETRO_GH="$U/gh_raw" \
    BANANA_SCRAPE_LIBRETRO_GH_API="${GH_API:-$U/gh_api}" BANANA_SCRAPE_META="$U/meta" BANANA_SCRAPE_IGDB="$U/igdb" \
    BANANA_SCRAPE_IGDB_IMG="$U/img" BANANA_SCRAPE_TWITCH="$U/twitch/token" "$SCRAPE" "$@" 2>> "$OUT/scrape.err"
}
# the picture's colour: r, g or b (whichever channel leads), "none" without a picture
colour() {
    [ -f "$1" ] || { echo none; return; }
    python3 -I - "$1" <<'EOF'
import subprocess, sys
o = subprocess.run(['magick', sys.argv[1], '-resize', '1x1!', '-depth', '8', 'rgb:-'], capture_output=True).stdout
print('?' if len(o) < 3 else 'rgb'[max(range(3), key=lambda i: o[i])])
EOF
}
count() { grep -c "$1" "$OUT/port.log" 2>/dev/null || true; }
M="$OUT/roms/gba/media"
YP="Yellow Planet (USA).jpg"

# 1: Box art from libretro; the top screen IGDB's for all games, the bottom TwilightBoxart's for the GBA
run
[ "$(colour "$M/box/$YP")" = r ] || bad "1: media/box isn't libretro's cover: $(colour "$M/box/$YP")"
[ "$(colour "$M/box-igdb/$YP")" = b ] || bad "1: media/box-igdb isn't IGDB's cover: $(colour "$M/box-igdb/$YP")"
[ "$(colour "$M/box-twilight/$YP")" = g ] || bad "1: media/box-twilight isn't TwilightBoxart's: $(colour "$M/box-twilight/$YP")"
[ -e "$M/box-libretro" ] && bad "1: libretro's own copy fetched though no screen names it"
grep -q 'platforms = (24)' "$OUT/port.log" || bad "1: the IGDB search isn't for the GBA's platform"
grep -q 'search "Yellow Planet";' "$OUT/port.log" || bad "1: the IGDB search has the tags in the name"
grep -q '<genre>Platform</genre>' "$M/../gamelist.xml" 2>/dev/null || bad "1: IGDB's genre not in gamelist.xml"
grep -q '<releasedate>20050101T000000</releasedate>' "$M/../gamelist.xml" 2>/dev/null || bad "1: IGDB's year not in gamelist.xml"
grep -q "^tok-1	" "$OUT/data/cache/igdb-token" 2>/dev/null || bad "1: the token isn't kept"
[ "$(stat -c %a "$OUT/data/cache/igdb-token" 2>/dev/null)" = 600 ] || bad "1: the token file isn't private"
grep -qx 'gba/Unknown Thing (USA).gba' "$OUT/data/cache/igdb-miss.txt" 2>/dev/null || bad "1: IGDB's miss not remembered"
grep -q 'good-secret' "$OUT/port.log" "$OUT/scrape.err" && bad "1: the secret is in a log"
[ "$(cat "$OUT/run/scrape.status" 2>/dev/null)" = "done 1 2" ] || bad "1: status \"$(cat "$OUT/run/scrape.status" 2>/dev/null)\", not \"done 1 2\""

# 2: again: nothing asked for again (the covers there, the miss remembered, the token kept)
q=$(count 'POST /igdb/games'); t=$(count 'POST /twitch/token'); w=$(count 'GET /twilight')
run
[ "$(count 'POST /igdb/games')" = "$q" ] || bad "2: IGDB asked again for a cover that's there or a known miss"
[ "$(count 'POST /twitch/token')" = "$t" ] || bad "2: a new token though the kept one lasts"
[ "$(count 'GET /twilight')" = "$w" ] || bad "2: TwilightBoxart asked again for a cover that's there"

# 3: a game's own choice over its system's: the Yellow Planet's bottom libretro's -> media/box-libretro
printf 'gba/Yellow Planet (USA).gba\tsystem\tlibretro\n' > "$OUT/data/boxart-pick.tsv"
run
[ "$(colour "$M/box-libretro/$YP")" = r ] || bad "3: a game's own bottom source not fetched: $(colour "$M/box-libretro/$YP")"
rm -f "$OUT/data/boxart-pick.tsv"

# 4: a wrong secret: Twitch asked once, IGDB never; libretro's covers still come
printf 'igdb_client_id=good-id\nigdb_client_secret=wrong\n' > "$OUT/data/accounts.conf"
rm -f "$OUT/data/cache/igdb-token"
q=$(count 'POST /igdb/games'); t=$(count 'POST /twitch/token')
run --force
[ "$(count 'POST /twitch/token')" = $((t + 1)) ] || bad "4: a refused login asked $(( $(count 'POST /twitch/token') - t )) times, not once"
[ "$(count 'POST /igdb/games')" = "$q" ] || bad "4: IGDB asked without a token"
[ "$(colour "$M/box/$YP")" = r ] || bad "4: libretro's cover lost with IGDB's login refused"
[ "$(cat "$OUT/run/scrape.status" 2>/dev/null)" = "done 1 2" ] || bad "4: status \"$(cat "$OUT/run/scrape.status" 2>/dev/null)\""

# 5: Box art from IGDB first: media/box IGDB's; a game IGDB doesn't know libretro's (none here: no cover)
printf 'igdb_client_id=good-id\nigdb_client_secret=good-secret\n' > "$OUT/data/accounts.conf"
printf 'boxart_source = igdb\n' > "$OUT/etc-settings.conf"
: > "$OUT/data/settings.conf"
run --force
[ "$(colour "$M/box/$YP")" = b ] || bad "5: Box art from IGDB first didn't put IGDB's cover in media/box: $(colour "$M/box/$YP")"

# 6: thumbnails.libretro.com's directory listings are gone (#371): the collection's GitHub tree supplies the names and
# GitHub Raw the pictures, the tree kept a week, and an unreadable index says so instead of "no matches"
printf 'boxart_source = libretro\n' > "$OUT/etc-settings.conf"
: > "$OUT/data/settings.conf"
rm -rf "$M" "$OUT/data/cache/libretro-Nintendo_-_Game_Boy_Advance-Named_Boxarts.idx" \
    "$OUT/data/cache/libretro-Nintendo_-_Game_Boy_Advance-Named_Titles.idx"
ghrun --force
[ "$(colour "$M/box/$YP")" = r ] || bad "6: GitHub's cover not in media/box: $(colour "$M/box/$YP")"
[ "$(cat "$OUT/run/scrape.status" 2>/dev/null)" = "done 1 2" ] || bad "6: status \"$(cat "$OUT/run/scrape.status" 2>/dev/null)\""
grep -q 'GET /gh_api/Nintendo_-_Game_Boy_Advance/git/trees/master' "$OUT/port.log" || bad "6: the tree API not asked for the index"
grep -q 'GET /gh_raw/Nintendo_-_Game_Boy_Advance/master/Named_Boxarts/Yellow Planet (USA).png' "$OUT/port.log" || bad "6: the picture not from GitHub Raw"
# the index kept: a second scan asks the tree API for nothing
q=$(count 'GET /gh_api/Nintendo_-_Game_Boy_Advance/git/trees/')
ghrun --force
[ "$(count 'GET /gh_api/Nintendo_-_Game_Boy_Advance/git/trees/')" = "$q" ] || bad "6: the index fetched again inside its week"
ghrun --search gba "Yellow" | grep -q '^NAME.Yellow Planet (USA)$' || bad "6: a search doesn't read the kept index"
# a root that answers but no tree: the status names the index, not a completed scan with no matches
rm -f "$OUT/data/cache/libretro-Nintendo_-_Game_Boy_Advance-Named_Boxarts.idx" \
    "$OUT/data/cache/libretro-Nintendo_-_Game_Boy_Advance-Named_Titles.idx"
GH_API="$U/gh_api_dead" ghrun --force
[ "$(cat "$OUT/run/scrape.status" 2>/dev/null)" = "error the cover list couldn't be read" ] || bad "6: a dead index reported \"$(cat "$OUT/run/scrape.status" 2>/dev/null)\""
r=$(GH_API="$U/gh_api_dead" ghrun --search gba "Yellow")
[ "$r" = "ERROR the cover list couldn't be read" ] || bad "6: a search with a dead index said \"$r\""
# neither the site nor GitHub's API answering is no connection, for the scan and for a search (the game page's hint)
GH_API="$U/nothing" ghrun --force
[ "$(cat "$OUT/run/scrape.status" 2>/dev/null)" = "error no connection" ] || bad "6: no connection reported \"$(cat "$OUT/run/scrape.status" 2>/dev/null)\""
r=$(GH_API="$U/nothing" ghrun --search gba "Yellow")
[ "$r" = "ERROR no connection" ] || bad "6: a search with no connection said \"$r\""

[ $fail = 0 ] && echo "scrape-test: all passed" >&2
exit $fail
