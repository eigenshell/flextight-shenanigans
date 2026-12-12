#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import argparse
import json
import os
import re
import sys
import urllib.parse
import urllib.request

MARKER = "<!-- flash-budget-issue -->"
TITLE_SEARCH = "over its soft flash limit"
TITLE_PAGE_BYTES = re.compile(r"page is ([0-9]+) bytes gzipped")
LARGEST_FILES_SHOWN = 12
COMMITS_SHOWN = 30
ISSUE_PAGES_SEARCHED = 5


def is_over_soft(report):
    return report["page_bytes"] > report["page_soft_bytes"]


def decide(report, open_issue_title):
    if open_issue_title is None:
        return "open" if is_over_soft(report) else "none"
    if not is_over_soft(report):
        return "close"
    found = TITLE_PAGE_BYTES.search(open_issue_title)
    if found and int(found.group(1)) == report["page_bytes"]:
        return "none"
    return "note"


def issue_title(report):
    return (f"Pico flash: the page is {report['page_bytes']} bytes gzipped, "
            f"{TITLE_SEARCH} of {report['page_soft_bytes']}")


def numbers_table(report):
    page, soft, hard = (report["page_bytes"], report["page_soft_bytes"],
                        report["page_hard_bytes"])
    rows = [
        ("page, gzipped", page, ""),
        ("page soft limit", soft, f"over by {page - soft}"),
        ("page hard limit", hard, f"{hard - page} left before builds fail"),
        ("firmware without the page", report["firmware_bytes"],
         f"limit {report['firmware_max_bytes']}"),
        ("whole image", report["image_bytes"],
         f"OTA slot {report['slot_bytes']}"),
    ]
    lines = ["| | bytes | |", "|---|---:|---|"]
    lines += [f"| {name} | {n} | {note} |" for name, n, note in rows]
    return "\n".join(lines)


def largest_files_table(report):
    by_size = sorted(report["page_file_bytes"].items(),
                     key=lambda item: (-item[1], item[0]))
    lines = ["| file | gzipped bytes |", "|---|---:|"]
    lines += [f"| `{name}` | {n} |"
              for name, n in by_size[:LARGEST_FILES_SHOWN]]
    return "\n".join(lines)


def commit_lines(commits):
    if not commits:
        return "- (the push named no commits)"
    shown = [f"- {c['id'][:10]} {c['message'].splitlines()[0]}"
             for c in commits[:COMMITS_SHOWN]]
    if len(commits) > COMMITS_SHOWN:
        shown.append(f"- … and {len(commits) - COMMITS_SHOWN} more")
    return "\n".join(shown)


def issue_body(report, sha, commits, run_url):
    cut = report["page_bytes"] - report["page_soft_bytes"]
    margin = report["page_hard_bytes"] - report["page_soft_bytes"]
    return f"""{MARKER}
CI's `pico` job on `main` at {sha[:10]} built a page over its soft flash \
limit. Builds still pass, but the margin under the hard limit is gone. \
Opened by CI: {run_url}

## Triage

{numbers_table(report)}

The push that crossed the soft limit:
{commit_lines(commits)}

Largest page files:
{largest_files_table(report)}

## Spec

- Get the page to at most **{report['page_soft_bytes']}** bytes gzipped, \
cutting at least **{cut}** bytes, so {margin} bytes stay free under the hard \
limit.
- The limits in `sancho/pico/CMakeLists.txt` stay as they are: the firmware \
limit, the hard limit (what is left of an OTA slot) and the {margin}-byte \
margin.
- No feature goes without a decision written here.

## Plan

- [ ] Find what to cut, starting from the largest files above.
- [ ] List the cuts, each with its measured gzipped saving, adding up to at \
least {cut} bytes.
- [ ] Agree here on anything a user would notice.

## Implementation

- [ ] One PR per cut, each naming this issue.
- [ ] CI closes this issue by itself once `main` builds the page under the \
soft limit.
"""


