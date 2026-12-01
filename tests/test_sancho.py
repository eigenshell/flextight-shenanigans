# SPDX-License-Identifier: GPL-2.0-or-later
import re
import subprocess

from tests.conftest import ROOT, needs_cc

SANCHO = ROOT / "sancho"
PORTAL_PAGES = [SANCHO / "setup" / "portal" / "setup.html",
                SANCHO / "setup" / "portal" / "microcode.html"]
ES2015_AND_LATER = re.compile(
    r"=>|`|\b(let|const|class|async|await|import)\b")


def script_of(page):
    return page.read_text().split("<script>", 1)[1].split("</script>", 1)[0]


@needs_cc
def test_sancho_unit_tests():
    r = subprocess.run(["make", "-C", str(SANCHO), "test"],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr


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


def define_value(header, name):
    text = header.read_text()
    return int(re.search(r"#define %s (\d+)" % name, text).group(1))


def test_sancho_takes_as_many_focus_crops_as_libft_plans():
    libft_plan = ROOT / "libft" / "plan" / "ft_focus_search.h"
    sancho_queue = SANCHO / "core" / "sc_queue.h"
    assert define_value(libft_plan, "FT_SEARCH_CROPS_MAX") == \
        define_value(sancho_queue, "SC_FOCUS_CROPS_MAX")
