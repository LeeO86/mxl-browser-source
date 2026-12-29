#!/bin/bash
# Refuses to push over an image tag that exists (a release tag is never moved):
#   docker/tag-free.sh IMAGE:TAG [DIGEST]
# Ends with 0 when the registry says "not found", or when the tag already is DIGEST (a job that runs
# again). Everything else, also a network or login error, ends with 1.
set -euo pipefail
ref=$1
if answer="$(docker buildx imagetools inspect --format '{{.Manifest.Digest}}' "$ref" 2>&1)"; then
    if [[ -n "${2:-}" && "$answer" == "$2" ]]; then
        echo "$ref is this image already"
        exit 0
    fi
    echo "::error::$ref already exists ($answer); a release tag is never moved, use a new version"
    exit 1
elif [[ "$answer" != *"$ref: not found"* ]]; then
    echo "::error::cannot tell whether $ref exists: $answer"
    exit 1
fi
echo "$ref is free"
