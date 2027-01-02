#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

DRAFT_PREFIX="WIP: "
WATCH_INTERVAL_SECONDS=30
WATCH_LIMIT_SECONDS=3600
TOKEN_FILE="$HOME/.config/forgejo/token"
URL_FILE="$HOME/.config/forgejo/url"
SCANNER_BOX_FILE="$HOME/.config/sancho/box"
SCANNER_BOX_TASKS_URL=https://localhost:8080/api/tasks
SCANNER_BOX_ASKPASS=notes/ssh-askpass.sh
TEST_BRANCH_PREFIX=test/
TRUNK=main
WORKFLOW=.forgejo/workflows/ci.yml

usage() {
  echo "usage: tools/pr.sh draft|watch|ready|test|untest" >&2
  echo "  draft  push the branch's one commit as a draft PR (opens or updates)" >&2
  echo "         a new PR only when it merges cleanly with every open PR" >&2
  echo "  watch  wait for Forgejo's round on a ready PR; exit 0 green, 1 red, and name the red jobs" >&2
  echo "  ready  drop the draft mark and assign the PR to its author, which starts that round:" >&2
  echo "         every job, once a commit, on the PR merged with $TRUNK" >&2
  echo "  test   push HEAD as $TEST_BRANCH_PREFIX<branch> and deploy it to the scanner box (idle only)" >&2
  echo "  untest deploy $TRUNK to the scanner box again and delete $TEST_BRANCH_PREFIX<branch>" >&2
  exit 2
}

green() {
  env -u CI -u FT_GREEN_LEDGER "$(dirname "$0")/green.sh" "$@"
}

die() {
  echo "pr.sh: $*" >&2
  exit 1
}

[ -r "$URL_FILE" ] || die "no Forgejo address in $URL_FILE: \
echo https://git.<tailnet>.ts.net > $URL_FILE"
repo_path=$(git remote get-url origin | sed -E 's#^[a-z+]+://[^/]+/##; s#^[^@]+@[^:]+:##; s#\.git$##')
API="$(cat "$URL_FILE")/api/v1/repos/$repo_path"

branch=$(git symbolic-ref --short HEAD)
[ "$branch" != main ] || die "on main: branch first"

the_one_commit_over_main() {
  git fetch -q origin main
  local count
  count=$(git rev-list --count --no-merges origin/main..HEAD)
  [ "$count" -eq 1 ] || die "$count commits over origin/main, a PR is one: \
git reset --soft origin/main && git commit, then tools/pr.sh draft"
  git diff --quiet HEAD || die "uncommitted changes: amend them in first"
}

pr_number() {
  git config "branch.$branch.forgejo-pr" || die "no PR for $branch yet: tools/pr.sh draft"
}

push_with_title() {
  local title=$1 out number head=""
  api_token >/dev/null
  if number=$(git config "branch.$branch.forgejo-pr"); then
    head=$(curl -sf -m 20 "$API/pulls/$number" | jq -r 'select(.state == "open").head.sha')
  fi
  [ "$head" != "$(git rev-parse HEAD)" ] || die "PR #$number is already at HEAD"
  [ -z "$head" ] || change_pr "$number" "$title" "[]"
  out=$(git push origin "HEAD:refs/for/main" \
    -o "topic=$branch" -o force-push=true \
    -o "title=$title" \
    -o "description={base64}$(git log -1 --format=%b | base64 -w0)" 2>&1) || {
    echo "$out" >&2
    die "push refused"
  }
  number=$(echo "$out" | grep -oE 'pulls/[0-9]+' | head -1 | cut -d/ -f2)
  [ -n "$number" ] || number=$(pr_number)
  git config "branch.$branch.forgejo-pr" "$number"
  echo "PR #$number: $title"
}

api_token() {
  [ -r "$TOKEN_FILE" ] || die "no Forgejo token in $TOKEN_FILE (scope write:repository): \
pushes alone cannot change a PR's title or description"
  cat "$TOKEN_FILE"
}

