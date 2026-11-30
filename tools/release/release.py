#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Sign a Sancho image and write its channel's manifest.

The manifest format and what is signed: sancho/update/sc_update.h. In short, the
manifest's lines up to the sig line (magic, version, build, channel,
size, sha256, url, changelog lines) are signed with ECDSA on secp256k1
over their SHA-256; sig is r then s as 128 hex digits.

    SANCHO_UPDATE_KEY=/path/to/key.pem \\
    tools/release/release.py --image build/sancho.bin \\
        --channel release --url-base https://<update domain>/sancho/release \\
        --out dist/release [--tag v1.0.0-alpha2 | --changelog FILE]

Version and build: this checkout's, as the build stamped them into the
image (see stamp below), so the firmware that installed the update
reports the manifest's version and build and is not offered it again.
They are `git describe --tags --always --dirty` without a tag's leading
"v" (v1.0.0-alpha2 -> 1.0.0-alpha2; between tags
1.0.0-alpha2-5-g1a2b3c4; no tag yet: the commit's short hash) and
`git rev-list --count HEAD` (the commit count: it only grows along main,
so a higher build is a newer one; sancho/update/sc_update.h offers only a
higher build on the channel a Sancho runs, any build after the user
switched channel). Refused unless the checkout is complete (not
shallow: the count would be wrong), clean (no "-dirty"), and the image
holds the stamp's text ("sancho <version> build <build>"): an image
built from another commit is never published under this one's number.
--version V --build N (both) skip all that, for rehearsals with an
image that is no build (ftwebd_fake --update-dir).

writes into --out:
    <channel>.manifest        the signed manifest
    sancho-<version>.bin      the image, under the name the url ends in
    update.pub                the public key, 130 hex digits (ftwebd_fake's
                              --update-dir reads it; the firmware has it
                              compiled in)

    tools/release/release.py stamp FILE.h
writes this checkout's version and build as C (SC_VERSION, SC_BUILD,
SC_STAMP), rewriting FILE.h only when they changed: sancho/server's
Makefile (ftwebd_fake) and sancho/pico's CMake run it at every build.
Outside a git checkout: "unknown", build 0.

    SANCHO_UPDATE_KEY=... tools/release/release.py public-key
prints the public key as hex and as a C initializer (to compile in).

The private key (PEM, secp256k1) is only ever named by the environment
variable SANCHO_UPDATE_KEY and never lives in the repository. Make one,
once, on a machine you trust:
    openssl ecparam -name secp256k1 -genkey -noout -out sancho-update.pem
Self-builders make their own and compile its public key in (spec D3).

