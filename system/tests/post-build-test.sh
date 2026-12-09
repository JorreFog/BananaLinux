#!/bin/sh
# Which build an image is: post-build.sh writes /etc/banana/build when the build names itself (BANANA_BUILD_ID) and
# leaves no stamp when it does not, so an image's origin can be told without changing what a normal build writes.
#   sh system/tests/post-build-test.sh
cd "$(dirname "$0")/../.." || exit 1
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
passed=0 failed=0
check() {
    if [ "$1" = "$2" ]; then
        passed=$((passed + 1)); echo "ok: $3"
    else
        failed=$((failed + 1)); echo "FAIL: $3: got '$1', want '$2'"
    fi
}
# what post-build.sh writes into: it copies VERSION into etc/banana and writes os-release under usr/lib
target() {
    mkdir -p "$T/$1/etc/banana" "$T/$1/usr/lib" "$T/$1/etc/init.d"
}

echo "post-build: the build id, when the build names itself"
R=$T/root
target root
BANANA_BUILD_ID=0.6.0.1-candidate-test sh buildroot/board/rgds/post-build.sh "$R" rgds
check "$(cat "$R/etc/banana/build" 2>/dev/null)" "0.6.0.1-candidate-test" "/etc/banana/build holds the build id"
# (2>/dev/null first: a shell that cannot open the file says so on its own stderr, before the later redirect applies)
check "$(wc -l 2>/dev/null < "$R/etc/banana/build" | tr -d ' ')" 1 "as one line"
# what a normal build writes is unchanged
check "$(cat "$R/etc/banana/board")" rgds "the board is still written"
check "$(cat "$R/etc/banana/version")" "$(cat VERSION)" "the version is still the tree's VERSION"
check "$(grep -c '^ID=bananaos$' "$R/usr/lib/os-release")" 1 "os-release is still written"

echo "post-build: no build id, no stamp"
# the same target again, without an id: a stamp from the build before must not stay and be read as this build's
sh buildroot/board/rgds/post-build.sh "$R" rgds-plus
check "$([ -e "$R/etc/banana/build" ] && echo left)" "" "a build that names no id leaves no /etc/banana/build"
check "$(cat "$R/etc/banana/board")" rgds-plus "the board argument is still used"
# an id that is set but empty is no id
BANANA_BUILD_ID= sh buildroot/board/rgds/post-build.sh "$R" rgds
check "$([ -e "$R/etc/banana/build" ] && echo left)" "" "an empty build id writes no stamp"
# and a target that never had one
R2=$T/fresh
target fresh
sh buildroot/board/rgds/post-build.sh "$R2" rgds
check "$([ -e "$R2/etc/banana/build" ] && echo left)" "" "a fresh target gets no stamp either"
check "$(cat "$R2/etc/banana/board")" rgds "and is still set up"

echo "post-build-test: $passed passed, $failed failed"
[ $failed = 0 ]
