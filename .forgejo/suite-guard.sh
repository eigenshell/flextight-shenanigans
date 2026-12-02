#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

command_text=$(cat)
refuse() {
  echo "$1: the suites run in CI. tools/pr.sh draft, then tools/pr.sh watch (once the PR is ready it waits for the GPU tier too); locally, one named test file at most" >&2
  exit 1
}
if echo "$command_text" | grep -qE '(^|[;&|(]|uv run( [^;&|]*)?|python3? -m) *pytest( |$)'; then
  echo "$command_text" | grep -qE 'tests/test_[a-z0-9_]+\.py' || refuse "pytest on the whole suite"
  ! echo "$command_text" | grep -qE 'tests/test_(page|gpu)\.py' || refuse "test_page and test_gpu are the GPU tier's"
fi
if echo "$command_text" | grep -qE '(^|[;&|(]) *make( -[sjk][0-9]*)* (test|check)( |$|[;&|)])'; then
  refuse "make test at the top level"
fi
exit 0
