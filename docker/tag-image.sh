#!/bin/bash
# Tags images that were pushed by digest: all or, when one tag exists already, none:
#   docker/tag-image.sh IMAGE TAG DIGEST [TAG DIGEST]...
set -euo pipefail
image=$1
shift
here=$(cd "$(dirname "$0")" && pwd)
pairs=("$@")
for ((i = 0; i < ${#pairs[@]}; i += 2)); do
    "$here/tag-free.sh" "$image:${pairs[i]}" "${pairs[i + 1]}"
done
for ((i = 0; i < ${#pairs[@]}; i += 2)); do
    docker buildx imagetools create -t "$image:${pairs[i]}" "$image@${pairs[i + 1]}"
    now="$(docker buildx imagetools inspect --format '{{.Manifest.Digest}}' "$image:${pairs[i]}")"
    [[ "$now" == "${pairs[i + 1]}" ]] || { echo "::error::$image:${pairs[i]} is $now, not ${pairs[i + 1]}"; exit 1; }
    echo "$image:${pairs[i]} is $now"
done
