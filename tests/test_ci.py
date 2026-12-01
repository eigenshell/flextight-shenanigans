# SPDX-License-Identifier: GPL-2.0-or-later
import re
import subprocess

from tests.conftest import ROOT, needs_cc

JOBS_BRANCH_PROTECTION_REQUIRES = {"format", "hygiene", "lint", "sanitize"}


def ci_job_names():
    workflow = (ROOT / ".forgejo" / "workflows" / "ci.yml").read_text()
    jobs = workflow.split("\njobs:\n", 1)[1]
    return set(re.findall(r"^  ([\w-]+):$", jobs, re.M))


def test_ci_keeps_every_job_branch_protection_requires():
    assert JOBS_BRANCH_PROTECTION_REQUIRES <= ci_job_names()


def makefiles():
    names = ("Makefile", "*.mk")
    return [p for n in names for p in ROOT.rglob(n)
            if "node_modules" not in p.parts]


def test_only_the_shared_atomic_rule_runs_ar():
    archive_rule = ROOT / "mk" / "archive.mk"
    runs_ar = re.compile(r"\$\(AR\)|\bar rcs\b")
    assert [p for p in makefiles()
            if p != archive_rule and runs_ar.search(p.read_text())] == []
    rule = archive_rule.read_text()
    assert "$(AR) rcs $(ARCHIVE_BUILD_DIR)/$(@F) $^" in rule
    assert "mv $(ARCHIVE_BUILD_DIR)/$(@F) $@" in rule


@needs_cc
def test_the_top_level_make_builds_libft_once_and_no_directory_again():
    r = subprocess.run(["make", "-n", "-C", str(ROOT)], capture_output=True,
                       text=True, timeout=120)
    assert r.returncode == 0, r.stderr
    commands = r.stdout.splitlines()
    assert commands.count("make -C libft") == 1
    assert [c for c in commands if re.search(r"-C (\.\./)+libft\b", c)] == []
