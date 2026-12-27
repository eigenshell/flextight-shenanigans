#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

DRAFT_PREFIX="WIP: "
PR_WORKFLOWS="ci pr-message"
READY_PR_WORKFLOWS="gpu"
WATCH_INTERVAL_SECONDS=30
WATCH_LIMIT_SECONDS=3600
TOKEN_FILE="$HOME/.config/forgejo/token"
URL_FILE="$HOME/.config/forgejo/url"
SCANNER_BOX_FILE="$HOME/.config/sancho/box"
SCANNER_BOX_TASKS_URL=https://localhost:8080/api/tasks
SCANNER_BOX_ASKPASS=notes/ssh-askpass.sh
TEST_BRANCH_PREFIX=test/
TRUNK=main

usage() {
  echo "usage: tools/pr.sh draft|watch|ready|test|untest" >&2
  echo "  draft  push the branch's one commit as a draft PR (opens or updates)" >&2
  echo "         a new PR only when it merges cleanly with every open PR" >&2
  echo "  watch  wait for CI on that commit (once ready, the GPU tier too); exit 0 green, 1 red" >&2
  echo "  ready  drop the draft mark, only when CI is green on that commit" >&2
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
  local title=$1 out
  api_token >/dev/null
  out=$(git push origin "HEAD:refs/for/main" \
    -o "topic=$branch" -o force-push=true \
    -o "title=$title" \
    -o "description={base64}$(git log -1 --format=%b | base64 -w0)" 2>&1) || {
    echo "$out" >&2
    die "push refused"
  }
  local number
  number=$(echo "$out" | grep -oE 'pulls/[0-9]+' | head -1 | cut -d/ -f2)
  [ -n "$number" ] || number=$(pr_number)
  git config "branch.$branch.forgejo-pr" "$number"
  set_title_and_description "$number" "$title"
  echo "PR #$number: $title"
}

api_token() {
  [ -r "$TOKEN_FILE" ] || die "no Forgejo token in $TOKEN_FILE (scope write:repository): \
pushes alone cannot change a PR's title or description"
  cat "$TOKEN_FILE"
}

set_title_and_description() {
  local number=$1 title=$2
  jq -n --arg title "$title" --arg body "$(git log -1 --format=%b)" \
    '{title: $title, body: $body}' |
    curl -sf -m 20 -X PATCH -H "Authorization: token $(api_token)" \
      -H "Content-Type: application/json" --data @- "$API/pulls/$number" \
      >/dev/null || die "PR #$number: the server refused the title and description"
}

required_checks() {
  local workflow
  for workflow in $1; do
    sed -n '/^jobs:/,$p' ".forgejo/workflows/$workflow.yml" |
      sed -nE "s#^  ([a-z_-]+):\$#$workflow / \1 (pull_request)#p"
  done
}

ci_verdict() {
  local statuses check state
  statuses=$(curl -sf -m 20 "$API/commits/$1/statuses?limit=50") || {
    echo pending
    return
  }
  while IFS= read -r check; do
    state=$(echo "$statuses" | jq -r --arg c "$check" \
      '[.[] | select(.context == $c)] | max_by(.id).status // "pending"')
    case "$state" in
      success) ;;
      pending | running | waiting | "") echo pending; return ;;
      *) echo "failed: $check"; return ;;
    esac
  done < <(required_checks "$2")
  echo green
}

local_job_of() {
  case "$1" in
    "gpu / "*) echo gpu ;;
    "ci / "*) echo "$1" | sed -E 's#^ci / ([a-z_-]+) .*#\1#' ;;
  esac
}

let_red_jobs_run_again_locally() {
  local commit=$1 statuses check state job
  statuses=$(curl -sf -m 20 "$API/commits/$commit/statuses?limit=50") || return 0
  while IFS= read -r check; do
    state=$(echo "$statuses" | jq -r --arg c "$check" \
      '[.[] | select(.context == $c)] | max_by(.id).status // "pending"')
    case "$state" in failure | error) ;; *) continue ;; esac
    job=$(local_job_of "$check")
    [ -z "$job" ] || green went-red "$job" "$commit"
  done < <(required_checks "$2")
}

remote_head() {
  curl -sf -m 20 "$API/pulls/$1" | jq -r .head.sha
}

workflows_for() {
  local title
  title=$(curl -sf -m 20 "$API/pulls/$1" | jq -r .title)
  case "$title" in
    "$DRAFT_PREFIX"*) echo "$PR_WORKFLOWS" ;;
    *) echo "$PR_WORKFLOWS $READY_PR_WORKFLOWS" ;;
  esac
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
  refuse_a_new_pr_conflicting_with_an_open_one
  refuse_a_branch_ci_local_has_not_passed
  tools/ci-image.sh runner
  push_with_title "$DRAFT_PREFIX$(git log -1 --format=%s)"
}

cmd_watch() {
  local number sha verdict workflows waited=0
  number=$(pr_number)
  sha=$(git rev-parse HEAD)
  workflows=$(workflows_for "$number")
  while :; do
    verdict=$(ci_verdict "$sha" "$workflows")
    case "$verdict" in
      green) echo "PR #$number: CI green on ${sha:0:9}"; return 0 ;;
      failed*) echo "PR #$number: CI $verdict on ${sha:0:9}"
        let_red_jobs_run_again_locally "$sha" "$workflows"
        return 1 ;;
    esac
    [ "$waited" -lt "$WATCH_LIMIT_SECONDS" ] || die "CI still pending after ${WATCH_LIMIT_SECONDS}s"
    sleep "$WATCH_INTERVAL_SECONDS"
    waited=$((waited + WATCH_INTERVAL_SECONDS))
  done
}

cmd_ready() {
  the_one_commit_over_main
  local number sha verdict
  number=$(pr_number)
  sha=$(git rev-parse HEAD)
  [ "$(remote_head "$number")" = "$sha" ] || die "PR #$number is not at HEAD: tools/pr.sh draft first"
  verdict=$(ci_verdict "$sha" "$PR_WORKFLOWS")
  [ "$verdict" = green ] || die "CI is $verdict on ${sha:0:9}: ready only when green"
  set_title_and_description "$number" "$(git log -1 --format=%s)"
  echo "PR #$number ready: tools/pr.sh watch waits for the GPU tier, then the user merges"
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
