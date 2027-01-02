# SPDX-License-Identifier: GPL-2.0-or-later
import fcntl
import http.server
import json
import os
import re
import shutil
import subprocess
import sys
import threading
import time
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
from pathlib import Path

import pytest

from tests.conftest import ROOT, needs_cc, run_make


WORKFLOW = (ROOT / ".forgejo" / "workflows" / "ci.yml").read_text()
PARTS_BY_JOB = {
    job: parts.split() for job, parts in re.findall(
        r"^  ([\w-]+):\n(?:(?:    .*)?\n)*?        run: tools/suite.sh (.*)$",
        WORKFLOW.split("\njobs:\n")[1], re.M)}
SUITE_PARTS = {
    name: parts.split() for name, parts in re.findall(
        r'^(LOCAL_PARTS|FORGEJO_ONLY_PARTS)="(.*)"$',
        (ROOT / "tools" / "suite.sh").read_text(), re.M)}


def runner_file(name):
    return (ROOT / ".forgejo" / "runner" / name).read_text()


def yaml_value(text, key):
    found = re.search(rf"^\s*{key}: (?:&\w+ )?(.*)$", text, re.M)
    return found.group(1) if found else None


RUNNER_MODES = ("day", "task-hours")


def test_the_homelab_s_task_hours_get_one_job_of_2_gb_at_most():
    config = runner_file("config.task-hours.yml")
    assert yaml_value(config, "capacity") == "1"
    assert "--memory=2g --memory-swap=2g " in yaml_value(config, "options")


def test_every_mode_gives_its_jobs_the_igpu_and_lets_running_jobs_finish():
    for mode in RUNNER_MODES:
        config = runner_file(f"config.{mode}.yml")
        assert "--device=/dev/dri/renderD128" in yaml_value(config, "options")
        assert yaml_value(config, "shutdown_timeout") == "30m", mode


def test_no_workflow_needs_github_com_to_start_a_job():
    for workflow in (ROOT / ".forgejo" / "workflows").glob("*.yml"):
        text = workflow.read_text()
        assert not re.search(r"^\s*(- )?uses:", text, re.M), workflow.name
        assert "run: ft-checkout" in text, workflow.name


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
    built = run_make("-C", ROOT / "libft")
    assert built.returncode == 0, built.stdout + built.stderr
    r = subprocess.run(["make", "-n", "-C", str(ROOT)], capture_output=True,
                       text=True, timeout=120)
    assert r.returncode == 0, r.stderr
    commands = r.stdout.splitlines()
    assert commands.count("make -C libft") == 1
    assert [c for c in commands if re.search(r"-C (\.\./)+libft\b", c)] == []


@pytest.mark.parametrize("command, refused", [
    ("uv run --extra test pytest -n 2", True),
    ("python3 -m pytest", True),
    ("uv run --extra test pytest tests/test_gpu.py", True),
    ("make -s test", True),
    ("cd sancho && make check", True),
    ("uv run --extra test pytest -q tests/test_ci.py", False),
    ("make -C libft test", False),
    ("grep -n pytest pyproject.toml", False),
])
def test_agents_leave_the_suites_to_ci(command, refused):
    guard = subprocess.run([str(ROOT / ".forgejo" / "suite-guard.sh")],
                           input=command, capture_output=True, text=True)
    assert (guard.returncode != 0) == refused, guard.stderr
    if refused:
        assert "tools/ci-local.sh" in guard.stderr


CODENAME_CHECKED_AS_USERS_SEE_IT = [
    ("README.md", "# Sancho\n", True),
    ("sancho/README.md", "Runs the\nscanner. Quixote reads it.\n", True),
    ("FEATURES.md", "| Wi-Fi | Sancho's access point |\n", True),
    ("README.md", "Build with `make -C sancho/posix`.\n", False),
    ("README.md", "See [Linux](sancho/posix/README.md).\n", False),
    ("README.md", "Copy `sancho/x` and\n`quixote/y` over.\n", False),
    ("README.md", "Build:\n\n    make -C sancho\n    cp quixote x\n", False),
    ("README.md", "1. Build:\n\n       make -C sancho\n", False),
    ("README.md", "```\nmake -C sancho\n```\n", False),
    ("GLOSSARY.md", "**Sancho**: the scan server's codename\n", False),
    ("sancho/pico/CMakeLists.txt", 'add(x\n  USB_PRODUCT="Sancho"\n)\n', True),
    ("sancho/posix/Makefile", "CFLAGS += -DNAME=\\\"quixote\\\"\n", True),
    ("sancho/Makefile", "all: libsancho.a\n", False),
    ("tools/site/hub.html", "<title>Sancho demo</title>\n", True),
    ("quixote/www/view.css", ".a::after { content: 'Quixote' }\n", True),
    ("quixote/www/x.js", 'const sanchoSay = say("scanner:state");\n', False),
]
OLD_APP_NAME_CHECKED_AS_USERS_SEE_IT = [
    ("quixote/www/index.html", "<title>Flextight</title>\n", True),
    ("quixote/www/index.html", "<nav><b>FLEXTIGHT</b></nav>\n", True),
    ("quixote/www/x.js", 'say("Flex Tight is ready");\n', True),
    ("libft/codec/x.c", 'const char* by = "flextight-shenanigans";\n', True),
    ("libft/codec/x.c", 'const char* by = "Flextight";\n', True),
    ("sancho/posix/x.service", "Description=FlexTight server\n", True),
    ("README.md", "# Flextight SCSI Scanner Software\n", True),
    ("README.md", "Flextight scans with a Flextight Precision II.\n", True),
    ("README.md", "It drives a Flextight Precision II.\n", False),
    ("libft/core/x.c", 'const char* m = "Flextight Precision II";\n', False),
    ("sancho/x.c", 'const char* id = "Imacon  FlexTight II    M333";\n',
     False),
    ("tools/site/hub.html", '"Imacon", "Flextight" are trademarks\n', False),
    ("quixote/engine/qx_library.h", '#define F "flextight-library"\n', False),
    ("quixote/engine/other.c", 'say("flextight-library");\n', True),
    ("libft/test/x.c", 'const char* info = "Flextight";\n', False),
]


