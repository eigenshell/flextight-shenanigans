# SPDX-License-Identifier: GPL-2.0-or-later
import http.server
import json
import os
import re
import shutil
import subprocess
import sys
import threading
from contextlib import contextmanager
from pathlib import Path

import pytest

from tests.conftest import ROOT, needs_cc, run_make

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


RUNNER_MODES = ("day", "task-hours")


def test_the_runner_and_its_jobs_use_host_networking_for_tailnet_names():
    assert yaml_value(runner_file("compose.yml"), "network_mode") == "host"
    for mode in RUNNER_MODES:
        assert yaml_value(runner_file(f"config.{mode}.yml"), "network") == \
            "host", mode


def test_the_homelab_s_task_hours_get_one_job_of_2_gb_at_most():
    config = runner_file("config.task-hours.yml")
    assert yaml_value(config, "capacity") == "1"
    assert "--memory=2g --memory-swap=2g " in yaml_value(config, "options")


def test_every_mode_gives_its_jobs_the_igpu_and_lets_running_jobs_finish():
    for mode in RUNNER_MODES:
        config = runner_file(f"config.{mode}.yml")
        assert "--device=/dev/dri/renderD128" in yaml_value(config, "options")
        assert yaml_value(config, "shutdown_timeout") == "30m", mode


def test_the_runner_runs_as_root_for_the_docker_socket():
    compose = runner_file("compose.yml")
    assert yaml_value(compose, "user") == '"0:0"'
    assert "- /var/run/docker.sock:/var/run/docker.sock" in compose


def test_the_format_job_pushes_its_fix_with_ci_push_token():
    format_job = ci_job("format")
    assert "TOKEN: ${{ secrets.CI_PUSH_TOKEN || github.token }}" in format_job
    assert 'push origin "HEAD:${GITHUB_REF#refs/heads/}"' in format_job


def test_no_workflow_needs_github_com_to_start_a_job():
    for workflow in (ROOT / ".forgejo" / "workflows").glob("*.yml"):
        text = workflow.read_text()
        assert not re.search(r"^\s*(- )?uses:", text, re.M), workflow.name
        assert "run: ft-checkout" in text, workflow.name


def test_a_required_job_runs_every_pico_host_test_over_the_sdk():
    assert "sanitize" in JOBS_BRANCH_PROTECTION_REQUIRES
    assert "run: make -C sancho/pico/test sanitize" in ci_job("sanitize")
    image = (ROOT / ".forgejo" / "ci-image" / "Dockerfile").read_text()
    assert re.search(r"^\s+PICO_SDK_PATH=/opt/pico-sdk\b", image, re.M)
    assert '--branch "$PICO_SDK_VERSION"' in image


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
    ("pytest tests/test_page.py -k end_to_end", True),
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
        assert "tools/pr.sh watch" in guard.stderr


EXIT_ONCE_STDOUT_DRAINS = 'process.stdout.write("", () => process.exit(0))'


def test_node_scripts_in_tests_exit_only_once_stdout_drains():
    cut_short = []
    for test_file in sorted((ROOT / "tests").glob("test_*.py")):
        if test_file.name == Path(__file__).name:
            continue
        text = test_file.read_text().replace(EXIT_ONCE_STDOUT_DRAINS, "")
        if "process.exit(0)" in text:
            cut_short.append(test_file.name)
    assert not cut_short, (
        f"process.exit(0) can cut piped stdout short: use "
        f"{EXIT_ONCE_STDOUT_DRAINS} in {cut_short}")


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
PLACES_THE_PAGE_SHOWS_ITS_NAME = re.compile(
    r"<title>(.*?)</title>|<nav[^>]*><b>(.*?)</b>|<header><b>(.*?)</b>")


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


def test_the_page_is_named_vd_stack_in_its_title_nav_and_header():
    page = (ROOT / "quixote" / "www" / "index.html").read_text()
    names = ["".join(place)
             for place in PLACES_THE_PAGE_SHOWS_ITS_NAME.findall(page)]
    assert names == ["vd_stack"] * 3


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


def forgejo_answering(open_pull_requests):
    class Forgejo(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            answer = []
            if "/pulls?state=open" in self.path:
                answer = open_pull_requests
            if "/files?" in self.path and "page=1" in self.path:
                answer = [{"filename": "shared.txt"}]
            body = json.dumps(answer).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, *args):
            pass
    return Forgejo


@contextmanager
def forgejo_serving(open_pull_requests):
    with http.server.ThreadingHTTPServer(
            ("127.0.0.1", 0), forgejo_answering(open_pull_requests)) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        yield "http://127.0.0.1:%d" % server.server_port
        server.shutdown()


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
RED_COMMIT = "4" * 40