change_pr() {
  local number=$1 title=$2 assignees=$3
  jq -n --arg title "$title" --arg body "$(git log -1 --format=%b)" --argjson assignees "$assignees" \
    '{title: $title, body: $body, assignees: $assignees}' |
    curl -sf -m 20 -X PATCH -H "Authorization: token $(api_token)" \
      -H "Content-Type: application/json" --data @- "$API/pulls/$number" \
      >/dev/null || die "PR #$number: the server refused the title and description"
}

refuse_a_text_forgejo_should_not_show() {
  BASE=main TITLE=$(git log -1 --format=%s) BODY=$(git log -1 --format=%b) .forgejo/pr-message.sh ||
    die "the text check is red, nothing was pushed or changed on Forgejo"
}

jobs_of_the_round() {
  sed '1,/^jobs:/d' "$WORKFLOW" | sed -nE "s#^  ([a-z-]+):\$#ci / \1 (pull_request)#p"
}

parts_of() {
  sed -n "/^  $1:\$/,/^  [a-z-]*:\$/s#.*run: tools/suite.sh ##p" "$WORKFLOW"
}

state_of_each_job() {
  curl -sf -m 20 "$API/commits/$1/status?limit=50" | jq -r --arg jobs "$(jobs_of_the_round)" '
    (.statuses // [] | map({(.context): .}) | add // {}) as $now
    | $jobs | split("\n")[]
    | ($now[.].status // "pending") as $status
    | if $now[.].description == "Has been skipped" then "pending" else $status end
      + " " + sub("^ci / (?<job>[a-z-]+) .*"; .job)' || echo pending
}

remote_head() {
  curl -sf -m 20 "$API/pulls/$1" | jq -r .head.sha
}

local_branch_of() {
  git config --get-regexp '^branch\..*\.forgejo-pr$' |
    awk -v n="$1" '$2 == n { sub(/^branch\./, "", $1); sub(/\.forgejo-pr$/, "", $1); print $1 }'
}

head_of_pr() {
  git fetch -q origin "refs/pull/$1/head" 2>/dev/null || return 1
  git rev-parse FETCH_HEAD
}

files_conflicting_with() {
  local merge status=0
  merge=$(git merge-tree --write-tree --name-only --no-messages HEAD "$1") || status=$?
  [ "$status" -le 1 ] || return 2
  echo "$merge" | tail -n +2
  return "$status"
}

refuse_a_new_pr_conflicting_with_an_open_one() {
  git config "branch.$branch.forgejo-pr" >/dev/null && return 0
  local open_prs number title head conflicts status home
  open_prs=$(curl -sf -m 20 "$API/pulls?state=open&limit=50" |
    jq -r '.[] | "\(.number)\t\(.title)"') || die "cannot list the open PRs"
  while IFS=$'\t' read -r number title; do
    [ -n "$number" ] || continue
    head=$(head_of_pr "$number") ||
      die "cannot fetch PR #$number ($title) from origin (refs/pull/$number/head), \
so cannot tell whether this work conflicts with it: check origin, then tools/pr.sh draft"
    status=0
    conflicts=$(files_conflicting_with "$head") || status=$?
    [ "$status" -ne 2 ] || die "PR #$number ($title): git merge-tree failed on its head ${head:0:9}"
    [ "$status" -eq 1 ] || continue
    home=$(local_branch_of "$number")
    die "this work conflicts with PR #$number ($title) in:
$conflicts
wait until that PR merges, then git rebase origin/main and tools/pr.sh draft; \
or, if it is the same topic, git checkout ${home:-the branch of PR $number}, amend this change in, tools/pr.sh draft"
  done <<<"$open_prs"
}

refuse_a_branch_ci_local_has_not_passed() {
  green has "every job" ||
    die "CI has not passed locally on this branch: tools/ci-local.sh, then tools/pr.sh draft"
}

cmd_draft() {
  the_one_commit_over_main
  refuse_a_text_forgejo_should_not_show
  refuse_a_new_pr_conflicting_with_an_open_one
  refuse_a_branch_ci_local_has_not_passed
  tools/ci-image.sh runner
  push_with_title "$DRAFT_PREFIX$(git log -1 --format=%s)"
}

cmd_watch() {
  local number sha states red job part waited=0
  number=$(pr_number)
  sha=$(git rev-parse HEAD)
  [[ "$(curl -sf -m 20 "$API/pulls/$number" | jq -r .title)" != "$DRAFT_PREFIX"* ]] ||
    die "PR #$number is a draft, Forgejo runs nothing on it: tools/pr.sh ready"
  while :; do
    states=$(state_of_each_job "$sha")
    if ! grep -q '^pending' <<<"$states"; then
      red=$(sed -n '/^success /!s/^[a-z]* //p' <<<"$states" | xargs)
      [ -n "$red" ] || { echo "PR #$number: every job green on ${sha:0:9} merged with $TRUNK: the user merges"; return 0; }
      echo "PR #$number: red on ${sha:0:9}: $red; tools/ci-local.sh runs these again"
      for job in $red; do
        for part in $(parts_of "$job"); do green went-red "$part"; done
      done
      return 1
    fi
    [ "$waited" -lt "$WATCH_LIMIT_SECONDS" ] || die "round still not over after ${WATCH_LIMIT_SECONDS}s"
    sleep "$WATCH_INTERVAL_SECONDS"
    waited=$((waited + WATCH_INTERVAL_SECONDS))
  done
}

cmd_ready() {
  the_one_commit_over_main
  refuse_a_text_forgejo_should_not_show
  local number sha
  number=$(pr_number)
  sha=$(git rev-parse HEAD)
  [ "$(remote_head "$number")" = "$sha" ] || die "PR #$number is not at HEAD: tools/pr.sh draft first"
  refuse_a_branch_ci_local_has_not_passed
  change_pr "$number" "$(git log -1 --format=%s)" \
    "$(curl -sf -m 20 "$API/pulls/$number" | jq -c '[.user.login]')"
  echo "PR #$number ready: Forgejo runs every job on it merged with $TRUNK; tools/pr.sh watch, then the user merges when it is green"
}

scanner_box() {
  [ -r "$SCANNER_BOX_FILE" ] || die "no scanner box in $SCANNER_BOX_FILE: \
echo root@<box address> > $SCANNER_BOX_FILE"
  cat "$SCANNER_BOX_FILE"
}

on_box() {
  local root box
  box=$(scanner_box) || exit 1
  root=$(dirname "$(git rev-parse --path-format=absolute --git-common-dir)")
  if [ -x "$root/$SCANNER_BOX_ASKPASS" ]; then
    SSH_ASKPASS="$root/$SCANNER_BOX_ASKPASS" SSH_ASKPASS_REQUIRE=force DISPLAY="${DISPLAY:-:0}" \
      ssh -o ConnectTimeout=10 "$box" "$@"
  else
    ssh -o ConnectTimeout=10 "$box" "$@"
  fi
}

box_idle_or_die() {
  local tasks
  tasks=$(on_box "curl -sk -m 10 $SCANNER_BOX_TASKS_URL") || die "scanner box $(scanner_box) unreachable"
  [ "$(echo "$tasks" | jq '.tasks | length')" = 0 ] ||
    die "scanner box busy (tasks running, maybe a user mid-review): try again when /api/tasks is empty"
}

cmd_test() {
  git diff --quiet HEAD || die "uncommitted changes: commit them first"
  local ref="$TEST_BRANCH_PREFIX$branch"
  box_idle_or_die
  git push -q -f origin "HEAD:refs/heads/$ref" || die "push of $ref refused"
  on_box "ft-update $ref" | tail -1
  echo "$ref live on $(scanner_box); autodeploy paused until tools/pr.sh untest"
}

cmd_untest() {
  local ref="$TEST_BRANCH_PREFIX$branch"
  box_idle_or_die
  on_box "ft-update $TRUNK" | tail -1
  git push -q origin --delete "$ref" 2>/dev/null || true
  echo "$TRUNK live on $(scanner_box); $ref deleted"
}

case "${1:-}" in
  draft) cmd_draft ;;
  watch) cmd_watch ;;
  ready) cmd_ready ;;
  test) cmd_test ;;
  untest) cmd_untest ;;
  *) usage ;;
esac
