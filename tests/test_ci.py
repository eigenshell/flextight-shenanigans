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


def ci_job(name):
    workflow = (ROOT / ".forgejo" / "workflows" / "ci.yml").read_text()
    after_its_key = workflow.split(f"\n  {name}:\n", 1)[1]
    return re.split(r"^  [\w-]+:$", after_its_key, maxsplit=1, flags=re.M)[0]


def runner_file(name):
    return (ROOT / ".forgejo" / "runner" / name).read_text()


def yaml_value(text, key):
    found = re.search(rf"^\s*{key}: (?:&\w+ )?(.*)$", text, re.M)
    return found.group(1) if found else None


def test_the_runner_and_its_jobs_use_host_networking_for_tailnet_names():
    assert yaml_value(runner_file("compose.yml"), "network_mode") == "host"
    assert yaml_value(runner_file("config.yml"), "network") == "host"


def test_the_runner_runs_as_root_for_the_docker_socket():
    compose = runner_file("compose.yml")
    assert yaml_value(compose, "user") == '"0:0"'
    assert "- /var/run/docker.sock:/var/run/docker.sock" in compose


def test_the_format_job_pushes_its_fix_with_ci_push_token():
    format_job = ci_job("format")
    assert "token: ${{ secrets.CI_PUSH_TOKEN || github.token }}" in format_job
    assert 'push origin "HEAD:${GITHUB_REF#refs/heads/}"' in format_job


def test_sanitize_spells_out_fortify_beside_asan_and_ubsan():
    sanitize_job = ci_job("sanitize")
    assert "-D_FORTIFY_SOURCE=3" in sanitize_job
    assert "-fsanitize=address,undefined" in sanitize_job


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