def outside_ci():
    return {k: v for k, v in os.environ.items()
            if k not in ("CI", "FT_GREEN_LEDGER")}


def green(cwd, *args, **env):
    return subprocess.run([str(GREEN), *args], cwd=cwd, capture_output=True,
                          text=True, env={**outside_ci(), **env})


def ci_local_on_a_machine_with(tmp_path, gpus, *jobs, gpu_tier_green=True):
    repo = tmp_path / "repo"
    for path in (p for reads in CI_LOCAL_READS for p in ROOT.glob(reads)):
        copy = repo / path.relative_to(ROOT)
        copy.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy(path, copy)
    git(tmp_path, "init", "-q", "-b", "main", str(repo))
    git(repo, "add", "-A")
    git(repo, "commit", "-qm", "main")
    git(repo, "update-ref", "refs/remotes/origin/main", "HEAD")
    git(repo, "checkout", "-qb", BRANCH)
    sysfs_drm_of(tmp_path, gpus)
    return ci_local_again(tmp_path, *jobs, gpu_tier_green=gpu_tier_green)


def ci_local_again(tmp_path, *jobs, gpu_tier_green=True):
    repo = tmp_path / "repo"
    stand_ins = tmp_path / "bin"
    stand_ins.mkdir(exist_ok=True)
    ran = tmp_path / "ran"
    ran.write_text("")
    gpu_tier_exit = 0 if gpu_tier_green else 1
    for name, body in {
            "docker": "exit 0",
            "forgejo-runner":
                f'echo "$*" >>"{ran}"\n'
                f'case "$*" in *gpu.yml*) exit {gpu_tier_exit} ;; esac',
            }.items():
        (stand_ins / name).write_text(f"#!/bin/sh\n{body}\n")
        (stand_ins / name).chmod(0o755)
    done = subprocess.run(
        ["bash", "tools/ci-local.sh", *jobs], cwd=repo, capture_output=True,
        text=True, timeout=60,
        env={**os.environ, "HOME": str(tmp_path), "TMPDIR": str(tmp_path),
             "XDG_RUNTIME_DIR": str(tmp_path),
             "SYSFS_DRM": str(tmp_path / "drm"),
             "PATH": f"{stand_ins}:{os.environ['PATH']}"})
    done.may_be_drafted = green(repo, "has", "every job").returncode == 0
    runs = ran.read_text().splitlines()
    done.gpu_tier_runs = [line for line in runs if "gpu.yml" in line]
    done.jobs_run = {re.search(r" -j (\w+)", line).group(1) for line in runs}
    return done


@pytest.mark.parametrize("gpus, node", [
    ([DISCRETE_AMD, INTEGRATED_AMD], "renderD129"),
    ([DISCRETE_AMD, INTEGRATED_INTEL], "renderD129"),
    ([DISCRETE_AMD], "renderD128"),
    ([SOFTWARE_ONLY, INTEGRATED_INTEL], "renderD129"),
])
def test_local_ci_runs_the_gpu_workflow_on_the_gpu_with_the_least_vram(
        tmp_path, git_identity, gpus, node):
    r = ci_local_on_a_machine_with(tmp_path, gpus)
    assert r.returncode == 0, r.stdout + r.stderr
    [run] = r.gpu_tier_runs
    assert run.endswith("-W .forgejo/workflows/gpu.yml -j  "
                        "--env FT_PAGE_END_TO_END=skip"), run
    assert f"--device=/dev/dri/{node}" in run
    assert "gpu green" in r.stdout and "SKIPPED" not in r.stdout
    assert "gpu ran without the page end to end" in \
        r.stdout.splitlines()[-1], r.stdout
    assert r.may_be_drafted


def test_asking_local_ci_for_the_gpu_tier_runs_its_page_step_too(
        tmp_path, git_identity):
    r = ci_local_on_a_machine_with(tmp_path, [INTEGRATED_AMD], "gpu")
    assert r.returncode == 0, r.stdout + r.stderr
    [run] = r.gpu_tier_runs
    assert run.endswith("-W .forgejo/workflows/gpu.yml -j "), run
    assert not r.may_be_drafted


def test_only_the_gpu_workflow_s_page_step_can_be_left_out():
    workflow = (ROOT / ".forgejo" / "workflows" / "gpu.yml").read_text()
    steps = re.split(r"^      - ", workflow, flags=re.M)[1:]
    can_be_left_out = [s for s in steps if re.search(r"^        if:", s, re.M)]
    assert can_be_left_out == [s for s in steps if "tests/test_page.py" in s]
    assert "if: ${{ env.FT_PAGE_END_TO_END != 'skip' }}" in can_be_left_out[0]


