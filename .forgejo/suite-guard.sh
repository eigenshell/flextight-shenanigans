#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

command_text=$(cat)
refuse() {
  echo "$1: tools/ci-local.sh runs the suites, then tools/pr.sh draft; by hand, one named test file at most" >&2
  exit 1
}
if echo "$command_text" | grep -qE '(^|[;&|(]|uv run( [^;&|]*)?|python3? -m) *pytest( |$)'; then
  echo "$command_text" | grep -qE 'tests/test_[a-z0-9_]+\.py' || refuse "pytest on the whole suite"
  ! echo "$command_text" | grep -qE 'tests/test_gpu\.py' || refuse "test_gpu is the GPU tier's"
fi
if echo "$command_text" | grep -qE '(^|[;&|(]) *make( -[sjk][0-9]*)* (test|check)( |$|[;&|)])'; then
  refuse "make test at the top level"
fi
exit 0
