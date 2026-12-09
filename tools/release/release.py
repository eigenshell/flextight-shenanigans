#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import argparse
import hashlib
import os
import re
import subprocess
import sys
import tempfile

KEY_VARIABLE = "SANCHO_UPDATE_KEY"
MAGIC_LINE = "sancho-update 1"
CHANNELS = ("release", "main")
C_STRING_NUL_BYTES = 1
MANIFEST_MAX = 4096
VERSION_MAX = 48 - C_STRING_NUL_BYTES
BUILD_MAX = 0xFFFFFFFF
URL_MAX = 256 - C_STRING_NUL_BYTES
CHANGELOG_LINE_MAX = 200 - C_STRING_NUL_BYTES
CHANGELOG_MAX = 3072 - C_STRING_NUL_BYTES
VERSION_PATTERN = re.compile(r"[0-9A-Za-z.+_-]+")
URL_PATTERN = re.compile(r"https://[0-9A-Za-z\-._~:/?#\[\]@!$&'()*+,;=%]+")
CI_FORMAT_COMMIT_SUBJECT = "style: clang-format"
MAIN_SUBJECTS_WITHOUT_TAG = 20
SECP256K1_OID_DER = bytes.fromhex("06052b8104000a")
PUBLIC_KEY_BYTES = 65
SCALAR_BYTES = 32
SIG_LINE_BYTES = len("sig ") + 2 * 2 * SCALAR_BYTES + 1
CODENAME = re.compile(r"sancho|quixote", re.IGNORECASE)
SUBJECT_AREAS = re.compile(r"^[\w./-]+(, ?[\w./-]+)*: ")
USER_WORD_FOR = (
    (re.compile(r"\bsancho\b(?![/._-])", re.IGNORECASE), "the scan server"),
    (re.compile(r"\bquixote\b(?![/._-])", re.IGNORECASE), "the scan client"),
)
CHECKOUT_FOLDER_OF_THIS_FILE = os.path.dirname(os.path.abspath(__file__))
STAMP_VERSION_OUTSIDE_GIT = "unknown"


def fail(message):
    sys.exit("release: " + message)


def output_or_exit(arguments, input_bytes=None):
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


def uncompressed_public_point(path):
    der = output_or_exit(["openssl", "ec", "-in", path, "-pubout",
                          "-outform", "DER", "-conv_form", "uncompressed"])
    if SECP256K1_OID_DER not in der:
        fail("the key is not on secp256k1")
    point = point_at_end_of_subject_public_key_info(der)
    if point[0] != 0x04:
        fail("the public key is not an uncompressed point")
    return point


def point_at_end_of_subject_public_key_info(der):
    return der[-PUBLIC_KEY_BYTES:]


def der_length_and_contents_start(data, at):
    first = data[at]
    if first < 0x80:
        return first, at + 1
    count = first & 0x7F
    return int.from_bytes(data[at + 1:at + 1 + count], "big"), at + 1 + count


def der_signature_to_r_then_s(der):
    if der[0] != 0x30:
        fail("the signature is not a DER sequence")
    _, at = der_length_and_contents_start(der, 1)
    numbers = []
    for _ in range(2):
        if der[at] != 0x02:
            fail("the signature's numbers are not DER integers")
        length, at = der_length_and_contents_start(der, at + 1)
        value = int.from_bytes(der[at:at + length], "big")
        at += length
        numbers.append(value.to_bytes(SCALAR_BYTES, "big"))
    return numbers[0] + numbers[1]


def sign_and_verify_r_then_s(path, message):
    with tempfile.TemporaryDirectory() as folder:
        message_path = os.path.join(folder, "signed")
        signature_path = os.path.join(folder, "signature.der")
        public_path = os.path.join(folder, "public.pem")
        with open(message_path, "wb") as f:
            f.write(message)
        output_or_exit(["openssl", "dgst", "-sha256", "-sign", path, "-out",
                        signature_path, message_path])
        output_or_exit(["openssl", "ec", "-in", path, "-pubout", "-out",
                        public_path])
        output_or_exit(["openssl", "dgst", "-sha256", "-verify", public_path,
                        "-signature", signature_path, message_path])
        with open(signature_path, "rb") as f:
            return der_signature_to_r_then_s(f.read())


def git_output_or_none(*arguments):
    try:
        result = subprocess.run(["git", *arguments],
                                cwd=CHECKOUT_FOLDER_OF_THIS_FILE,
                                capture_output=True, text=True,
                                encoding="utf-8", errors="replace")
    except OSError:
        return None
    return result.stdout if result.returncode == 0 else None


def checkout_version_and_build_or_none():
    described = git_output_or_none("describe", "--tags", "--always", "--dirty")
    count = git_output_or_none("rev-list", "--count", "HEAD")
    if described is None or count is None:
        return None
    version = described.strip()
    if re.match(r"v[0-9]", version):
        version = version[1:]
    return version, int(count)


def stamp_text(version, build):
    return "sancho %s build %d" % (version, build)


def write_stamp_header_if_changed(path):
    version, build = (checkout_version_and_build_or_none()
                      or (STAMP_VERSION_OUTSIDE_GIT, 0))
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


