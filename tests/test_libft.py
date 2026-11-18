# SPDX-License-Identifier: GPL-2.0-or-later
"""Run libft's C unit tests (libft/test) from pytest."""
import shutil
import subprocess
from pathlib import Path

import pytest

LIBFT = Path(__file__).resolve().parent.parent / "libft"
# libft's components (libft/libft.mk), one -I each
LIBFT_INC = [a for d in ("core", "codec", "science", "plan", "host")
             for a in ("-I", str(LIBFT / d))]
needs_cc = pytest.mark.skipif(
    shutil.which("make") is None or shutil.which("cc") is None,
    reason="needs make and a C compiler")


@needs_cc
def test_libft_unit_tests():
    r = subprocess.run(["make", "-C", str(LIBFT), "test"],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr


import zlib


@needs_cc
def test_png_writer_decodes_with_zlib(tmp_path):
    r = subprocess.run(["make", "-C", str(LIBFT), "libft.a"],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    exe = LIBFT / "test" / "png_dump"
    r = subprocess.run(["cc", "-std=c99", *LIBFT_INC, "-o", str(exe),
                        str(LIBFT / "test" / "png_dump.c"),
                        str(LIBFT / "libft.a"), "-lm"],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    out = tmp_path / "t.png"
    subprocess.run([str(exe), str(out)], check=True)
    data = out.read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    pos, chunks = 8, []
    while pos < len(data):
        n = int.from_bytes(data[pos:pos + 4], "big")
        typ, body = data[pos + 4:pos + 8], data[pos + 8:pos + 8 + n]
        crc = int.from_bytes(data[pos + 8 + n:pos + 12 + n], "big")
        assert zlib.crc32(typ + body) == crc, typ
        chunks.append((typ, body))
        pos += 12 + n
    assert [c[0] for c in chunks] == [b"IHDR", b"IDAT", b"IEND"]
    ihdr = chunks[0][1]
    assert int.from_bytes(ihdr[:4], "big") == 3
    assert int.from_bytes(ihdr[4:8], "big") == 2
    assert ihdr[8:] == bytes([8, 2, 0, 0, 0])
    assert zlib.decompress(chunks[1][1]) == bytes(
        [0, 255, 0, 0, 0, 255, 0, 0, 0, 255,
         0, 10, 20, 30, 40, 50, 60, 70, 80, 90])


import zipfile


@needs_cc
def test_zip_opens_with_zipfile(tmp_path):
    r = subprocess.run(["make", "-C", str(LIBFT), "test/test_zip"],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    out = tmp_path / "t.zip"
    subprocess.run([str(LIBFT / "test" / "test_zip"), str(out)], check=True)
    with zipfile.ZipFile(out) as z:
        assert z.testzip() is None              # every CRC right
        assert z.namelist() == ["frame01.jpg", "frame01.jpg.txt"]
        assert z.read("frame01.jpg") == b"\xff\xd8\xff\xd9"
        assert z.read("frame01.jpg.txt") == b"emulsion=x\n"
        info = z.getinfo("frame01.jpg")
        assert info.compress_type == zipfile.ZIP_STORED
        assert info.date_time == (1980, 1, 1, 0, 0, 0)


import re
import shlex

# The Windows box has no make: ft/build.bat and sancho/server/build.bat
# list their sources by hand. These checks keep them equal to the
# Makefiles (ft/Makefile, sancho/sources.mk, libft/sources.mk) and make
# sure what they list links.
ROOT = LIBFT.parent
FT_DIR = ROOT / "ft"
FTIO = ROOT / "ftio"
SERVER = ROOT / "sancho" / "server"
BUILD_BAT = FT_DIR / "build.bat"
SERVER_BAT = SERVER / "build.bat"
PROJECT_SYM = re.compile(r"(?:ft|ring|worker|sc)_\w+")
needs_nm = pytest.mark.skipif(
    shutil.which("make") is None or shutil.which("cc") is None or
    shutil.which("nm") is None,
    reason="needs make, a C compiler and nm")


def _bat_lines(bat, marker):
    """a build.bat's compile lines: those naming marker (not the REMs)"""
    return [l for l in bat.read_text().splitlines()
            if marker in l and not l.lstrip().upper().startswith("REM")]


def _bat_files(bat, line):
    """every .c the line names, as an absolute path; %LIBFT% and the like
    take the defaults the .bat sets ("if not defined X set X=...")"""
    dirs = dict(re.findall(r"^if not defined (\w+) set \1=(\S+)$",
                           bat.read_text(), re.M))
    files = set()
    for word in line.split():
        if word.endswith(".c"):
            word = re.sub(r"%(\w+)%", lambda m: dirs[m.group(1)], word)
            files.add((bat.parent / word.replace("\\", "/")).resolve())
    return files


def _make_list(directory, variable):
    """a Makefile variable, as make itself expands it, as absolute paths"""
    r = subprocess.run(["make", "-s", "--no-print-directory",
                        "-C", str(directory),
                        "--eval", f"print-list: ; @echo $({variable})",
                        "print-list"],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    return {(directory / f).resolve() for f in r.stdout.split()}


def _libft_linked(directory, program, tmp_path):
    """the libft units the Makefile's program takes from libft.a: its own
    link line (make -n), linked into tmp_path with a map of the archive
    members it pulled"""
    r = subprocess.run(["make", "-C", str(LIBFT), "libft.a"],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    r = subprocess.run(["make", "-n", "-B", "--no-print-directory",
                        "-C", str(directory), program],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    link = [l for l in r.stdout.splitlines() if f" -o {program} " in l]
    assert len(link) == 1, r.stdout
    args = shlex.split(link[0])
    args[args.index("-o") + 1] = str(tmp_path / program)
    link_map = tmp_path / (program + ".map")
    r = subprocess.run(args + [f"-Wl,-Map={link_map}"], cwd=directory,
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    pulled = set(re.findall(r"libft\.a\((\w+)\.o\)", link_map.read_text()))
    return {s for s in _make_list(LIBFT, "SRC") if s.stem in pulled}


def _check_links(tmp_path, compiled, scanned):
    """compile the files in compiled; every project symbol they leave
    undefined, or that a file in scanned calls (in its text: those need
    <windows.h>, or have Windows-only branches), must be defined by one
    of the compiled ones"""
    objs = []
    for s in sorted(compiled):
        o = tmp_path / (s.stem + ".o")
        r = subprocess.run(["cc", "-std=c99", "-c", *LIBFT_INC,
                            "-I", str(FTIO), "-I", str(ROOT / "sancho"),
                            "-o", str(o), str(s)],
                           capture_output=True, text=True)
        assert r.returncode == 0, r.stderr
        objs.append(str(o))

    def syms(*flags):
        r = subprocess.run(["nm", *flags, *objs], capture_output=True,
                           text=True, check=True)
        return {f.split()[-1] for f in r.stdout.splitlines()
                if f.strip() and not f.endswith(":")}

    text = "".join(f.read_text() for f in sorted(scanned))
    wanted = syms("-u") | set(re.findall(r"\b(%s)\s*\(" % PROJECT_SYM.pattern,
                                         text))
    missing = {s for s in wanted - syms("--defined-only")
               if PROJECT_SYM.fullmatch(s)}
    return missing


def _assert_same(bat, listed, wanted):
    assert listed == wanted, (f"{bat} lacks {sorted(map(str, wanted - listed))}"
                              f"; has extra {sorted(map(str, listed - wanted))}")


@needs_nm
def test_build_bat_links(tmp_path):
    """ft/build.bat: the cl and the mingw line name the same sources, the
    Makefile's (ftio's Windows files for its POSIX ones) and the libft units
    ft links; and that list links"""
    lines = _bat_lines(BUILD_BAT, " main.c ")
    assert len(lines) == 2   # cl and mingw
    cl, mingw = (_bat_files(BUILD_BAT, l) for l in lines)
    assert cl == mingw, (f"only on the cl line: {sorted(cl - mingw)}; "
                         f"only on the mingw line: {sorted(mingw - cl)}")
    # ftio's Windows side (io_scsi.h, io_host.h); the POSIX files and
    # sgio.c are Linux's
    posix = {FTIO / "io_scsi_posix.c", FTIO / "io_host_posix.c",
             FTIO / "sgio.c"}
    win = {FTIO / "io_scsi_win.c", FTIO / "io_host_win.c"}
    make_src = _make_list(FT_DIR, "SRC")
    assert posix <= make_src
    # first what the Makefile names itself (ft's, Sancho's, libft/host's),
    # then the units libft.a gives ft
    libft_src = _make_list(LIBFT, "SRC")
    _assert_same("build.bat", mingw - libft_src,
                 (make_src - posix) | win)
    _assert_same("build.bat", mingw & libft_src,
                 _libft_linked(FT_DIR, "ft", tmp_path))
    # every ft/*.c is on the line
    own = {f for f in mingw if f.parent == FT_DIR}
    assert own == set(FT_DIR.glob("*.c"))
    windows = own | win
    missing = _check_links(tmp_path, mingw - windows, windows)
    assert not missing, f"build.bat lacks the sources of {sorted(missing)}"


def _libft_defining(archive, libft_src):
    """the libft units that define an ft_ symbol archive leaves undefined"""
    def nm(*args):
        r = subprocess.run(["nm", *args], capture_output=True, text=True,
                           check=True)
        return r.stdout.splitlines()
    wanted = {l.split()[-1] for l in nm("-u", str(archive))
              if l.split() and l.split()[-1].startswith("ft_")}
    member, stems = None, set()
    for l in nm("--defined-only", str(LIBFT / "libft.a")):
        if l.endswith(".o:"):
            member = l[:-3]
        elif l.split() and l.split()[-1] in wanted:
            stems.add(member)
    return {s for s in libft_src if s.stem in stems}


@needs_nm
def test_server_build_bat_links(tmp_path):
    """sancho/server/build.bat: the Makefile's files, Sancho's (both lists
    of sancho/sources.mk: ftwebd links libsancho.a there), ftio's Windows
    side for the POSIX one, and the libft units ftwebd links; and that
    list links"""
    lines = _bat_lines(SERVER_BAT, " ftwebd.c ")
    assert len(lines) == 1   # mingw only (pthreads, dirent)
    bat = _bat_files(SERVER_BAT, lines[0])
    sancho = ROOT / "sancho"
    r = subprocess.run(["make", "-C", str(sancho), "libsancho.a"],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    units = (_make_list(sancho, "SANCHO_UNITS") |
             _make_list(sancho, "SANCHO_HOST_UNITS"))
    win = {FTIO / "io_scsi_win.c", FTIO / "io_host_win.c"}
    libft_src = _make_list(LIBFT, "SRC")
    # Windows has no network output: net_win.c refuses for net.c
    server = (_make_list(SERVER, "SRC") - {SERVER / "net.c"}) | \
        {SERVER / "net_win.c"}
    _assert_same("sancho/server/build.bat", bat - libft_src,
                 server | units | win)
    # the units ftwebd's link pulls, and those every Sancho unit on the
    # line needs (a .c on the line is linked whole, used or not)
    _assert_same("sancho/server/build.bat", bat & libft_src,
                 _libft_linked(SERVER, "ftwebd", tmp_path) |
                 _libft_defining(sancho / "libsancho.a", libft_src))
    own = {f for f in bat if f.parent == SERVER}
    scanned = own | win
    missing = _check_links(tmp_path, bat - scanned, scanned)
    assert not missing, f"build.bat lacks the sources of {sorted(missing)}"
