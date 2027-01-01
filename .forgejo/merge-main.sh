#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

[ "${GITHUB_EVENT_NAME:-}" = pull_request ] || exit 0
git fetch -q --no-tags --depth=2147483647 origin "+refs/heads/main:refs/remotes/origin/main" "$GITHUB_SHA"
git -c user.name=ci -c user.email=ci@localhost merge -q --no-edit origin/main || {
  echo "::error::this PR conflicts with main in $(git diff --name-only --diff-filter=U | xargs): \
git rebase origin/main, then tools/ci-local.sh and tools/pr.sh draft"
  exit 1
}
git log -1 --format="merged with main: %h %s"