@pytest.mark.parametrize("path, text, refused",
                         CODENAME_CHECKED_AS_USERS_SEE_IT +
                         OLD_APP_NAME_CHECKED_AS_USERS_SEE_IT)
def test_no_codename_or_old_app_name_reaches_what_users_see(tmp_path, path, text, refused):
    subprocess.run(["git", "init", "-q"], cwd=tmp_path, check=True)
    (tmp_path / path).parent.mkdir(parents=True, exist_ok=True)
    (tmp_path / path).write_text(text)
    subprocess.run(["git", "add", path], cwd=tmp_path, check=True)
    check = subprocess.run(
        ["python3", str(ROOT / ".forgejo" / "codenames.py")],
        cwd=tmp_path, capture_output=True, text=True)
    assert (check.returncode != 0) == refused, check.stdout + check.stderr


needs_jq = pytest.mark.skipif(
    shutil.which("jq") is None and os.environ.get("CI") != "true",
    reason="tools/pr.sh needs jq")
SHARED_FILE_LINES = [f"line {n}\n" for n in range(1, 11)]
OTHER_PR_NUMBER = 7
UNFETCHABLE_PR_NUMBER = 8


def git(cwd, *args):
    return subprocess.run(["git", *args], cwd=cwd, check=True,
                          capture_output=True, text=True).stdout.strip()


def commit_shared_file(cwd, changed_line, text, message):
    lines = list(SHARED_FILE_LINES)
    lines[changed_line] = text
    (cwd / "shared.txt").write_text("".join(lines))
    git(cwd, "commit", "-qam", message)
    return git(cwd, "rev-parse", "HEAD")


