# SPDX-License-Identifier: GPL-2.0-or-later
import importlib.util
import json
import sys

import pytest

from tests.conftest import ROOT

SCRIPT = ROOT / ".forgejo" / "flash_budget_issue.py"
SHA = "0123456789abcdef0123456789abcdef01234567"
RUN_URL = "https://forgejo.example/o/r/actions/runs/7"


def load():
    spec = importlib.util.spec_from_file_location("flash_budget_issue",
                                                  SCRIPT)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def report(page_bytes, soft=1000, hard=1100):
    return {"slot_bytes": 3000, "image_bytes": 2000 + page_bytes,
            "firmware_bytes": 2000, "firmware_max_bytes": 2100,
            "page_bytes": page_bytes, "page_soft_bytes": soft,
            "page_hard_bytes": hard,
            "page_file_bytes": {"b.js": 10, "a.js": 10, "ftweb.wasm": 900,
                                "index.html": 30}}


@pytest.mark.parametrize("page_bytes, open_title, verdict", [
    (1000, None, "none"),
    (1001, None, "open"),
    (1000, "x", "close"),
    (999, "x", "close"),
])
def test_an_issue_opens_over_the_soft_limit_and_closes_back_under(
        page_bytes, open_title, verdict):
    assert load().decide(report(page_bytes), open_title) == verdict


def test_an_open_issue_is_noted_only_when_the_page_size_changed():
    budget = load()
    title = budget.issue_title(report(1050))
    assert budget.decide(report(1050), title) == "none"
    assert budget.decide(report(1060), title) == "note"
    assert budget.decide(report(1040), title) == "note"


def test_the_issue_carries_triage_spec_plan_and_implementation():
    budget = load()
    commits = [{"id": SHA, "message": "Grow the page\n\nbody"}]
    body = budget.issue_body(report(1050), SHA, commits, RUN_URL)
    headings = [line for line in body.splitlines() if line.startswith("## ")]
    assert headings == ["## Triage", "## Spec", "## Plan", "## Implementation"]
    assert body.startswith(budget.MARKER)
    assert "0123456789 Grow the page" in body
    assert "cutting at least **50** bytes" in body
    assert "100 bytes stay free under the hard" in body
    assert RUN_URL in body


def test_the_issue_text_depends_only_on_its_inputs():
    budget = load()
    commits = [{"id": SHA, "message": "Grow"}]
    first = budget.issue_body(report(1050), SHA, commits, RUN_URL)
    assert first == budget.issue_body(report(1050), SHA, commits, RUN_URL)
    rows = [line for line in first.splitlines() if line.startswith("| `")]
    assert rows == ["| `ftweb.wasm` | 900 |", "| `index.html` | 30 |",
                    "| `a.js` | 10 |", "| `b.js` | 10 |"]


def test_a_long_push_lists_its_first_commits_and_counts_the_rest():
    budget = load()
    commits = [{"id": f"{n:040x}", "message": f"c{n}"} for n in range(35)]
    lines = budget.commit_lines(commits).splitlines()
    assert len(lines) == budget.COMMITS_SHOWN + 1
    assert lines[-1] == "- … and 5 more"


class FakeForgejo:
    def __init__(self, open_issue):
        self.open_issue = open_issue
        self.calls = []

    def open_budget_issue_or_none(self):
        return self.open_issue

    def call(self, method, path, payload=None):
        self.calls.append((method, path, payload))
        return {"number": 42}


def run_main(monkeypatch, tmp_path, page_bytes, open_issue):
    budget = load()
    fake = FakeForgejo(open_issue)
    monkeypatch.setattr(budget, "Forgejo", lambda *args: fake)
    path = tmp_path / "flash_budget.json"
    path.write_text(json.dumps(report(page_bytes)))
    event = tmp_path / "event.json"
    event.write_text(json.dumps({"commits": [{"id": SHA, "message": "m"}]}))
    monkeypatch.setenv("FORGEJO_TOKEN", "t")
    monkeypatch.setenv("GITHUB_SHA", SHA)
    monkeypatch.setenv("GITHUB_EVENT_PATH", str(event))
    monkeypatch.setattr(sys, "argv", ["flash_budget_issue.py", str(path)])
    budget.main()
    return budget, fake.calls


def test_crossing_the_soft_limit_opens_one_issue(monkeypatch, tmp_path):
    budget, calls = run_main(monkeypatch, tmp_path, 1050, None)
    [(method, path, payload)] = calls
    assert (method, path) == ("POST", "/issues")
    assert payload["title"] == budget.issue_title(report(1050))
    assert "## Triage" in payload["body"]


def test_growing_further_comments_and_retitles(monkeypatch, tmp_path):
    title = load().issue_title(report(1050))
    _, calls = run_main(monkeypatch, tmp_path, 1060,
                        {"number": 9, "title": title})
    assert [(m, p) for m, p, _ in calls] == [
        ("POST", "/issues/9/comments"), ("PATCH", "/issues/9")]
    assert "1060 bytes gzipped" in calls[1][2]["title"]


def test_getting_back_under_closes_the_issue(monkeypatch, tmp_path):
    _, calls = run_main(monkeypatch, tmp_path, 990,
                        {"number": 9, "title": "x"})
    assert [(m, p) for m, p, _ in calls] == [
        ("POST", "/issues/9/comments"), ("PATCH", "/issues/9")]
    assert calls[1][2] == {"state": "closed"}
    assert "10 under the soft limit" in calls[0][2]["body"]


def test_an_unchanged_page_over_the_limit_makes_no_noise(monkeypatch,
                                                         tmp_path):
    title = load().issue_title(report(1050))
    _, calls = run_main(monkeypatch, tmp_path, 1050,
                        {"number": 9, "title": title})
    assert calls == []
