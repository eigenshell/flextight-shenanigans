#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import argparse
import base64
import datetime
import json
import os
import shutil
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
SITE = os.path.join(ROOT, "tools", "site")


def run(command, cwd=ROOT, env=None, capture=False):
    result = subprocess.run(command, cwd=cwd, env=env, check=True, text=True,
                            stdout=subprocess.PIPE if capture else sys.stderr)
    return result.stdout if capture else None


def git(*arguments):
    return run(["git", *arguments], capture=True).strip()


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


def build_engine(env):
    run(["make", "-C", "libft", "-j", str(os.cpu_count() or 2)], env=env)
    run(["make", "-C", "quixote/engine", "www", "-j", str(os.cpu_count() or 2)], env=env)


def write_comparison(out):
    with open(os.path.join(SITE, "compare.json"), encoding="utf-8") as data:
        comparison = json.load(data)
    render(os.path.join(SITE, "views", "compare.html"), os.path.join(out, "views", "compare.html"),
           {"COMPARE_JSON": json_for_a_script_tag(comparison)})


PLAYGROUND_OWN_FILES = ["index.html", "model.js", "negative.js", "playground.js"]
PLAYGROUND_ENGINE_FILES_FROM_THE_SCAN_CLIENT = ["ftweb.js", "gpu.js", "dust.js", "dust_wgsl.js", "ftweb.wasm"]
DUST_MODEL = "dust.bin"
ORIENT_MODEL_SHIPPED_ONCE_TRAINED = "orient.bin"
MODELS = [DUST_MODEL, ORIENT_MODEL_SHIPPED_ONCE_TRAINED]
BASE64_TEXT_BECAUSE_ARTIFACTS_SERVE_NO_BIN = ".txt"


def write_models_as_base64_text(folder):
    for name in MODELS:
        model_path = os.path.join(ROOT, "quixote", "www", name)
        if not os.path.isfile(model_path):
            continue
        with open(model_path, "rb") as model:
            encoded = base64.encodebytes(model.read()).decode("ascii")
        with open(os.path.join(folder, name + BASE64_TEXT_BECAUSE_ARTIFACTS_SERVE_NO_BIN), "w",
                  encoding="ascii") as text:
            text.write(encoded)


def write_holders_as_the_scan_server_serves_them(folder):
    holders = {}
    for name in sorted(os.listdir(os.path.join(ROOT, "holders"))):
        if name.endswith(".json"):
            with open(os.path.join(ROOT, "holders", name), encoding="utf-8") as f:
                holders[name[:-len(".json")]] = json.load(f)
    with open(os.path.join(folder, "holders.json"), "w", encoding="utf-8") as f:
        json.dump(holders, f)


def write_playground(out):
    playground = os.path.join(out, "playground")
    os.makedirs(playground, exist_ok=True)
    for name in PLAYGROUND_OWN_FILES:
        shutil.copyfile(os.path.join(SITE, "playground", name), os.path.join(playground, name))
    for name in PLAYGROUND_ENGINE_FILES_FROM_THE_SCAN_CLIENT:
        shutil.copyfile(os.path.join(ROOT, "quixote", "www", name), os.path.join(playground, name))
    write_models_as_base64_text(playground)
    write_holders_as_the_scan_server_serves_them(playground)
    return True


SCAN_CLIENT_FOLDER = os.path.join(ROOT, "quixote", "www")
BROWSER_SERVER_FOLDER = os.path.join(ROOT, "sancho", "browser", "www")
SERVER_FOR_THE_BROWSER = os.path.join(ROOT, "sancho", "browser", "ftwebd_browser.asyncified.wasm")
SERVER_FOR_THE_BROWSER_TARGET = "ftwebd_browser.asyncified.wasm"
SCRIPTS_BEFORE_THE_SCAN_CLIENTS_OWN = ["model.js", "library_in_browser.js", "http_client.js", "event_source.js",
                                       "web_socket.js", "page_bridge.js", "scan_server_start.js"]
SCAN_CLIENT_HEAD = '<html lang="en"><head><meta charset="utf-8">'
FILM = os.path.join(SITE, "film.json")


def write_film(out):
    with open(FILM, encoding="utf-8") as data:
        film = json.load(data)
    for folder in ("scanner", "playground"):
        os.makedirs(os.path.join(out, folder), exist_ok=True)
        with open(os.path.join(out, folder, "film.json"), "w", encoding="utf-8") as written:
            json.dump(film, written)
    return bool(film.get("frames"))


def build_server_for_the_browser(env):
    run(["make", "-C", "sancho/browser", SERVER_FOR_THE_BROWSER_TARGET, "-j", str(os.cpu_count() or 2)], env=env)


def write_scan_client_on_the_server_in_the_browser(out):
    scanner = os.path.join(out, "scanner")
    os.makedirs(scanner, exist_ok=True)
    for name in sorted(os.listdir(SCAN_CLIENT_FOLDER)):
        source = os.path.join(SCAN_CLIENT_FOLDER, name)
        if name in MODELS or name.startswith(".") or not os.path.isfile(source):
            continue
        shutil.copyfile(source, os.path.join(scanner, name))
    write_models_as_base64_text(scanner)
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
    arguments = parser.parse_args()

    out = os.path.abspath(arguments.out)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(os.path.join(out, "views"))

    commit = git("rev-parse", arguments.ref)
    env = dict(os.environ)
    build_engine(env)
    build_server_for_the_browser(env)

    has_live_scan_client = write_scan_client_on_the_server_in_the_browser(out)
    has_film = write_film(out)
    write_comparison(out)
    has_playground = write_playground(out)

    site = {"commit": commit, "commit_short": commit[:7], "commit_date": git("log", "-1", "--format=%cs", commit),
            "has_playground": has_playground, "has_live_scan_client": has_live_scan_client, "has_film": has_film}
    render(os.path.join(SITE, "hub.html"), os.path.join(out, "index.html"),
           {"COMMIT": commit, "SITE_JSON": json_for_a_script_tag(site)})
    shutil.copyfile(os.path.join(SITE, "hub.js"), os.path.join(out, "hub.js"))
    shutil.copyfile(os.path.join(SITE, "views", "view.css"), os.path.join(out, "views", "view.css"))
    with open(os.path.join(out, "build.json"), "w", encoding="utf-8") as stamp:
        json.dump({"commit": commit, "built_at": datetime.datetime.now(datetime.timezone.utc).isoformat()}, stamp)

    files = sorted(os.path.relpath(os.path.join(d, f), out) for d, _, names in os.walk(out) for f in names)
    print(json.dumps({"out": out, "commit": commit, "files": files}))


main()
