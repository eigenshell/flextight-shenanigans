#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import argparse
import base64
import datetime
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
SITE = os.path.join(ROOT, "tools", "site")
PAGE_DRIVER = os.path.join(ROOT, "tools", "page", "page.mjs")
FEATURE_MAP = os.path.join(ROOT, "tools", "page", "features.json")
EMULSIONS_SOURCE = os.path.join(ROOT, "libft", "science", "ft_emulsion.c")
CHROMIUM_DIRS_TRIED = ["/opt/pw-browsers"]
MERGES_SHOWN = 40
DAGRE_PACKAGE = "dagre@0.8.5"
DAGRE_SHA256_AS_PINNED_IN_ATLAS_WORKFLOW = "62eb9787ccfdbdf4148d4d99d31dbf9ee4770eafee81e637d759b52aac22cd51"
MERGE_SUBJECT = re.compile(r"^Merge pull request '(?P<title>.*)' \(#(?P<number>\d+)\) from (?:[^/ ]+/)?(?P<branch>\S+) into \S+$")
CODENAME_PREFIXES_SHOWN_AS = {"sancho": "scan server", "quixote": "scan client"}
CODENAME_WORDS_SHOWN_AS = [
    (re.compile(r"\bSancho's\b"), "the scan server's"),
    (re.compile(r"\bSancho\b"), "the scan server"),
    (re.compile(r"\bQuixote's\b"), "the scan client's"),
    (re.compile(r"\bQuixote\b"), "the scan client"),
]


def run(command, cwd=ROOT, env=None, capture=False):
    result = subprocess.run(command, cwd=cwd, env=env, check=True, text=True,
                            stdout=subprocess.PIPE if capture else sys.stderr)
    return result.stdout if capture else None


def git(*arguments):
    return run(["git", *arguments], capture=True).strip()


def title_without_codenames(title):
    prefix, separator, rest = title.partition(": ")
    if separator:
        parts = [part.strip() for part in prefix.split(",")]
        if any(part.lower() in CODENAME_PREFIXES_SHOWN_AS for part in parts):
            shown = [CODENAME_PREFIXES_SHOWN_AS.get(part.lower(), part) for part in parts]
            title = ", ".join(shown) + ": " + rest
    for pattern, shown in CODENAME_WORDS_SHOWN_AS:
        title = pattern.sub(shown, title)
    return title


def read_merges(ref):
    log = git("log", "--merges", "--format=%cs%x09%s", "-n", str(MERGES_SHOWN * 2), ref)
    merges = []
    for line in log.splitlines():
        date, _, subject = line.partition("\t")
        match = MERGE_SUBJECT.match(subject)
        if not match:
            continue
        merges.append({"number": int(match["number"]), "title": title_without_codenames(match["title"]),
                       "branch": match["branch"], "date": date})
    return merges[:MERGES_SHOWN]


def count_fitted_film_stocks():
    with open(EMULSIONS_SOURCE, encoding="utf-8") as source:
        ids = re.findall(r'\.id = "([^"]+)"', source.read())
    return sum(1 for emulsion_id in ids if not emulsion_id.startswith("generic-"))


def json_for_a_script_tag(value):
    return json.dumps(value, ensure_ascii=False).replace("</", "<\\/").replace("<!--", "<\\!--")


def render(template_path, out_path, replacements):
    with open(template_path, encoding="utf-8") as template:
        text = template.read()
    for name, value in replacements.items():
        placeholder = "{{" + name + "}}"
        if placeholder not in text:
            sys.exit(f"build: {template_path} has no {placeholder}")
        text = text.replace(placeholder, value)
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "w", encoding="utf-8") as out:
        out.write(text)


def environment_with_chromium():
    env = dict(os.environ)
    for directory in CHROMIUM_DIRS_TRIED:
        if os.path.exists(os.path.join(directory, "chromium")):
            env["PATH"] = directory + os.pathsep + env.get("PATH", "")
    return env


def build_engine_and_fake_server(env):
    run(["make", "-C", "libft", "-j", str(os.cpu_count() or 2)], env=env)
    run(["make", "-C", "quixote/engine", "www", "-j", str(os.cpu_count() or 2)], env=env)
    run(["make", "-C", "sancho/server", "ftwebd_fake", "-j", str(os.cpu_count() or 2)], env=env)


def run_feature_map_with_screenshots(env, scratch, scan_client_folder):
    session = os.path.join(scratch, "page-session")
    shutil.rmtree(session, ignore_errors=True)
    env = dict(env, PAGE_SESSION_DIR=session, PAGE_SITE_DIR=scan_client_folder)
    run(["node", PAGE_DRIVER, "start"], env=env, capture=True)
    try:
        answer = json.loads(run(["node", PAGE_DRIVER, "check"], env=env, capture=True))
    finally:
        run(["node", PAGE_DRIVER, "stop"], env=env, capture=True)
    if "results" not in answer:
        sys.exit("build: the feature map did not run: " + json.dumps(answer))
    return answer["results"]


