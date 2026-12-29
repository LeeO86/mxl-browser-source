#!/bin/bash
# Checks a release before anything is built and prints what the workflow needs (key=value lines):
#   docker/release-check.sh vX.Y.Z IMAGE
# The messages go to stderr; any problem ends with 1.
set -euo pipefail
tag=$1
image=$2
here=$(cd "$(dirname "$0")" && pwd)
cd "$here/.."
fail() { echo "::error::$1" >&2; exit 1; }

[[ "$tag" =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]] || fail "$tag is not a version tag (vX.Y.Z)"
version=${tag#v}
cmake="$(sed -n 's/^ *VERSION \([0-9.]*\)$/\1/p' CMakeLists.txt | head -1)"
[[ "$version" == "$cmake" ]] || fail "tag $tag does not match the CMake version $cmake"
awk -v v="$version" '$1 == "##" && ($2 == v || $2 == "[" v "]") { found = 1 } END { exit !found }' CHANGELOG.md || fail "CHANGELOG.md has no section '## $version'"
for file in deploy/mxl-browser-source.yaml deploy/mxl-browser-source-gpu.yaml; do
    grep -qE "image: .*/mxl-browser-source:${version//./\\.}\$" "$file" || fail "the image in $file is not version $version"
done

# The build with H.264 and H.265 is the same CEF version as the normal image.
. docker/cef-codecs/cef.env
cef="$(sed -n 's/^ARG CEF_VERSION=//p' docker/Dockerfile | head -1)"
[[ "$CEF_CODECS_URL" == *"cef_binary_${cef//+/-}_"* ]] || fail "docker/cef-codecs/cef.env is not CEF $cef"

"$here/tag-free.sh" "$image:$version" >&2
"$here/tag-free.sh" "$image:$version-codecs" >&2
printf '%s\n' "version=$version" "image=$image"