def checkout_version_and_build_held_by(image):
    described = checkout_version_and_build_or_none()
    if described is None:
        fail("not a git checkout: pass --version and --build")
    is_shallow = git_output_or_none("rev-parse", "--is-shallow-repository")
    if (is_shallow or "").strip() != "false":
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


def commit_subjects_newest_first(revision_range, limit=None):
    command = ["log", "--no-merges", "--format=%s"]
    if limit is not None:
        command.append("-%d" % limit)
    output = git_output_or_none(*command, revision_range)
    if output is None:
        fail("git log " + revision_range + " failed")
    return [SUBJECT_AREAS.sub("", x) for x in output.splitlines()
            if x != CI_FORMAT_COMMIT_SUBJECT]


def changelog_lines(tag, changelog_file):
    if changelog_file:
        with open(changelog_file, encoding="utf-8") as f:
            return f.read().splitlines()
    if tag:
        if git_output_or_none("rev-parse", "--verify", "--quiet",
                              "refs/tags/" + tag) is None:
            fail("no tag " + tag)
        contents_are_the_tag_s_own_not_its_commit_s = (git_output_or_none(
            "cat-file", "-t", "refs/tags/" + tag) or "").strip() == "tag"
        if contents_are_the_tag_s_own_not_its_commit_s:
            notes = git_output_or_none("tag", "-l", "--format=%(contents)",
                                       tag) or ""
            notes = notes.split("-----BEGIN PGP SIGNATURE-----")[0]
            if notes.strip():
                return notes.splitlines()
        previous = git_output_or_none("describe", "--tags", "--abbrev=0",
                                      tag + "^")
        if previous is None:
            return commit_subjects_newest_first(tag)
        return commit_subjects_newest_first(previous.strip() + ".." + tag)
    last = git_output_or_none("describe", "--tags", "--abbrev=0", "HEAD")
    if last is None:
        return commit_subjects_newest_first("HEAD", MAIN_SUBJECTS_WITHOUT_TAG)
    return commit_subjects_newest_first(last.strip() + "..HEAD")


def clean_changelog_line(text):
    text = "".join(" " if ord(c) < 0x20 or 0x7F <= ord(c) < 0xA0 else c
                   for c in text)
    text = " ".join(text.split())
    data = text.encode("utf-8")[:CHANGELOG_LINE_MAX]
    return data.decode("utf-8", errors="ignore").rstrip()


def in_user_words(text):
    for codename, words in USER_WORD_FOR:
        text = codename.sub(lambda m, w=words: w.capitalize() if m.start() == 0
                            else w, text)
    if CODENAME.search(text):
        print("release: left out of the changelog, it names a codename: " +
              text, file=sys.stderr)
        return ""
    return text


def manifest_head(version, build, channel, image, url):
    return [MAGIC_LINE,
            "version " + version,
            "build %d" % build,
            "channel " + channel,
            "size %d" % len(image),
            "sha256 " + hashlib.sha256(image).hexdigest(),
            "url " + url]


def signed_text(head, lines):
    return "".join(x + "\n" for x in head + ["changelog " + x for x in lines])


def fits_manifest_and_changelog_limits(head, lines):
    manifest_bytes = len(signed_text(head, lines).encode("utf-8")) + \
        SIG_LINE_BYTES
    changelog_bytes = len("\n".join(lines).encode("utf-8"))
    return manifest_bytes <= MANIFEST_MAX and changelog_bytes <= CHANGELOG_MAX


def fit_changelog(head, lines):
    lines = [x for x in (in_user_words(clean_changelog_line(x))
                         for x in lines) if x]
    kept = []
    for index, text in enumerate(lines):
        left = len(lines) - index - 1
        tail = ["and %d more" % left] if left else []
        if not fits_manifest_and_changelog_limits(head, kept + [text] + tail):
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


def put_file_atomically(path, data):
    with open(path + ".tmp", "wb") as f:
        f.write(data)
    os.replace(path + ".tmp", path)


def put_files_then_manifest(out, files, manifest_name, manifest):
    os.makedirs(out, exist_ok=True)
    for name, data in files:
        put_file_atomically(os.path.join(out, name), data)
    manifest_path = os.path.join(out, manifest_name)
    put_file_atomically(manifest_path, manifest)
    return manifest_path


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
        version, build = checkout_version_and_build_held_by(image)
        tag_version = (re.sub(r"^v(?=[0-9])", "", arguments.tag)
                       if arguments.tag else None)
        if arguments.tag and version != tag_version:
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
    signature = sign_and_verify_r_then_s(path, signed.encode("utf-8"))
    manifest = signed + "sig " + signature.hex() + "\n"
    if len(manifest.encode("utf-8")) > MANIFEST_MAX:
        fail("the manifest is over %d bytes" % MANIFEST_MAX)
    public_key = (uncompressed_public_point(path).hex() + "\n").encode()
    manifest_path = put_files_then_manifest(
        arguments.out, [(name, image), ("update.pub", public_key)],
        arguments.channel + ".manifest", manifest.encode("utf-8"))
    print("%s: %s %s build %d, %d bytes, %d changelog lines"
          % (manifest_path, arguments.channel, version, build, len(image),
             len(lines)))


def print_public_key():
    point = uncompressed_public_point(key_path())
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
        write_stamp_header_if_changed(sys.argv[2])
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