def write_tour(out, results, commit_short):
    with open(FEATURE_MAP, encoding="utf-8") as feature_map:
        features = {feature["name"]: feature for feature in json.load(feature_map)["features"]}
    shots = os.path.join(out, "views", "tour")
    os.makedirs(shots, exist_ok=True)
    shown = []
    for result in results:
        name = result["feature"]
        image = name + ".png"
        shutil.copyfile(result["screenshot"], os.path.join(shots, image))
        feature = features.get(name, {})
        shown.append({"name": name, "user": feature.get("user", name), "ok": result["ok"],
                      "ready_ms": result["readyMs"], "within_ms": feature.get("withinMs"),
                      "failures": [title_without_codenames(f) for f in result["failures"]],
                      "image": "tour/" + image})
    tour = {"commit_short": commit_short, "features": shown,
            "checked_at": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%d %H:%M UTC")}
    render(os.path.join(SITE, "views", "tour.html"), os.path.join(out, "views", "tour.html"),
           {"TOUR_JSON": json_for_a_script_tag(tour)})
    return {"passed": sum(1 for f in shown if f["ok"]), "total": len(shown)}


def fetch_dagre_from_npm(scratch):
    directory = os.path.join(scratch, "dagre")
    script = os.path.join(directory, "dagre.min.js")
    if not os.path.exists(script):
        os.makedirs(directory, exist_ok=True)
        archive = run(["npm", "pack", DAGRE_PACKAGE, "--silent"], cwd=directory, capture=True).strip().splitlines()[-1]
        with tarfile.open(os.path.join(directory, archive)) as package:
            member = package.extractfile("package/dist/dagre.min.js")
            with open(script, "wb") as out:
                out.write(member.read())
    with open(script, "rb") as downloaded:
        if hashlib.sha256(downloaded.read()).hexdigest() != DAGRE_SHA256_AS_PINNED_IN_ATLAS_WORKFLOW:
            sys.exit("build: dagre.min.js does not match the atlas workflow's pinned sha256")
    return script


def write_atlas(out, scratch):
    run([sys.executable, os.path.join(ROOT, "tools", "archmap", "build.py"),
         "--out", os.path.join(out, "views", "atlas.html"), "--dagre", fetch_dagre_from_npm(scratch)], capture=True)


def write_comparison(out):
    with open(os.path.join(SITE, "compare.json"), encoding="utf-8") as data:
        comparison = json.load(data)
    render(os.path.join(SITE, "views", "compare.html"), os.path.join(out, "views", "compare.html"),
           {"COMPARE_JSON": json_for_a_script_tag(comparison)})


PLAYGROUND_OWN_FILES = ["index.html", "model.js", "negative.js", "playground.js"]
PLAYGROUND_ENGINE_FILES_FROM_THE_SCAN_CLIENT = ["ftweb.js", "gpu.js", "dust.js", "ftweb.wasm"]
DUST_MODEL = "dust.bin"
DUST_MODEL_AS_BASE64_TEXT_BECAUSE_ARTIFACTS_SERVE_NO_BIN = "dust.bin.txt"


def write_playground(out):
    playground = os.path.join(out, "playground")
    os.makedirs(playground, exist_ok=True)
    for name in PLAYGROUND_OWN_FILES:
        shutil.copyfile(os.path.join(SITE, "playground", name), os.path.join(playground, name))
    for name in PLAYGROUND_ENGINE_FILES_FROM_THE_SCAN_CLIENT:
        shutil.copyfile(os.path.join(ROOT, "quixote", "www", name), os.path.join(playground, name))
    with open(os.path.join(ROOT, "quixote", "www", DUST_MODEL), "rb") as model:
        encoded = base64.encodebytes(model.read()).decode("ascii")
    with open(os.path.join(playground, DUST_MODEL_AS_BASE64_TEXT_BECAUSE_ARTIFACTS_SERVE_NO_BIN), "w", encoding="ascii") as text:
        text.write(encoded)
    return True


SCAN_CLIENT_FOLDER = os.path.join(ROOT, "quixote", "www")
BROWSER_SERVER_FOLDER = os.path.join(ROOT, "sancho", "browser", "www")
SERVER_FOR_THE_BROWSER = os.path.join(ROOT, "sancho", "server", "ftwebd_browser.asyncified.wasm")
SERVER_FOR_THE_BROWSER_TARGET = "ftwebd_browser.asyncified.wasm"
SCRIPTS_BEFORE_THE_SCAN_CLIENTS_OWN = ["model.js", "library_in_browser.js", "http_client.js", "event_source.js",
                                       "web_socket.js", "page_bridge.js", "scan_server_start.js"]
SCAN_CLIENT_HEAD = '<html lang="en"><head><meta charset="utf-8">'


def build_server_for_the_browser(env):
    run(["make", "-C", "sancho/server", SERVER_FOR_THE_BROWSER_TARGET, "-j", str(os.cpu_count() or 2)], env=env)


def write_scan_client_on_the_server_in_the_browser(out):
    scanner = os.path.join(out, "scanner")
    os.makedirs(scanner, exist_ok=True)
    for name in sorted(os.listdir(SCAN_CLIENT_FOLDER)):
        source = os.path.join(SCAN_CLIENT_FOLDER, name)
        if name == DUST_MODEL or name.startswith(".") or not os.path.isfile(source):
            continue
        shutil.copyfile(source, os.path.join(scanner, name))
    with open(os.path.join(SCAN_CLIENT_FOLDER, DUST_MODEL), "rb") as model:
        encoded = base64.encodebytes(model.read()).decode("ascii")
    with open(os.path.join(scanner, DUST_MODEL_AS_BASE64_TEXT_BECAUSE_ARTIFACTS_SERVE_NO_BIN), "w", encoding="ascii") as text:
        text.write(encoded)
    shutil.copyfile(os.path.join(SITE, "playground", "model.js"), os.path.join(scanner, "model.js"))
    for name in sorted(os.listdir(BROWSER_SERVER_FOLDER)):
        if name.endswith(".js"):
            shutil.copyfile(os.path.join(BROWSER_SERVER_FOLDER, name), os.path.join(scanner, name))
    shutil.copyfile(SERVER_FOR_THE_BROWSER, os.path.join(scanner, "ftwebd_browser.wasm"))
    page_path = os.path.join(scanner, "index.html")
    with open(page_path, encoding="utf-8") as page:
        text = page.read()
    if text.count(SCAN_CLIENT_HEAD) != 1:
        sys.exit("build: the scan client's index.html no longer starts with " + SCAN_CLIENT_HEAD)
    scripts = "".join(f'<script src="{name}"></script>' for name in SCRIPTS_BEFORE_THE_SCAN_CLIENTS_OWN)
    with open(page_path, "w", encoding="utf-8") as page:
        page.write(text.replace(SCAN_CLIENT_HEAD, SCAN_CLIENT_HEAD + scripts))
    return True


def main():
    parser = argparse.ArgumentParser(description="Build the VDS site into a folder")
    parser.add_argument("--out", default=os.path.join(SITE, "out"))
    parser.add_argument("--ref", default="HEAD")
    parser.add_argument("--skip-feature-map", action="store_true")
    arguments = parser.parse_args()

    out = os.path.abspath(arguments.out)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(os.path.join(out, "views"))
    scratch = os.path.join(os.environ.get("TMPDIR", "/tmp"), "vds-site-work")
    os.makedirs(scratch, exist_ok=True)

    commit = git("rev-parse", arguments.ref)
    commit_short = commit[:7]
    env = environment_with_chromium()
    build_engine_and_fake_server(env)
    build_server_for_the_browser(env)

    has_live_scan_client = write_scan_client_on_the_server_in_the_browser(out)
    tour = None
    if not arguments.skip_feature_map:
        scan_client_folder = os.path.join(out, "scanner")
        tour = write_tour(out, run_feature_map_with_screenshots(env, scratch, scan_client_folder), commit_short)
    write_comparison(out)
    write_atlas(out, scratch)
    has_playground = write_playground(out)

    site = {"commit": commit, "commit_short": commit_short, "commit_date": git("log", "-1", "--format=%cs", commit),
            "merges": read_merges(arguments.ref), "tour": tour, "film_stocks": count_fitted_film_stocks(),
            "has_playground": has_playground, "has_live_scan_client": has_live_scan_client}
    render(os.path.join(SITE, "hub.html"), os.path.join(out, "index.html"),
           {"COMMIT": commit, "SITE_JSON": json_for_a_script_tag(site)})
    for name in ("roadmap.js", "hub.js"):
        shutil.copyfile(os.path.join(SITE, name), os.path.join(out, name))
    shutil.copyfile(os.path.join(SITE, "views", "view.css"), os.path.join(out, "views", "view.css"))
    with open(os.path.join(out, "build.json"), "w", encoding="utf-8") as stamp:
        json.dump({"commit": commit, "built_at": datetime.datetime.now(datetime.timezone.utc).isoformat()}, stamp)

    files = sorted(os.path.relpath(os.path.join(d, f), out) for d, _, names in os.walk(out) for f in names)
    print(json.dumps({"out": out, "commit": commit, "files": files}))


main()