def forgejo_answering(open_pull_requests, statuses=(), log=os.devnull):
    class Forgejo(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            answer = []
            if "/pulls?state=open" in self.path:
                answer = open_pull_requests
            if "/files?" in self.path and "page=1" in self.path:
                answer = [{"filename": "shared.txt"}]
            if "/status?" in self.path:
                answer = {"statuses": statuses}
            if self.path.endswith(f"/pulls/{OTHER_PR_NUMBER}"):
                answer = open_pull_requests[0]
            body = json.dumps(answer).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_PATCH(self):
            sent = self.rfile.read(int(self.headers["Content-Length"]))
            with open(log, "a") as changes:
                changes.write(json.dumps(json.loads(sent)) + "\n")
            self.do_GET()

        def log_message(self, *args):
            pass
    return Forgejo


@contextmanager
def forgejo_serving(*answers):
    with http.server.ThreadingHTTPServer(
            ("127.0.0.1", 0), forgejo_answering(*answers)) as server:
        threading.Thread(target=server.serve_forever, args=(0.01,),
                         daemon=True).start()
        yield "http://127.0.0.1:%d" % server.server_port
        server.shutdown()


def copy_text_check_to(repo):
    (repo / ".forgejo").mkdir(exist_ok=True)
    for name in ("pr-message.sh", "attribution.sh", "message-shape.sh",
                 "server-name.sh"):
        shutil.copy(ROOT / ".forgejo" / name, repo / ".forgejo" / name)


def draft_beside_another_pr(tmp_path, other_line, my_line, open_numbers):
    origin, work = tmp_path / "origin.git", tmp_path / "work"
    git(tmp_path, "init", "-q", "--bare", "-b", "main", str(origin))
    git(tmp_path, "clone", "-q", str(origin), str(work))
    (work / "shared.txt").write_text("".join(SHARED_FILE_LINES))
    git(work, "add", "shared.txt")
    git(work, "commit", "-qm", "main")
    git(work, "push", "-q", "origin", "HEAD:main")
    git(work, "checkout", "-qb", "other")
    other_head = commit_shared_file(work, other_line, "theirs\n", "other")
    git(work, "push", "-q", "origin",
        f"{other_head}:refs/pull/{OTHER_PR_NUMBER}/head")
    git(work, "checkout", "-qb", "mine", "main")
    commit_shared_file(work, my_line, "mine\n", "mine")
    copy_text_check_to(work)
    config = tmp_path / "home" / ".config" / "forgejo"
    config.mkdir(parents=True)
    (config / "token").write_text("token\n")
    pulls = [{"number": n, "title": f"PR {n}"} for n in open_numbers]
    with forgejo_serving(pulls) as url:
        (config / "url").write_text(url + "\n")
        return subprocess.run(
            ["bash", str(ROOT / "tools" / "pr.sh"), "draft"], cwd=work,
            capture_output=True, text=True, timeout=60,
            env={**os.environ, "HOME": str(tmp_path / "home")})


@pytest.fixture
def git_identity(monkeypatch):
    for role in ("AUTHOR", "COMMITTER"):
        monkeypatch.setenv(f"GIT_{role}_NAME", "t")
        monkeypatch.setenv(f"GIT_{role}_EMAIL", "t@example.com")


@needs_jq
def test_draft_goes_ahead_beside_a_pr_changing_the_same_file_cleanly(
        tmp_path, git_identity):
    r = draft_beside_another_pr(tmp_path, 0, 9, [OTHER_PR_NUMBER])
    assert "CI has not passed locally" in r.stderr, r.stderr


@needs_jq
def test_draft_refuses_a_pr_that_conflicts_with_an_open_one(
        tmp_path, git_identity):
    r = draft_beside_another_pr(tmp_path, 0, 0, [OTHER_PR_NUMBER])
    assert r.returncode == 1
    assert f"conflicts with PR #{OTHER_PR_NUMBER}" in r.stderr, r.stderr
    assert "shared.txt" in r.stderr
    assert "CI has not passed locally" not in r.stderr


@needs_jq
def test_draft_refuses_when_an_open_pr_s_head_cannot_be_fetched(
        tmp_path, git_identity):
    r = draft_beside_another_pr(tmp_path, 0, 9,
                                [OTHER_PR_NUMBER, UNFETCHABLE_PR_NUMBER])
    assert r.returncode == 1
    assert f"cannot fetch PR #{UNFETCHABLE_PR_NUMBER}" in r.stderr, r.stderr
    assert "CI has not passed locally" not in r.stderr


def pr_sh(tmp_path, action, statuses=(), passed_locally=True, pr_title="mine",
          message="mine", pushed=True):
    repo = repo_with_one_commit(tmp_path)
    shutil.copytree(ROOT / ".forgejo" / "workflows",
                    repo / ".forgejo" / "workflows")
    copy_text_check_to(repo)
    (repo / "tools").mkdir()
    (repo / "tools" / "ci-image.sh").symlink_to(shutil.which("true"))
    origin, log = tmp_path / "origin.git", tmp_path / "log"
    log.write_text("")
    git(tmp_path, "init", "-q", "--bare", str(origin))
    git(origin, "config", "receive.advertisePushOptions", "true")
    git(repo, "remote", "add", "origin", str(origin))
    git(repo, "push", "-q", "origin", "HEAD:main")
    told = origin / "hooks" / "post-receive"
    told.parent.mkdir(exist_ok=True)
    told.write_text(f"#!/bin/sh\necho push >>'{log}'\n")
    told.chmod(0o755)
    git(repo, "checkout", "-qb", BRANCH)
    git(repo, "commit", "-q", "--allow-empty", "-m", message)
    git(repo, "config", f"branch.{BRANCH}.forgejo-pr", str(OTHER_PR_NUMBER))
    if passed_locally:
        for name in ("job page", "job lint", "pytest a", "every job"):
            green(repo, "record", name)
    config = tmp_path / ".config" / "forgejo"
    config.mkdir(parents=True)
    (config / "token").write_text("token\n")
    head = git(repo, "rev-parse", "HEAD" if pushed else "HEAD~")
    pull = {"title": pr_title, "state": "open", "head": {"sha": head},
            "user": {"login": "author"}}
    with forgejo_serving([pull], statuses, log) as url:
        (config / "url").write_text(url + "\n")
        done = subprocess.run(
            ["bash", str(ROOT / "tools" / "pr.sh"), action], cwd=repo,
            capture_output=True, text=True, timeout=20,
            env={**outside_ci(), "HOME": str(tmp_path)})
    done.changes = [line if line == "push" else json.loads(line)
                    for line in log.read_text().splitlines()]
    return done


@needs_jq
@pytest.mark.parametrize("action", ["draft", "ready"])
def test_a_red_text_check_leaves_forgejo_untouched(
        tmp_path, git_identity, action):
    r = pr_sh(tmp_path, action, message="long " * 20, pushed=action == "ready")
    assert r.returncode == 1 and "the commit message is too long" in r.stdout
    assert r.changes == []


@needs_jq
def test_draft_marks_the_pr_a_draft_before_the_push_forgejo_would_test(
        tmp_path, git_identity):
    r = pr_sh(tmp_path, "draft", pushed=False)
    assert r.returncode == 0, r.stdout + r.stderr
    assert r.changes == [
        {"title": "WIP: mine", "body": "", "assignees": []}, "push"]


@needs_jq
@pytest.mark.parametrize("passed_locally", [True, False])
def test_ready_assigns_the_pr_which_starts_forgejo_s_round(
        tmp_path, git_identity, passed_locally):
    r = pr_sh(tmp_path, "ready", pr_title="WIP: mine",
              passed_locally=passed_locally)
    assert ("CI has not passed locally" in r.stderr) != passed_locally
    assert r.changes == passed_locally * [
        {"title": "mine", "body": "", "assignees": ["author"]}]


def round_with(**ended):
    return [{"context": f"ci / {job} (pull_request)",
             "status": ended.get(job, "success"), "description": ""}
            for job in PARTS_BY_JOB]


@needs_jq
def test_watch_is_green_when_every_job_of_the_round_is(tmp_path, git_identity):
    r = pr_sh(tmp_path, "watch", round_with())
    assert r.returncode == 0 and "every job green" in r.stdout, r.stderr


@needs_jq
def test_watch_names_the_red_jobs_and_lets_them_run_again_locally(
        tmp_path, git_identity):
    r = pr_sh(tmp_path, "watch", round_with(quick="failure", builds="failure"))
    assert r.returncode == 1 and ": quick builds;" in r.stdout, r.stdout + r.stderr
    ledger = green(tmp_path / "repo", "ledger").stdout.strip()
    assert Path(ledger).read_text().splitlines() == ["job page"]


@needs_jq
@pytest.mark.parametrize("last_job", [
    {"status": "pending", "description": "Has started running"},
    {"status": "success", "description": "Has been skipped"}, None])
def test_watch_waits_for_a_job_that_has_not_run(
        tmp_path, git_identity, monkeypatch, last_job):
    asleep = tmp_path / "asleep"
    monkeypatch.setenv("BASH_FUNC_sleep%%", f"() {{ touch '{asleep}'; exit 9; }}")
    *others, last = round_with(quick="failure")
    r = pr_sh(tmp_path, "watch",
              others + ([{**last, **last_job}] if last_job else []))
    assert r.returncode == 9 and asleep.exists(), r.stdout + r.stderr


@needs_jq
def test_watch_says_that_nothing_runs_on_a_draft(tmp_path, git_identity):
    r = pr_sh(tmp_path, "watch", round_with(), pr_title="WIP: mine")
    assert r.returncode == 1 and "is a draft" in r.stderr


def merge_main_into_a_pr(tmp_path, main_line, event="pull_request"):
    origin, work, job = (tmp_path / d for d in ("origin", "work", "job"))
    git(tmp_path, "init", "-q", "-b", "main", str(origin))
    git(origin, "config", "uploadpack.allowAnySHA1InWant", "true")
    (origin / "shared.txt").write_text("".join(SHARED_FILE_LINES))
    git(origin, "add", "shared.txt")
    git(origin, "commit", "-qm", "before")
    git(origin, "checkout", "-qb", "pr")
    head = commit_shared_file(origin, 0, "the PR's\n", "pr")
    git(origin, "checkout", "-q", "main")
    commit_shared_file(origin, main_line, "main's\n", "main moved")
    git(tmp_path, "init", "-q", str(job))
    git(job, "remote", "add", "origin", f"file://{origin}")
    git(job, "fetch", "-q", "--depth=1", "origin", head)
    git(job, "checkout", "-q", "--detach", head)
    return subprocess.run(
        [str(ROOT / ".forgejo" / "merge-main.sh")], cwd=job,
        capture_output=True, text=True,
        env={**os.environ, "GITHUB_EVENT_NAME": event, "GITHUB_SHA": head}
    ), (job / "shared.txt").read_text()


@pytest.mark.parametrize("event, tested_with_main", [
    ("pull_request", True), ("push", False), ("workflow_dispatch", False)])
def test_a_pr_is_tested_merged_with_the_main_of_now(
        tmp_path, git_identity, event, tested_with_main):
    r, tested = merge_main_into_a_pr(tmp_path, 9, event)
    assert r.returncode == 0, r.stdout + r.stderr
    assert "the PR's" in tested and ("main's" in tested) == tested_with_main


def test_a_pr_that_conflicts_with_main_is_red_and_says_so(
        tmp_path, git_identity):
    r, _ = merge_main_into_a_pr(tmp_path, 0)
    assert r.returncode == 1
    assert "::error::this PR conflicts with main in shared.txt: " in r.stdout


CI_LOCAL_READS = ("tools/*.sh", "tools/site/deps.sh", ".forgejo/ci-image/*")
GIB = 1 << 30
DISCRETE_AMD = {"driver": "amdgpu", "vram_bytes": 20 * GIB}
INTEGRATED_AMD = {"driver": "amdgpu", "vram_bytes": GIB // 2}
INTEGRATED_INTEL = {"driver": "i915"}
NVIDIA_THE_CI_IMAGE_HAS_NO_VULKAN_FOR = {"driver": "nvidia"}
SOFTWARE_ONLY = {"driver": "vgem"}


def sysfs_drm_of(tmp_path, gpus):
    drm = tmp_path / "drm"
    drm.mkdir()
    for number, gpu in enumerate(gpus, 128):
        device = drm / f"renderD{number}" / "device"
        device.mkdir(parents=True)
        driver = tmp_path / "drivers" / gpu["driver"]
        driver.mkdir(parents=True, exist_ok=True)
        (device / "driver").symlink_to(driver)
        if "vram_bytes" in gpu:
            (device / "mem_info_vram_total").write_text(
                f"{gpu['vram_bytes']}\n")
    return drm


GREEN = ROOT / "tools" / "green.sh"
BRANCH = "topic/one"


def outside_ci():
    return {k: v for k, v in os.environ.items()
            if k not in ("CI", "FT_GREEN_LEDGER", "FT_GREEN_PROGRAMS")}


def green(cwd, *args, **env):
    return subprocess.run([str(GREEN), *args], cwd=cwd, capture_output=True,
                          text=True, env={**outside_ci(), **env})


def ci_local_on_a_machine_with(tmp_path, gpus, *parts, **stand_ins):
    repo = tmp_path / "repo"
    for path in (p for reads in CI_LOCAL_READS for p in ROOT.glob(reads)):
        copy = repo / path.relative_to(ROOT)
        copy.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy(path, copy)
    git(tmp_path, "init", "-q", "-b", "main", str(repo))
    git(repo, "add", "-A")
    git(repo, "commit", "-qm", "main")
    git(repo, "checkout", "-qb", BRANCH)
    sysfs_drm_of(tmp_path, gpus)
    return ci_local_again(tmp_path, *parts, **stand_ins)


def ci_local_again(tmp_path, *parts, suite="exit 0", flock=None):
    repo = tmp_path / "repo"
    text = (repo / "tools" / "ci-local.sh").read_text()
    lock = "=/run/user/$UID/ci-local.lock\n"
    assert lock in text
    text = text.replace(lock, f"={tmp_path}/lock\n")
    stand_ins = tmp_path / "bin"
    stand_ins.mkdir(exist_ok=True)
    asked = tmp_path / "asked"
    asked.write_text("")
    for name, body in {
            **({"flock": flock} if flock else {}),
            "docker": f'echo "$*" | tr "\\n" " " >>"{asked}"; echo >>"{asked}"\n'
                      f'[ "$1" != run ] || {{ {suite}; }}'}.items():
        (stand_ins / name).write_text(f"#!/bin/sh\n{body}\n")
        (stand_ins / name).chmod(0o755)
    done = subprocess.run(
        ["bash", "-c", text, "tools/ci-local.sh", *parts], cwd=repo,
        capture_output=True, text=True, timeout=60,
        env={**os.environ, "HOME": str(tmp_path), "TMPDIR": str(tmp_path),
             "SYSFS_DRM": str(tmp_path / "drm"),
             "PATH": f"{stand_ins}:{os.environ['PATH']}"})
    done.may_be_drafted = green(repo, "has", "every job").returncode == 0
    done.asked = asked.read_text().splitlines()
    done.runs = [line for line in done.asked if line.startswith("run ")]
    return done


@pytest.mark.parametrize("gpus, node", [
    ([DISCRETE_AMD, INTEGRATED_AMD], "renderD129"),
    ([DISCRETE_AMD, INTEGRATED_INTEL], "renderD129"),
    ([SOFTWARE_ONLY, DISCRETE_AMD], "renderD129"),
])
def test_the_whole_suite_gets_one_core_512_mb_180_s_and_the_smallest_gpu(
        tmp_path, git_identity, gpus, node):
    r = ci_local_on_a_machine_with(tmp_path, gpus)
    assert r.returncode == 0 and r.may_be_drafted, r.stdout + r.stderr
    [run] = r.runs
    assert ("--cpus=1 --memory=512m --memory-swap=512m "
            f"--device=/dev/dri/{node} ") in run
    kill_after, stop_after = map(int, re.search(
        r" timeout -k (\d+) (\d+) tools/suite.sh ", run).groups())
    assert kill_after + stop_after < 180
    parts = run.split(" tools/suite.sh ")[1].split()
    assert parts == SUITE_PARTS["LOCAL_PARTS"]


def test_without_a_hardware_gpu_local_ci_says_the_gpu_part_was_skipped(
        tmp_path, git_identity):
    r = ci_local_on_a_machine_with(
        tmp_path, [SOFTWARE_ONLY, NVIDIA_THE_CI_IMAGE_HAS_NO_VULKAN_FOR])
    assert r.returncode == 0 and r.may_be_drafted, r.stdout + r.stderr
    assert "gpu SKIPPED" in r.stdout.splitlines()[-1], r.stdout
    assert " gpu " not in r.runs[0].split(" tools/suite.sh ")[1]
    asked_for_it = ci_local_again(tmp_path, "gpu")
    assert asked_for_it.returncode == 1 and asked_for_it.runs == []
    assert "no hardware GPU" in asked_for_it.stderr


@pytest.mark.parametrize("suite, said", [
    ("echo '== lint'; echo 'a bad line'; echo '== lint RED after 1 s'; exit 1",
     "a bad line"),
    ("exit 124", "the run went over time: it has 180 s")])
def test_a_red_suite_says_why_and_keeps_the_branch_from_being_drafted(
        tmp_path, git_identity, suite, said):
    r = ci_local_on_a_machine_with(tmp_path, [INTEGRATED_AMD], suite=suite)
    assert r.returncode == 1 and not r.may_be_drafted
    assert said in r.stdout, r.stdout + r.stderr


def test_a_stopped_run_stops_its_container(tmp_path, git_identity):
    r = ci_local_on_a_machine_with(
        tmp_path, [INTEGRATED_AMD], "lint",
        suite="kill $(ps -o ppid= -p $PPID); exec sleep 0.1")
    assert r.returncode == 143, r.stdout + r.stderr
    assert [line.split()[0] for line in r.asked][-3:] == ["run", "stop", "rm"]


def test_a_run_waits_for_the_one_before(tmp_path, git_identity):
    waiting = tmp_path / "waiting"
    with open(tmp_path / "lock", "w") as before, ThreadPoolExecutor() as pool:
        fcntl.flock(before, fcntl.LOCK_EX)
        run = pool.submit(
            ci_local_on_a_machine_with, tmp_path, [INTEGRATED_AMD],
            flock=f'[ "$1" = -n ] || touch "{waiting}"\n'
                  f'exec {shutil.which("flock")} "$@"')
        while not waiting.exists() and not run.done():
            time.sleep(0.02)
        ran_too_early = "run " in (tmp_path / "asked").read_text()
        fcntl.flock(before, fcntl.LOCK_UN)
        r = run.result()
    assert not ran_too_early and "waiting for it to end" in r.stdout
    assert r.returncode == 0 and len(r.runs) == 1, r.stdout + r.stderr


def suite_of_stand_ins(tmp_path, *parts, make):
    tools, bin_dir = tmp_path / "tools", tmp_path / "bin"
    for folder in (tools, bin_dir):
        folder.mkdir(exist_ok=True)
    shutil.copy(GREEN, tools / "green.sh")
    memory_events = tmp_path / "memory.events"
    memory_events.write_text("oom 0\noom_kill 0\n")
    (tools / "suite.sh").write_text(
        (ROOT / "tools" / "suite.sh").read_text().replace(
            "=/sys/fs/cgroup/memory.events\n", f"={memory_events}\n"))
    (bin_dir / "make").write_text(f"#!/bin/sh\n{make}\n")
    (bin_dir / "make").chmod(0o755)
    ledger = tmp_path / "ledger"
    ledger.touch()
    return subprocess.run(
        ["bash", str(tools / "suite.sh"), *parts], capture_output=True,
        text=True, env={**outside_ci(), "FT_GREEN_LEDGER": str(ledger),
                        "PATH": f"{bin_dir}:{os.environ['PATH']}"})


def test_the_suite_goes_on_after_a_red_part_and_repeats_only_that(tmp_path):
    first = suite_of_stand_ins(
        tmp_path, "lint", "model", make='case "$*" in *lint*) exit 2 ;; esac')
    assert first.returncode == 1 and "== red: lint\n" in first.stdout
    assert "== model green in " in first.stdout
    again = suite_of_stand_ins(tmp_path, "lint", "model", make="exit 0")
    assert again.returncode == 0 and "== lint green in " in again.stdout
    assert "== model was green before on this branch" in again.stdout


def test_a_part_killed_for_memory_is_red_though_it_ended_well(tmp_path):
    r = suite_of_stand_ins(
        tmp_path, "model",
        make=f'echo "oom_kill 1" >"{tmp_path}/memory.events"')
    assert r.returncode == 1 and "== model was killed for memory" in r.stdout


def test_forgejo_runs_every_part_in_exactly_one_job():
    ran = Counter(part for parts in PARTS_BY_JOB.values() for part in parts)
    assert ran == Counter(part for parts in SUITE_PARTS.values() for part in parts)


def test_a_pr_starts_every_job_when_assigned_or_pushed_to_but_not_as_a_draft():
    before, jobs = WORKFLOW.split("\njobs:\n")
    assert ("  pull_request:\n    types: [assigned, synchronize]\n"
            "  workflow_dispatch:\n") in before
    for job in re.split(r"^  [\w-]+:\n", jobs, flags=re.M)[1:]:
        assert re.match(r"    if: \$\{\{ (github.event_name != 'push' && )?"
                        r"!startsWith\(github.event.pull_request.title, "
                        r"'WIP:'\) \}\}\n", job), job
        assert re.search(r"run: ft-checkout( --all-history)? && "
                         r"\.forgejo/merge-main\.sh\n", job), job


def commit_something_else(repo):
    (repo / "changed.txt").write_text("changed\n")
    git(repo, "add", "-A")
    git(repo, "commit", "-q", "--amend", "-m", "amended")


@pytest.fixture
def branch(tmp_path, git_identity):
    repo = repo_with_one_commit(tmp_path)
    git(repo, "checkout", "-qb", BRANCH)
    return repo


def counting_test(repo, exit_code):
    script = repo / "a_test.sh"
    script.write_text(f"#!/bin/sh\necho ran >>ran\nexit {exit_code}\n")
    script.chmod(0o755)


def times_ran(repo):
    ran = repo / "ran"
    return len(ran.read_text().splitlines()) if ran.exists() else 0


def test_a_red_test_runs_until_green_and_then_never_again(branch):
    counting_test(branch, 3)
    for _ in range(2):
        assert green(branch, "once", "./a_test.sh").returncode == 3
    counting_test(branch, 0)
    assert green(branch, "once", "./a_test.sh").returncode == 0
    commit_something_else(branch)
    counting_test(branch, 1)
    skipped = green(branch, "once", "./a_test.sh")
    assert skipped.returncode == 0 and "not run again" in skipped.stdout
    assert times_ran(branch) == 3


def test_a_plain_green_does_not_stand_for_the_sanitized_build(branch):
    counting_test(branch, 0)
    for flags in ("-O2", "-O2", "-fsanitize=address", "-fsanitize=address"):
        green(branch, "once", "./a_test.sh", FT_TEST_CFLAGS=flags)
    assert times_ran(branch) == 2


def test_a_kept_tree_runs_a_program_again_only_when_something_it_reads_changed(
        branch):
    def runs_after(change, *args, **env):
        change()
        before = times_ran(branch)
        r = green(branch, "once", "./a_test.sh", *args, CI="true",
                  FT_GREEN_PROGRAMS=str(branch / ".git" / "programs"), **env)
        assert r.returncode == 0, r.stderr
        return times_ran(branch) - before

    def commit(name, text):
        (branch / name).parent.mkdir(exist_ok=True)
        (branch / name).write_text(text)
        git(branch, "add", "-A")
        git(branch, "commit", "-qm", name)

    def nothing():
        pass

    counting_test(branch, 0)
    assert runs_after(nothing) == 1
    assert runs_after(nothing) == 0
    assert runs_after(lambda: commit("quixote/page.js", "1")) == 0
    assert runs_after(lambda: commit("holders/new.json", "{}")) == 1
    assert runs_after(nothing, "seeds") == 1
    assert runs_after(nothing, FTIO_FAKE_FILM="strip") == 1
    assert runs_after(lambda: (branch / "a_test.sh").open("a").write(
        "# changed\n")) == 1
    assert runs_after(nothing) == 0


@pytest.mark.parametrize("where, env", [
    ("another branch", {}), ("main", {}), (BRANCH, {"CI": "true"})])
def test_a_green_on_one_branch_holds_there_alone(branch, where, env):
    counting_test(branch, 0)
    green(branch, "once", "./a_test.sh")
    if where == "another branch":
        git(branch, "checkout", "-qb", "topic/two")
    elif where == "main":
        git(branch, "checkout", "-q", "main")
    green(branch, "once", "./a_test.sh", **env)
    assert times_ran(branch) == 2


def test_pytest_skips_what_was_green_and_reruns_what_was_red(tmp_path):
    ledger = tmp_path / "ledger"
    ledger.touch()
    runs = tmp_path / "runs"
    test_file = tmp_path / "test_steady_and_flaky.py"
    test_file.write_text(
        "import os, pytest\n"
        "@pytest.mark.parametrize('name', ['steady', 'flaky'])\n"
        "def test_x(name):\n"
        f"    open({str(runs)!r}, 'a').write(name + ' ')\n"
        "    assert name == 'steady' or os.environ.get('FIXED')\n")
    env = {**outside_ci(), "FT_GREEN_LEDGER": str(ledger)}
    env.pop("PYTEST_XDIST_WORKER", None)
    command = [sys.executable, "-m", "pytest", "-q", "-p", "no:cacheprovider",
               "-p", "tests.conftest", str(test_file), "-n"]
    for workers, fixed, exit_code in (("2", {}, 1), ("0", {"FIXED": "1"}, 0),
                                      ("2", {"FIXED": "1"}, 0)):
        r = subprocess.run([*command, workers], cwd=ROOT,
                           env={**env, **fixed}, capture_output=True,
                           text=True, timeout=100)
        assert r.returncode == exit_code, r.stdout + r.stderr
    assert sorted(runs.read_text().split()) == ["flaky", "flaky", "steady"]


RUNS_A_TEST_PROGRAM = re.compile(
    r"(?:^\t@?|&& |do |= |\t  )(?:\w+=\S+ |\$\(\w+_ENV\) )*\./\S*(?:test_|\$\$[tf]\b|\$<)", re.M)


def test_every_test_a_makefile_runs_goes_through_once():
    assert {str(p.relative_to(ROOT)): RUNS_A_TEST_PROGRAM.findall(p.read_text())
            for p in makefiles()
            if RUNS_A_TEST_PROGRAM.search(p.read_text())} == {}


GPU_TIER_HARNESSES = sorted((ROOT / "tests/fixtures/gpu").glob("*.c"))
HARNESS_HEADERS = ("libft/core", "libft/codec", "libft/science",
                   "quixote/engine", "quixote/cli")


@needs_cc
@pytest.mark.parametrize("harness", GPU_TIER_HARNESSES,
                         ids=lambda path: path.name)
def test_the_gpu_tier_s_c_harnesses_still_fit_the_engine_s_headers(harness):
    r = subprocess.run(
        ["cc", "-std=c99", "-fsyntax-only", "-Wall", "-Wextra", "-Wpedantic",
         "-Werror", *(f"-I{ROOT / d}" for d in HARNESS_HEADERS),
         str(harness)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr


def hygiene_of_a_repo_holding(tmp_path, files):
    repo = tmp_path / "repo"
    for name, size in files.items():
        path = repo / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(bytes(range(256)) * (size // 256))
    git = ["git", "-C", str(repo), "-c", "user.name=hygiene",
           "-c", "user.email=hygiene@example.invalid"]
    subprocess.run([*git, "init", "-q"], check=True)
    subprocess.run([*git, "add", "-A"], check=True)
    subprocess.run([*git, "commit", "-qm", "files"], check=True)
    return subprocess.run(["bash", str(ROOT / ".forgejo" / "hygiene.sh")],
                          cwd=repo, capture_output=True, text=True)


def test_hygiene_lets_the_orientation_network_reach_140000_bytes(tmp_path):
    r = hygiene_of_a_repo_holding(tmp_path, {
        "quixote/www/orient.bin": 139_776, "quixote/www/dust.bin": 300 << 10})
    assert r.returncode == 0, r.stdout


def test_hygiene_still_caps_every_other_file_at_512_kb(tmp_path):
    r = hygiene_of_a_repo_holding(tmp_path, {
        "quixote/www/orient.bin": 100 << 10, "quixote/www/big.js": 600 << 10,
        "quixote/www/dust.bin": 600 << 10})
    assert r.returncode == 1
    assert "quixote/www/big.js: 614400 bytes, over 524288" in r.stdout
    assert "quixote/www/dust.bin: 614400 bytes, over 524288" in r.stdout
    assert "orient.bin" not in r.stdout


def test_hygiene_caps_the_orientation_network_at_140000_bytes(tmp_path):
    r = hygiene_of_a_repo_holding(tmp_path, {
        "quixote/www/orient.bin": 140_032})
    assert r.returncode == 1
    assert "quixote/www/orient.bin: 140032 bytes, over 140000" in r.stdout


RAM_RULE = ("PICO_STATIC_RAM_BUDGET_BYTES = {}\nram-budget: ftwebd\n"
            "\tpython3 ram_budget.py ftwebd \\\n"
            "\t\t--budget $(PICO_STATIC_RAM_BUDGET_BYTES)\n")


def ram_ceiling_of_a_repo_moving(tmp_path, base, head, ci=None,
                                 head_heap_min=126512):
    repo = tmp_path / "repo"
    makefile = repo / "sancho" / "posix" / "Makefile"
    workflow = repo / ".forgejo" / "workflows" / "ci.yml"
    makefile.parent.mkdir(parents=True)
    workflow.parent.mkdir(parents=True)
    pico = repo / "sancho" / "pico"
    pico.mkdir()
    (pico / "CMakeLists.txt").write_text("  ${DIR}/ram_limits.ld\n")
    git = ["git", "-C", str(repo), "-c", "user.name=ram",
           "-c", "user.email=ram@example.invalid"]
    subprocess.run([*git, "init", "-q", "-b", "main"], check=True)
    for text, label in ((base, "base"), (head, "head")):
        makefile.write_text(text)
        heap_min = 126512 if label == "base" else head_heap_min
        (pico / "ram_limits.ld").write_text(
            f"PICO_HEAP_MIN_BYTES = {heap_min};\n")
        workflow.write_text(ci if ci is not None and label == "head" else
                            "run: .forgejo/ram-ceiling.sh check main\n")
        subprocess.run([*git, "add", "-A"], check=True)
        subprocess.run([*git, "commit", "-qm", label, "--allow-empty"],
                       check=True)
        if label == "base":
            subprocess.run([*git, "branch", "base"], check=True)
    return subprocess.run(
        ["bash", str(ROOT / ".forgejo" / "ram-ceiling.sh"), "check", "base"],
        cwd=repo, capture_output=True, text=True)


@pytest.mark.parametrize("head, refused", [
    (RAM_RULE.format(222632), False),
    (RAM_RULE.format(220000), False),
    (RAM_RULE.format(222633), True),
    (RAM_RULE.format(222632).replace("$(PICO_STATIC_RAM_BUDGET_BYTES)",
                                     "999999"), True),
    ("ram-budget: ftwebd\n", True),
])
def test_the_pico_s_ram_budget_never_rises(tmp_path, head, refused):
    r = ram_ceiling_of_a_repo_moving(tmp_path, RAM_RULE.format(222632), head)
    assert (r.returncode != 0) == refused, r.stdout + r.stderr
    if refused:
        assert "free static RAM instead" in r.stderr


@pytest.mark.parametrize("heap_min, refused", [(126512, False), (126511, True)])
def test_the_pico_s_heap_minimum_never_falls(tmp_path, heap_min, refused):
    r = ram_ceiling_of_a_repo_moving(tmp_path, RAM_RULE.format(222632),
                                     RAM_RULE.format(222632),
                                     head_heap_min=heap_min)
    assert (r.returncode != 0) == refused, r.stdout + r.stderr


def test_the_ram_budget_check_cannot_be_dropped_from_ci(tmp_path):
    r = ram_ceiling_of_a_repo_moving(tmp_path, RAM_RULE.format(222632),
                                     RAM_RULE.format(222632), ci="run: true\n")
    assert r.returncode == 1
    assert "no longer runs .forgejo/ram-ceiling.sh check" in r.stderr


@pytest.mark.parametrize("tool_input, refused", [
    ({"command": "sed -i 's/= 222632/= 230000/' sancho/posix/Makefile"}, True),
    ({"command": "perl -pi -e 's/222632/230000/' sancho/posix/Makefile"}, True),
    ({"command": "echo PICO_STATIC_RAM_BUDGET_BYTES = 9 >> m.mk"}, True),
    ({"command": "grep -n PICO_STATIC_RAM_BUDGET_BYTES sancho/posix/Makefile"},
     False),
    ({"command": "make -C sancho/posix ram-budget 2>&1 | tail -3"}, False),
    ({"command": "sed -i 's/a/b/' sancho/core/Makefile"}, False),
    ({"file_path": "{makefile}", "old_string": "= 222632",
      "new_string": "PICO_STATIC_RAM_BUDGET_BYTES = 222700"}, True),
    ({"file_path": "{makefile}", "old_string": "= 222632",
      "new_string": "PICO_STATIC_RAM_BUDGET_BYTES = 222000"}, False),
    ({"file_path": "{makefile}", "old_string": "a", "new_string": "b"}, False),
    ({"file_path": "{makefile}", "edits": [{
        "old_string": "x", "new_string": "PICO_STATIC_RAM_BUDGET_BYTES = 1"
    }, {"old_string": "y", "new_string": "z"}]}, False),
])
def test_agents_cannot_raise_the_ram_budget(tmp_path, tool_input, refused):
    makefile = tmp_path / "Makefile"
    makefile.write_text(RAM_RULE.format(222632))
    tool_input = {k: (str(makefile) if v == "{makefile}" else v)
                  for k, v in tool_input.items()}
    tool = "Bash" if "command" in tool_input else "Edit"
    guard = subprocess.run(
        [str(ROOT / ".forgejo" / "ram-ceiling.sh"), "hook"],
        input=json.dumps({"tool_name": tool, "tool_input": tool_input}),
        capture_output=True, text=True)
    assert (guard.returncode != 0) == refused, guard.stderr
    if refused:
        assert "never rises" in guard.stderr


SERVER_NAME_CHECK = ROOT / ".forgejo" / "server-name.sh"
NICKNAME = "for" "ge"
SERVER_NAMES = [
    (f"wait for the {NICKNAME}'s CI", True),
    (f"{NICKNAME.upper()}_URL = 1", True),
    (f"def {NICKNAME}_serving(pulls):", True),
    (f"const the{NICKNAME.title()} = 1;", True),
    (f"const {NICKNAME}Url = 1;", True),
    (f"two {NICKNAME}s", True),
    ("wait for Forgejo's CI", False),
    ("FORGEJO_URL and .forgejo/workflows", False),
    ("static void forget_the_key(void);", False),
    (f"refuses a {NICKNAME}d request", False),
]


def repo_with_one_commit(tmp_path, text="hello\n", message="one",
                         name="a.txt"):
    repo = tmp_path / "repo"
    repo.mkdir()
    git(repo, "init", "-q", "-b", "main")
    (repo / name).write_text(text)
    git(repo, "add", "-A")
    git(repo, "commit", "-qm", message)
    return repo


def server_name_check(cwd, *args, text=""):
    return subprocess.run(["bash", str(SERVER_NAME_CHECK), *args], cwd=cwd,
                          input=text, capture_output=True, text=True)


@pytest.mark.parametrize("text, refused", SERVER_NAMES)
def test_the_git_server_is_called_forgejo_in_files_and_messages(
        tmp_path, git_identity, text, refused):
    repo = repo_with_one_commit(tmp_path, text + "\n")
    tree = server_name_check(repo, "tree")
    message = server_name_check(repo, "text", "commit message", text=text)
    assert tree.returncode == message.returncode == int(refused), \
        tree.stderr + message.stderr
    if refused:
        assert "a.txt:1:" in tree.stderr
        assert "say Forgejo" in tree.stderr


def test_a_file_named_after_the_nickname_is_refused(tmp_path, git_identity):
    repo = repo_with_one_commit(tmp_path, name=f"{NICKNAME}_api.py")
    assert server_name_check(repo, "tree").returncode == 1


@pytest.mark.parametrize("text, message, branch, refused", [
    ("hello", "one", "topic", False),
    (f"the {NICKNAME}", "one", "topic", True),
    ("hello", f"wait for the {NICKNAME}", "topic", True),
    ("hello", "one", f"checkout-from-{NICKNAME}", True),
])
@pytest.mark.parametrize("target", ["refs/for/main", "refs/heads/x"])
def test_a_push_with_the_nickname_in_it_never_leaves(
        tmp_path, git_identity, text, message, branch, refused, target):
    repo = repo_with_one_commit(tmp_path, text, message)
    git(repo, "checkout", "-qb", branch)
    git(tmp_path, "init", "-q", "--bare", "origin.git")
    git(repo, "remote", "add", "origin", str(tmp_path / "origin.git"))
    git(repo, "config", "core.hooksPath", str(ROOT / ".githooks"))
    push = subprocess.run(["git", "push", "-q", "origin", f"HEAD:{target}"],
                          cwd=repo, capture_output=True, text=True)
    assert (push.returncode != 0) == refused, push.stderr
    arrived = git(tmp_path / "origin.git", "for-each-ref")
    assert (arrived == "") == refused


def test_a_branch_named_after_the_nickname_can_still_be_deleted(
        tmp_path, git_identity):
    repo = repo_with_one_commit(tmp_path)
    git(tmp_path, "init", "-q", "--bare", "origin.git")
    git(repo, "remote", "add", "origin", str(tmp_path / "origin.git"))
    git(repo, "push", "-q", "origin", f"HEAD:refs/heads/{NICKNAME}")
    git(repo, "config", "core.hooksPath", str(ROOT / ".githooks"))
    git(repo, "push", "-q", "origin", "--delete", NICKNAME)
    assert git(tmp_path / "origin.git", "for-each-ref") == ""


def test_ci_checks_the_server_s_name():
    hygiene = (ROOT / "tools" / "suite.sh").read_text().split("part_hygiene() {")[1]
    assert "\n  .forgejo/server-name.sh tree\n" in hygiene.split("}\n\n")[0]