def note_comment(report, sha, run_url):
    over = report["page_bytes"] - report["page_soft_bytes"]
    return (f"Still over at {sha[:10]}: the page is {report['page_bytes']} "
            f"bytes gzipped, {over} over the soft limit. {run_url}\n\n"
            f"{numbers_table(report)}\n")


def closing_comment(report, sha, run_url):
    under = report["page_soft_bytes"] - report["page_bytes"]
    return (f"Back under at {sha[:10]}: the page is {report['page_bytes']} "
            f"bytes gzipped, {under} under the soft limit. {run_url}\n")


class Forgejo:
    def __init__(self, api, repo, token):
        self.base = f"{api}/repos/{repo}"
        self.token = token

    def call(self, method, path, payload=None):
        data = None if payload is None else json.dumps(payload).encode()
        request = urllib.request.Request(
            self.base + path, data=data, method=method,
            headers={"Authorization": f"token {self.token}",
                     "Content-Type": "application/json",
                     "Accept": "application/json"})
        with urllib.request.urlopen(request, timeout=30) as reply:
            return json.load(reply)

    def open_budget_issue_or_none(self):
        query = urllib.parse.urlencode({"state": "open", "type": "issues",
                                        "q": TITLE_SEARCH, "limit": 50})
        for page in range(1, ISSUE_PAGES_SEARCHED + 1):
            issues = self.call("GET", f"/issues?{query}&page={page}")
            for issue in issues:
                if MARKER in (issue.get("body") or ""):
                    return issue
            if not issues:
                return None
        return None


def pushed_commits(event_path):
    if not event_path or not os.path.exists(event_path):
        return []
    with open(event_path) as event:
        return json.load(event).get("commits") or []


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("report")
    parser.add_argument("--dry-run", action="store_true")
    args = parser.parse_args()
    with open(args.report) as f:
        report = json.load(f)
    sha = os.environ.get("GITHUB_SHA", "0" * 40)
    server = os.environ.get("GITHUB_SERVER_URL", "")
    repo = os.environ.get("GITHUB_REPOSITORY", "")
    run_url = (f"{server}/{repo}/actions/runs/"
               f"{os.environ.get('GITHUB_RUN_NUMBER', '')}")
    commits = pushed_commits(os.environ.get("GITHUB_EVENT_PATH"))
    if args.dry_run:
        verdict = decide(report, None)
        print(f"flash_budget_issue.py: with no issue open: {verdict}")
        if verdict == "open":
            print(issue_title(report))
            print(issue_body(report, sha, commits, run_url))
        return
    token = os.environ.get("FORGEJO_TOKEN", "")
    if not token:
        sys.exit("flash_budget_issue.py: no FORGEJO_TOKEN: set the "
                 "ISSUETOKEN Actions secret (scope write:issue)")
    api = os.environ.get("GITHUB_API_URL") or f"{server}/api/v1"
    forgejo = Forgejo(api, repo, token)
    issue = forgejo.open_budget_issue_or_none()
    verdict = decide(report, None if issue is None else issue["title"])
    print(f"flash_budget_issue.py: {verdict}")
    if verdict == "open":
        made = forgejo.call("POST", "/issues", {
            "title": issue_title(report),
            "body": issue_body(report, sha, commits, run_url)})
        print(f"flash_budget_issue.py: opened #{made['number']}")
    elif verdict == "note":
        number = issue["number"]
        forgejo.call("POST", f"/issues/{number}/comments",
                     {"body": note_comment(report, sha, run_url)})
        forgejo.call("PATCH", f"/issues/{number}",
                     {"title": issue_title(report)})
    elif verdict == "close":
        number = issue["number"]
        forgejo.call("POST", f"/issues/{number}/comments",
                     {"body": closing_comment(report, sha, run_url)})
        forgejo.call("PATCH", f"/issues/{number}", {"state": "closed"})


if __name__ == "__main__":
    main()