Changelog: --changelog FILE (one line each), else for --tag the tag's own
notes (an annotated tag), else the commit subjects since the previous tag
(merges and CI's "style: clang-format" left out); without --tag (main) the subjects since the last tag,
or the last 20 when there is none. Lines are trimmed to fit the
manifest's limits; what does not fit becomes "and N more".

CI (not wired here; the key would be a Forgejo secret written to a 0600
file for the one step, and the upload is the hosting's, spec D1). The
checkout needs the whole history and the tags (fetch-depth: 0), the
image built in it:
    on a tag v*:        release.py --channel release --tag "$GITHUB_REF_NAME" ...
    on green main:      release.py --channel main ...
then upload --out to the update domain: the image first, the manifest
last (a Sancho never sees a manifest whose image is not there yet).

Only python3's standard library and the openssl command.
"""

import argparse
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile

KEY_VARIABLE = "SANCHO_UPDATE_KEY"
MAGIC_LINE = "sancho-update 1"
CHANNELS = ("release", "main")
# the limits of sancho/update/sc_update.h (NUL included there, hence the - 1)
MANIFEST_MAX = 4096
VERSION_MAX = 48 - 1
BUILD_MAX = 0xFFFFFFFF
URL_MAX = 256 - 1
CHANGELOG_LINE_MAX = 200 - 1
CHANGELOG_MAX = 3072 - 1
VERSION_PATTERN = re.compile(r"[0-9A-Za-z.+_-]+")
URL_PATTERN = re.compile(r"https://[0-9A-Za-z\-._~:/?#\[\]@!$&'()*+,;=%]+")
# the commit CI's format job makes (.forgejo/workflows/ci.yml): no news
FORMAT_COMMIT_SUBJECT = "style: clang-format"
# the subjects a main build lists when no tag exists yet
MAIN_SUBJECTS_WITHOUT_TAG = 20
# secp256k1's object identifier (1.3.132.0.10) as DER
SECP256K1_OID_DER = bytes.fromhex("06052b8104000a")
PUBLIC_KEY_BYTES = 65
SCALAR_BYTES = 32
# this file's folder: git asks about the checkout it lives in, wherever
# it is run from
HERE = os.path.dirname(os.path.abspath(__file__))
# what stamp writes when there is no git checkout (a source archive)
UNKNOWN_VERSION = "unknown"


def fail(message):
    sys.exit("release: " + message)


def run(arguments, input_bytes=None):
    """The command's standard output; exits on a failure."""
    result = subprocess.run(arguments, input=input_bytes, capture_output=True)
    if result.returncode != 0:
        fail(" ".join(arguments[:2]) + ": " +
             result.stderr.decode(errors="replace").strip())
    return result.stdout


def key_path():
    path = os.environ.get(KEY_VARIABLE, "")
    if not path:
        fail(KEY_VARIABLE + " names no key (the private key's PEM file)")
    if not os.path.isfile(path):
        fail(KEY_VARIABLE + ": no file at " + path)
    return path


def public_key(path):
    """The key's public point, uncompressed (0x04, x, y): 65 bytes."""
    der = run(["openssl", "ec", "-in", path, "-pubout", "-outform", "DER",
               "-conv_form", "uncompressed"])
    if SECP256K1_OID_DER not in der:
        fail("the key is not on secp256k1")
    # SubjectPublicKeyInfo ends with the BIT STRING of the point
    point = der[-PUBLIC_KEY_BYTES:]
    if point[0] != 0x04:
        fail("the public key is not an uncompressed point")
    return point


def der_length(data, at):
    """A DER length at data[at]: (length, where its contents start)."""
    first = data[at]
    if first < 0x80:
        return first, at + 1
    count = first & 0x7F
    return int.from_bytes(data[at + 1:at + 1 + count], "big"), at + 1 + count


def raw_signature(der):
    """openssl's DER ECDSA signature (SEQUENCE of r and s) as r then s,
    32 bytes each, big-endian."""
    if der[0] != 0x30:
        fail("the signature is not a DER sequence")
    _, at = der_length(der, 1)
    numbers = []
    for _ in range(2):
        if der[at] != 0x02:
            fail("the signature's numbers are not DER integers")
        length, at = der_length(der, at + 1)
        value = int.from_bytes(der[at:at + length], "big")
        at += length
        numbers.append(value.to_bytes(SCALAR_BYTES, "big"))
    return numbers[0] + numbers[1]


def sign(path, message):
    """message signed with the key at path (ECDSA, SHA-256): r then s,
    checked once with the public key before it is returned."""
    with tempfile.TemporaryDirectory() as folder:
        message_path = os.path.join(folder, "signed")
        signature_path = os.path.join(folder, "signature.der")
        public_path = os.path.join(folder, "public.pem")
        with open(message_path, "wb") as f:
            f.write(message)
        run(["openssl", "dgst", "-sha256", "-sign", path, "-out",
             signature_path, message_path])
        run(["openssl", "ec", "-in", path, "-pubout", "-out", public_path])
        run(["openssl", "dgst", "-sha256", "-verify", public_path,
             "-signature", signature_path, message_path])
        with open(signature_path, "rb") as f:
            return raw_signature(f.read())


def git(*arguments):
    """git's output about this file's checkout, or None when git refuses
    (no such tag, no repo, no git)."""
    try:
        result = subprocess.run(["git", *arguments], cwd=HERE,
                                capture_output=True, text=True,
                                encoding="utf-8", errors="replace")
    except OSError:
        return None
    return result.stdout if result.returncode == 0 else None


def describe():
    """This checkout's (version, build): git describe without a tag's
    leading "v", and the commit count. None outside a git checkout."""
    described = git("describe", "--tags", "--always", "--dirty")
    count = git("rev-list", "--count", "HEAD")
    if described is None or count is None:
        return None
    version = described.strip()
    if re.match(r"v[0-9]", version):
        version = version[1:]
    return version, int(count)


def stamp_text(version, build):
    """The stamp both the image and the manifest are held to: one text
    release.py can find in an image."""
    return "sancho %s build %d" % (version, build)


def write_stamp(path):
    """This checkout's version and build as a C header at path; the file
    is left alone when it says that already (make and ninja then rebuild
    nothing)."""
    version, build = describe() or (UNKNOWN_VERSION, 0)
    text = (
        "/* SPDX-License-Identifier: GPL-2.0-or-later */\n"
        "/* Sancho's version and build, from git: written by\n"
        " * tools/release/release.py stamp at every build, never kept in\n"
        " * git. The update manifest carries the same (release.py). */\n"
        "#ifndef SC_VERSION_H\n"
        "#define SC_VERSION_H\n"
        "\n"
        "/* git describe, a tag's leading \"v\" dropped */\n"
        "#define SC_VERSION \"%s\"\n"
        "/* the commit count: higher is newer */\n"
        "#define SC_BUILD %d\n"
        "/* both in one text an image holds (release.py checks it) */\n"
        "#define SC_STAMP \"%s\"\n"
        "\n"
        "#endif\n" % (version, build, stamp_text(version, build)))
    try:
        with open(path, encoding="utf-8") as f:
            if f.read() == text:
                return
    except OSError:
        pass
    with open(path + ".tmp", "w", encoding="utf-8") as f:
        f.write(text)
    os.replace(path + ".tmp", path)


def checkout_build(image):
    """The (version, build) to publish image under: this checkout's,
    refused unless the checkout is whole and clean and the image holds
    its stamp."""
    described = describe()
    if described is None:
        fail("not a git checkout: pass --version and --build")
    if (git("rev-parse", "--is-shallow-repository") or "").strip() != "false":
        fail("a shallow checkout counts its commits wrong: fetch the whole "
             "history (fetch-depth: 0)")
    version, build = described
    if version.endswith("-dirty"):
        fail("the checkout has uncommitted changes (" + version + "): "
             "publish a commit")
    if stamp_text(version, build).encode("ascii") not in image:
        fail("the image does not hold \"" + stamp_text(version, build) +
             "\": it is not this checkout's build (rebuild it here)")
    return version, build


def subjects(revision_range, limit=None):
    """The subjects of the range's commits, newest first: merges and
    CI's own format commits left out."""
    command = ["log", "--no-merges", "--format=%s"]
    if limit is not None:
        command.append("-%d" % limit)
    output = git(*command, revision_range)
    if output is None:
        fail("git log " + revision_range + " failed")
    return [x for x in output.splitlines() if x != FORMAT_COMMIT_SUBJECT]


def changelog_lines(tag, changelog_file):
    if changelog_file:
        with open(changelog_file, encoding="utf-8") as f:
            return f.read().splitlines()
    if tag:
        if git("rev-parse", "--verify", "--quiet",
               "refs/tags/" + tag) is None:
            fail("no tag " + tag)
        # an annotated tag's notes (a lightweight tag has none: its
        # commit's message would come back, so the type is asked first)
        if (git("cat-file", "-t", "refs/tags/" + tag) or "").strip() == "tag":
            notes = git("tag", "-l", "--format=%(contents)", tag) or ""
            notes = notes.split("-----BEGIN PGP SIGNATURE-----")[0]
            if notes.strip():
                return notes.splitlines()
        previous = git("describe", "--tags", "--abbrev=0", tag + "^")
        if previous is None:
            return subjects(tag)
        return subjects(previous.strip() + ".." + tag)
    last = git("describe", "--tags", "--abbrev=0", "HEAD")
    if last is None:
        return subjects("HEAD", MAIN_SUBJECTS_WITHOUT_TAG)
    return subjects(last.strip() + "..HEAD")


def clean_line(text):
    """One changelog line as the manifest takes it: control characters
    and tabs as spaces, spaces collapsed, cut to the line limit (a
    character cut in half is dropped)."""
    text = "".join(" " if ord(c) < 0x20 or 0x7F <= ord(c) < 0xA0 else c
                   for c in text)
    text = " ".join(text.split())
    data = text.encode("utf-8")[:CHANGELOG_LINE_MAX]
    return data.decode("utf-8", errors="ignore").rstrip()


def manifest_head(version, build, channel, image, url):
    return [MAGIC_LINE,
            "version " + version,
            "build %d" % build,
            "channel " + channel,
            "size %d" % len(image),
            "sha256 " + hashlib.sha256(image).hexdigest(),
            "url " + url]


def signed_text(head, lines):
    """The manifest's signed part: every line before sig, each with its
    newline."""
    return "".join(x + "\n" for x in head + ["changelog " + x for x in lines])


def fits(head, lines):
    """Whether a manifest of head and these changelog lines keeps both
    limits: its whole length (with the sig line) and the changelog's."""
    manifest_bytes = len(signed_text(head, lines).encode("utf-8")) + \
        len("sig ") + 2 * 2 * SCALAR_BYTES + 1
    changelog_bytes = len("\n".join(lines).encode("utf-8"))
    return manifest_bytes <= MANIFEST_MAX and changelog_bytes <= CHANGELOG_MAX


def fit_changelog(head, lines):
    """As many of lines as fit, in order; the rest said as "and N more"
    (the line before always left room for it)."""
    lines = [x for x in (clean_line(x) for x in lines) if x]
    kept = []
    for index, text in enumerate(lines):
        left = len(lines) - index - 1
        tail = ["and %d more" % left] if left else []
        if not fits(head, kept + [text] + tail):
            return kept + ["and %d more" % (len(lines) - index)]
        kept.append(text)
    return kept


def check_fields(version, build, channel, url):
    if len(version) > VERSION_MAX or not VERSION_PATTERN.fullmatch(version):
        fail("version must be 1..%d of [0-9A-Za-z.+_-]" % VERSION_MAX)
    if not 1 <= build <= BUILD_MAX:
        fail("build must be 1..%d" % BUILD_MAX)
    if channel not in CHANNELS:
        fail("channel must be release or main")
    if len(url) > URL_MAX or not URL_PATTERN.fullmatch(url):
        fail("the image's url must be https:// and under %d characters"
             % (URL_MAX + 1))


def publish(arguments):
    path = key_path()
    with open(arguments.image, "rb") as f:
        image = f.read()
    if not image:
        fail("the image is empty")
    if len(image) > 0xFFFFFFFF:
        fail("the image is over 4 GB")
    if (arguments.version is None) != (arguments.build is None):
        fail("--version and --build go together (neither: this checkout's)")
    if arguments.version is None:
        version, build = checkout_build(image)
        # a release is its tag's commit (v1.0.0-alpha2 -> 1.0.0-alpha2)
        if arguments.tag and version != re.sub(r"^v(?=[0-9])", "",
                                               arguments.tag):
            fail("the checkout is " + version + ", not the tag " +
                 arguments.tag)
    else:
        version, build = arguments.version, arguments.build
    name = "sancho-%s.bin" % version
    url = arguments.url_base.rstrip("/") + "/" + name
    check_fields(version, build, arguments.channel, url)
    head = manifest_head(version, build, arguments.channel, image, url)
    lines = fit_changelog(head, changelog_lines(arguments.tag,
                                                arguments.changelog))
    signed = signed_text(head, lines)
    signature = sign(path, signed.encode("utf-8"))
    manifest = signed + "sig " + signature.hex() + "\n"
    if len(manifest.encode("utf-8")) > MANIFEST_MAX:
        fail("the manifest is over %d bytes" % MANIFEST_MAX)
    os.makedirs(arguments.out, exist_ok=True)
    image_path = os.path.join(arguments.out, name)
    if os.path.abspath(arguments.image) != os.path.abspath(image_path):
        shutil.copyfile(arguments.image, image_path)
    with open(os.path.join(arguments.out, "update.pub"), "w") as f:
        f.write(public_key(path).hex() + "\n")
    # last: a reader of the folder never finds a manifest without its image
    manifest_path = os.path.join(arguments.out, arguments.channel + ".manifest")
    with open(manifest_path + ".tmp", "wb") as f:
        f.write(manifest.encode("utf-8"))
    os.replace(manifest_path + ".tmp", manifest_path)
    print("%s: %s %s build %d, %d bytes, %d changelog lines"
          % (manifest_path, arguments.channel, version, build, len(image),
             len(lines)))


def print_public_key():
    point = public_key(key_path())
    print(point.hex())
    rows = [", ".join("0x%02x" % b for b in point[i:i + 8])
            for i in range(0, len(point), 8)]
    print("/* the update key (tools/release/release.py public-key) */")
    print("static const uint8_t UPDATE_PUBLIC_KEY[%d] = {" % len(point))
    print(",\n".join("  " + row for row in rows))
    print("};")


def main():
    if len(sys.argv) == 2 and sys.argv[1] == "public-key":
        print_public_key()
        return
    if len(sys.argv) == 3 and sys.argv[1] == "stamp":
        write_stamp(sys.argv[2])
        return
    parser = argparse.ArgumentParser(
        description="sign a Sancho image, write its channel's manifest "
                    "(the key: $" + KEY_VARIABLE + "; usage: see the top "
                    "of this file)")
    parser.add_argument("--image", required=True)
    parser.add_argument("--version",
                        help="with --build: not this checkout's (rehearsals)")
    parser.add_argument("--build", type=int,
                        help="with --version: not this checkout's")
    parser.add_argument("--channel", required=True, choices=CHANNELS)
    parser.add_argument("--url-base", required=True,
                        help="https://... where the image will be served")
    parser.add_argument("--out", required=True)
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--tag", help="the release's tag (its notes)")
    group.add_argument("--changelog", help="a file, one line each")
    publish(parser.parse_args())


if __name__ == "__main__":
    main()
