#!/bin/sh
# Checks the files of make_release.sh against their tag and the releases that are already public.
# Usage: release/check_release.sh <folder with the files> <tag>. Needs unzip, and the GitHub CLI with GH_REPO set.
#
# - The tag has to name the versions that the files have.
# - A DLL whose version is already in a final release has to be the same file as there.
# - A final release has to have the same DLLs as its last release candidate, so that players get what was tested.
# Candidates of the same version can differ from each other.
set -eu
export LC_ALL=C
FILES=$1
TAG=$2
TMP=$(mktemp -d)
trap 'rm -rf "${TMP:?}"' EXIT

fail() {
    echo "::error::$1"
    exit 1
}

echo "$TAG" | grep -qxE 'v[0-9]+\.[0-9]+\.[0-9]+\+v[0-9]+\.[0-9]+\.[0-9]+(-rc\.[1-9][0-9]*)?' ||
    fail "The tag $TAG isn't like v1.2.3+v1.2.3 or v1.2.3+v1.2.3-rc.1."
FINAL=${TAG%-rc.*}
LOADER=${FINAL%+v*}
ROLLBACK=${FINAL#*+}

# The name of a tag's player download, without .zip.
name_of() {
    echo "bsim-$(echo "${1#v}" | sed 's/+v/-rollback-/')"
}

[ -e "$FILES/$(name_of "$TAG").zip" ] || fail "The tag $TAG doesn't name the versions in the source."
mkdir "$TMP/new"
unzip -qj "$FILES/$(name_of "$TAG").zip" '*.dll' -d "$TMP/new"

# Stops if a DLL isn't the same file as in an earlier release.
same_as() {  # <DLL> <tag of the earlier release> <what to do about it>
    if [ ! -d "$TMP/$2" ]; then
        gh release download "$2" --pattern "$(name_of "$2").zip" --dir "$TMP/$2"
        unzip -qj "$TMP/$2/$(name_of "$2").zip" '*.dll' -d "$TMP/$2"
    fi
    cmp "$TMP/$2/$1" "$TMP/new/$1" || fail "$1 isn't the same file as in $2. $3"
    echo "$1 is the same file as in $2."
}

gh release list --exclude-drafts --limit 1000 --json tagName --jq '.[].tagName' > "$TMP/tags"
if grep -qxF "$FINAL" "$TMP/tags"; then fail "$FINAL is already released."; fi

released=$(awk -v start="$LOADER+" 'index($0, start) == 1 && !/-rc\./ { print; exit }' "$TMP/tags")
[ -z "$released" ] || same_as winmm.dll "$released" "Raise its version."
released=$(awk -v end="+$ROLLBACK" 'substr($0, length($0) - length(end) + 1) == end { print; exit }' "$TMP/tags")
[ -z "$released" ] || same_as bsim_rollback.dll "$released" "Raise its version."

if [ "$TAG" = "$FINAL" ]; then
    number=$(awk -v start="$FINAL-rc." 'index($0, start) == 1 { print substr($0, length(start) + 1) }' "$TMP/tags" |
        sort -n | tail -n 1)
    [ -n "$number" ] || fail "$FINAL has no published release candidate. Test one first."
    for dll in winmm.dll bsim_rollback.dll; do
        same_as "$dll" "$FINAL-rc.$number" "Publish and test another candidate first."
    done
fi
echo "$TAG is fine."
