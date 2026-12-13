#!/bin/bash
# Publishes the app catalog next to the web flasher, https://steitec.github.io/t-linux/apps/
# Usage: build/publish-apps.sh DIRECTORY    (from build/build-apps.sh)
set -euo pipefail
OUT=$(realpath "${1:?directory of build/build-apps.sh}")
REMOTE=${REMOTE:-github}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
TMP=$(mktemp -d)
WT=
cleanup() {
    rm -rf "$TMP"
    if [ -n "$WT" ]; then git -C "$ROOT" worktree remove --force "$WT"; fi
}
trap cleanup EXIT

# Only what the list names, and only if it is what the list says.
mkdir "$TMP/apps"
cp "$OUT/index.txt" "$TMP/apps"
[ "$(head -n 1 "$OUT/index.txt")" = '#t-linux-apps 1' ]
tail -n +2 "$OUT/index.txt" > "$TMP/list"
[ -s "$TMP/list" ] || { echo "the list is empty"; exit 1; }
while IFS=$'\t' read -r name version _ size _ sum file _; do
    cp "$OUT/$file" "$TMP/apps"
    echo "$sum  $TMP/apps/$file" | sha256sum -c --quiet
    [ "$(stat -c %s "$OUT/$file")" = "$size" ]
    echo "$name $version"
done < "$TMP/list"

git -C "$ROOT" fetch -q "$REMOTE" gh-pages
WT=$(mktemp -d)
git -C "$ROOT" worktree add -q --detach "$WT" FETCH_HEAD
rm -rf "$WT/apps"
cp -a "$TMP/apps" "$WT/apps"
git -C "$WT" add -A apps
if git -C "$WT" diff --cached --quiet; then
    echo "nothing new"
    exit 0
fi
git -C "$WT" commit -qm "App catalog: $(cut -f 1,2 "$TMP/list" | tr '\t' ' ' | paste -sd, | sed 's/,/, /g')"
git -C "$WT" push -q "$REMOTE" HEAD:refs/heads/gh-pages
echo "published to gh-pages"
