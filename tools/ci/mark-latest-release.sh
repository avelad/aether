#!/usr/bin/env bash
# Points GitHub's "latest" release at the newest one a device can update from:
# the newest system or co-processor release that carries update.txt.
#
# Devices ask for releases/latest/download/update.txt (OS_UPDATE_RELEASES), and
# GitHub gives "latest" to every release as it is created: an app's, which never
# has that file, or a system one whose images are still being built. Either way
# the device gets a 404. The workflows run this after release-please and again
# once a release's files are attached (docs/RELEASES.md §3).
#
#   GH_TOKEN=... tools/ci/mark-latest-release.sh [--dry-run]
set -euo pipefail

repo=${GITHUB_REPOSITORY:-avelad/aether}

# update.txt is uploaded beside the images, so "uploaded" is checked on every
# asset: one still in flight means the release is not ready.
tag=$(gh api --paginate "repos/$repo/releases?per_page=100" | jq -rs '
  [ add[]
    | select(.draft or .prerelease | not)
    | select(.tag_name | test("^(aether|coproc)-v"))
    | select(any(.assets[]; .name == "update.txt"))
    | select(all(.assets[]; .state == "uploaded")) ]
  | sort_by(.published_at) | last | .tag_name // empty')
if [ -z "$tag" ]; then
  echo "No release carries update.txt yet."
  exit 0
fi

now=$(gh api "repos/$repo/releases/latest" --jq .tag_name)
if [ "$now" = "$tag" ]; then
  echo "Latest is already $tag"
elif [ "${1:-}" = --dry-run ]; then
  echo "Latest is $now, would become $tag"
else
  gh release edit "$tag" --repo "$repo" --latest
  echo "Latest was $now, is now $tag"
fi
