# SPDX-License-Identifier: GPL-2.0-or-later
import re

from tests.conftest import ROOT

JOBS_BRANCH_PROTECTION_REQUIRES = {"format", "hygiene", "lint", "sanitize"}


def ci_job_names():
    workflow = (ROOT / ".forgejo" / "workflows" / "ci.yml").read_text()
    jobs = workflow.split("\njobs:\n", 1)[1]
    return set(re.findall(r"^  ([\w-]+):$", jobs, re.M))


def test_ci_keeps_every_job_branch_protection_requires():
    assert JOBS_BRANCH_PROTECTION_REQUIRES <= ci_job_names()
