#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

DRAFT_PREFIX="WIP: "
range="origin/$BASE..HEAD"
bad=0

fail() {
  echo "::error::$1"
  bad=1
}

count=$(git rev-list --count --no-merges "$range")
if [ "$count" -ne 1 ]; then
  fail "$count commits in this PR, it must be one: git reset --soft origin/$BASE && git commit, then tools/pr.sh draft"
fi
commit=$(git rev-list --no-merges -1 "$range")
message=$(git log -1 --format=%B "$commit")
pr_text=$(printf '%s\n\n%s\n' "${TITLE#"$DRAFT_PREFIX"}" "$BODY")

printf '%s\n' "$message" | .forgejo/attribution.sh ||
  fail "the commit message carries a tool attribution line: amend it, then tools/pr.sh draft"
printf '%s\n' "$message" | .forgejo/message-shape.sh "commit message" ||
  fail "the commit message is too long: see above, amend it, then tools/pr.sh draft"
printf '%s\n' "$pr_text" | .forgejo/attribution.sh ||
  fail "the PR title or description carries a tool attribution line: tools/pr.sh draft"
printf '%s\n' "$pr_text" | .forgejo/message-shape.sh "PR title and description" ||
  fail "the PR title or description is too long: see above, then tools/pr.sh draft"

printf '%s\n' "$message" | .forgejo/server-name.sh text "commit message" ||
  fail "the commit message gives Forgejo a nickname: see above, amend it, then tools/pr.sh draft"
printf '%s\n' "$pr_text" | .forgejo/server-name.sh text "PR title and description" ||
  fail "the PR title or description gives Forgejo a nickname: see above, then tools/pr.sh draft"

if [ "$bad" -ne 0 ]; then exit 1; fi
echo "pr-message: ok"
