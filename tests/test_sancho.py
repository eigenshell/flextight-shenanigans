# SPDX-License-Identifier: GPL-2.0-or-later
import argparse
import importlib.util
import json
import re
import shutil
import subprocess

import pytest

from tests.conftest import ROOT, needs_cc, run_make

SANCHO = ROOT / "sancho"
PORTAL_PAGES = [SANCHO / "setup" / "portal" / "setup.html"]
ES2015_AND_LATER = re.compile(
    r"=>|`|\b(let|const|class|async|await|import)\b")


def script_of(page):
    return page.read_text().split("<script>", 1)[1].split("</script>", 1)[0]


def test_portal_pages_never_use_inner_html():
    for page in PORTAL_PAGES:
        assert "innerHTML" not in page.read_text(), page


def test_portal_pages_load_no_outside_assets():
    for page in PORTAL_PAGES:
        text = page.read_text()
        for asset in ("src=", "<link", "@import", "url("):
            assert asset not in text, (page, asset)


def test_portal_scripts_are_es5_for_old_captive_web_views():
    for page in PORTAL_PAGES:
        found = ES2015_AND_LATER.search(script_of(page))
        assert found is None, (page, found)


PAGE_STAND_IN = """
const elements = {};
globalThis.window = globalThis;
globalThis.document = {getElementById: (id) => elements[id] ||
  (elements[id] = {value: "", textContent: "", focus() {}})};
const requested = [];
globalThis.fetch = (path) => {
  requested.push(path);
  return new Promise(() => {});
};
"""
TYPE_AND_JOIN = """
const typed = JSON.parse(process.argv[1]);
elements.other.onclick();
for (const field of ["ssid", "name"]) {
  elements[field].value = typed[field];
  elements[field].oninput();
}
const while_typing = elements["form-error"].textContent;
elements.form.onsubmit();
console.log(JSON.stringify({while_typing,
  on_join: elements["form-error"].textContent,
  is_sent: requested.includes("/setup/join")}));
process.stdout.write("", () => process.exit(0));
"""


def type_and_join(ssid, name):
    r = subprocess.run(
        ["node", "-e", PAGE_STAND_IN + script_of(PORTAL_PAGES[0]) +
         TYPE_AND_JOIN, json.dumps({"ssid": ssid, "name": name})],
        capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    return json.loads(r.stdout)


def over_the_limit(whose, excess):
    return ("The %s name is %d over the limit of 32. Accented letters, other "
            "alphabets and emoji count as 2 or more." % (whose, excess))


@pytest.mark.skipif(shutil.which("node") is None, reason="needs node")
@pytest.mark.parametrize("ssid, name, while_typing, on_join", [
    ("a" * 32, "é" * 16, "", ""),
    ("Café Wohnzimmer Ünterstraße 12ä", "",
     over_the_limit("network", 3), over_the_limit("network", 3)),
    ("😀" * 9, "", over_the_limit("network", 4), over_the_limit("network", 4)),
    ("Home", "€" * 11, over_the_limit("scanner", 1),
     over_the_limit("scanner", 1)),
    ("", "", "", "Enter the network name."),
])
def test_the_portal_says_how_far_a_name_is_over_the_limit(
        ssid, name, while_typing, on_join):
    assert type_and_join(ssid, name) == {
        "while_typing": while_typing, "on_join": on_join,
        "is_sent": on_join == ""}


def test_no_portal_field_cuts_a_name_by_another_measure_than_the_check():
    for page in PORTAL_PAGES:
        assert "maxlength" not in page.read_text(), page


def define_value(header, name):
    text = header.read_text()
    return int(re.search(r"#define %s (\d+)" % name, text).group(1))


def test_sancho_takes_at_least_the_focus_crops_libft_plans():
    libft_plan = ROOT / "libft" / "plan" / "ft_focus_probe.h"
    sancho_queue = SANCHO / "core" / "sc_queue.h"
    assert define_value(libft_plan, "FT_PROBE_CROPS_MAX") <= \
        define_value(sancho_queue, "SC_FOCUS_CROPS_IN_ALL_MAX")


def load_release_py():
    spec = importlib.util.spec_from_file_location(
        "release", ROOT / "tools" / "release" / "release.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def release_arguments(tmp_path, out):
    image = tmp_path / "sancho.bin"
    image.write_bytes(b"\x01" * 5000)
    changelog = tmp_path / "changelog.txt"
    changelog.write_text("a change\n")
    return argparse.Namespace(
        image=str(image), version="1.0.0", build=1, channel="release",
        url_base="https://update.example/sancho", out=str(out), tag=None,
        changelog=str(changelog))


def test_a_release_cut_short_at_the_image_leaves_no_manifest(
        tmp_path, monkeypatch):
    key = tmp_path / "key.pem"
    subprocess.run(["openssl", "ecparam", "-name", "secp256k1", "-genkey",
                    "-noout", "-out", str(key)], check=True)
    monkeypatch.setenv("SANCHO_UPDATE_KEY", str(key))
    release = load_release_py()
    out = tmp_path / "out"
    put = release.put_file_atomically

    def put_failing_at_the_image(path, data):
        if path.endswith(".bin"):
            raise OSError("cut short")
        put(path, data)

    monkeypatch.setattr(release, "put_file_atomically",
                        put_failing_at_the_image)
    with pytest.raises(OSError):
        release.publish(release_arguments(tmp_path, out))
    assert not (out / "release.manifest").exists()
    monkeypatch.setattr(release, "put_file_atomically", put)
    release.publish(release_arguments(tmp_path, out))
    assert sorted(p.name for p in out.iterdir()) == [
        "release.manifest", "sancho-1.0.0.bin", "update.pub"]


@pytest.mark.parametrize("subject, line", [
    ("Sancho runs on Windows again", "The scan server runs on Windows again"),
    ("sancho, quixote: the ledger keeps the whole task id",
     "the ledger keeps the whole task id"),
    ("qx, Quixote's command line: status over Sancho's API",
     "qx, the scan client's command line: status over the scan server's API"),
])
def test_the_changelog_says_what_users_call_it(subject, line):
    release = load_release_py()
    assert release.fit_changelog(
        [], [release.SUBJECT_AREAS.sub("", subject)]) == [line]


def test_a_line_the_changelog_cannot_reword_is_left_out(capsys):
    release = load_release_py()
    assert release.fit_changelog(
        [], ["Dissolve ftio into sancho/", "a change"]) == ["a change"]
    assert "Dissolve ftio into sancho/" in capsys.readouterr().err