def test_a_red_gpu_tier_keeps_the_branch_from_being_drafted(tmp_path, git_identity):
    r = ci_local_on_a_machine_with(tmp_path, [INTEGRATED_AMD],
                                   gpu_tier_green=False)
    assert r.returncode == 1
    assert "gpu failed on" in r.stderr
    assert not r.may_be_drafted


@pytest.mark.parametrize("gpus", [
    [], [SOFTWARE_ONLY], [NVIDIA_THE_CI_IMAGE_HAS_NO_VULKAN_FOR]])
def test_without_a_hardware_gpu_local_ci_says_the_gpu_tier_was_skipped(
        tmp_path, git_identity, gpus):
    r = ci_local_on_a_machine_with(tmp_path, gpus)
    assert r.returncode == 0, r.stdout + r.stderr
    assert r.gpu_tier_runs == []
    last_line = r.stdout.splitlines()[-1]
    assert "gpu SKIPPED" in last_line, r.stdout
    assert r.may_be_drafted


def test_asking_for_the_gpu_tier_without_a_hardware_gpu_fails(
        tmp_path, git_identity):
    r = ci_local_on_a_machine_with(tmp_path, [SOFTWARE_ONLY], "gpu")
    assert r.returncode == 1
    assert "no hardware GPU" in r.stderr
    assert not r.may_be_drafted


def commit_something_else(repo):
    (repo / "changed.txt").write_text("changed\n")
    git(repo, "add", "-A")
    git(repo, "commit", "-q", "--amend", "-m", "amended")


def test_local_ci_never_runs_a_green_job_again_whatever_is_committed(
        tmp_path, git_identity):
    first = ci_local_on_a_machine_with(tmp_path, [INTEGRATED_AMD])
    assert "pytest" in first.jobs_run and first.may_be_drafted
    commit_something_else(tmp_path / "repo")
    for named in ([], ["pytest"], ["sanitize", "lint"]):
        again = ci_local_again(tmp_path, *named)
        assert again.returncode == 0, again.stdout + again.stderr
        assert again.jobs_run == set(), named
        assert again.may_be_drafted


def test_only_the_red_job_runs_again(tmp_path, git_identity):
    red = ci_local_on_a_machine_with(tmp_path, [INTEGRATED_AMD],
                                     gpu_tier_green=False)
    assert red.returncode == 1
    green_already = {job for job in red.jobs_run
                     if f"{job} green in" in red.stdout}
    fixed = ci_local_again(tmp_path)
    assert fixed.returncode == 0, fixed.stdout + fixed.stderr
    assert len(fixed.gpu_tier_runs) == 1
    assert not green_already & (fixed.jobs_run - {"gpu"})
    assert fixed.may_be_drafted


def test_a_job_red_on_forgejo_runs_again_once_and_no_other_does(
        tmp_path, git_identity):
    ci_local_on_a_machine_with(tmp_path, [INTEGRATED_AMD])
    repo = tmp_path / "repo"
    assert green(repo, "went-red", "pytest", RED_COMMIT).returncode == 0
    assert green(repo, "has", "every job").returncode == 1
    assert ci_local_again(tmp_path).jobs_run == {"pytest"}
    assert green(repo, "went-red", "pytest", RED_COMMIT).stdout == ""
    assert ci_local_again(tmp_path).jobs_run == set()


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


@pytest.mark.parametrize("job, name, runs_again", [
    ("pytest", "pytest tests/test_ci.py::test_a", True),
    ("pytest", "pytest tests/test_page.py::test_a", False),
    ("gpu", "pytest tests/test_page.py::test_a", True),
    ("gpu", "job gpu with the page end to end", True),
    ("sanitize", "make sanitized:libft ./test/test_ft", True),
    ("sanitize", "make plain:sancho/pico/test ./test_scsi_sanitized", True),
    ("sanitize", "make plain:libft ./test/test_ft", False),
    ("pico", "make plain:sancho/pico/test ./test_scsi", True),
    ("pico", "make plain:sancho/pico/test ./test_scsi_sanitized", False),
    ("lint", "job pytest", False),
])
def test_a_red_job_frees_only_its_own_tests(branch, job, name, runs_again):
    green(branch, "record", name)
    green(branch, "went-red", job, RED_COMMIT)
    assert (green(branch, "has", name).returncode != 0) == runs_again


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


def test_ci_checks_the_server_s_name_in_a_required_job():
    assert "run: .forgejo/server-name.sh tree" in ci_job("hygiene")
