#!/bin/sh
# Exercise both Magisk namespaces without invoking a real su or Android app.
set -eu
cd "$(dirname "$0")/.."
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
export dir
touch "$dir/q3.sh"
cat > "$dir/mock" <<'MOCK'
id() { echo 0; }
readlink() {
    if [ "$1" = /proc/self/ns/mnt ] && [ -f "$dir/private" ]; then echo private
    else echo master; fi
}
sh() { echo "direct $*" >> "$dir/log"; [ ! -f "$dir/fail" ]; }
su() { echo "master $*" >> "$dir/log"; [ ! -f "$dir/fail" ]; }
MOCK
sed "s|^BASE=.*|BASE=$dir|" module/action.sh >> "$dir/mock"
run() { "${TEST_SHELL:-sh}" "$dir/mock"; }
run
[ "$(cat "$dir/log")" = "direct $dir/q3.sh toggle" ]
touch "$dir/private"
: > "$dir/log"
run
[ "$(cat "$dir/log")" = "master -mm -c sh $dir/q3.sh toggle" ]
touch "$dir/fail"
: > "$dir/log"
if run; then exit 1; fi
[ "$(wc -l < "$dir/log")" -eq 1 ]
touch "$dir/disable"
: > "$dir/log"
if run; then exit 1; fi
[ ! -s "$dir/log" ]
echo 'Magisk action and namespace dispatch tests passed'
