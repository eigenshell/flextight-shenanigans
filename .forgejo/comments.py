#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import ast
import io
import os
import re
import subprocess
import sys
import tokenize

BASELINE_PATH = ".forgejo/comments-baseline.txt"

LICENSE_LINE = re.compile(r"SPDX-License-Identifier: [A-Za-z0-9.+-]+")
TOOL_DIRECTIVES = [
    re.compile(r"clang-format (on|off)"),
    re.compile(r"NOLINT(NEXTLINE|BEGIN|END)?\([a-z0-9.,*-]+\)"),
    re.compile(r"noqa: [A-Z]+[0-9]+(, ?[A-Z]+[0-9]+)*"),
    re.compile(r"type: ignore\[[a-z-]+(, ?[a-z-]+)*\]"),
    re.compile(r"pylint: disable=[a-z-]+(,[a-z-]+)*"),
    re.compile(r"fmt: (on|off|skip)"),
    re.compile(r"shellcheck disable=SC[0-9]+(,SC[0-9]+)*"),
    re.compile(r"eslint-disable(-next-line|-line)? [a-z@/-]+(, ?[a-z@/-]+)*"),
    re.compile(r"eslint-enable [a-z@/-]+(, ?[a-z@/-]+)*"),
]

C_FAMILY = {".c", ".h"}
WGSL_FAMILY = {".wgsl"}
JS_FAMILY = {".js", ".mjs"}
HASH_FAMILY = {".sh", ".mk", ".yml", ".yaml", ".toml", ".service"}
HASH_NAMES = {"Makefile", "CMakeLists.txt", ".gitignore", ".clang-format"}
MARKUP_FAMILY = {".html", ".md"}
BATCH_FAMILY = {".bat"}

JS_REGEX_FOLLOWS = set("(,=:[!&|?{};+-*%<>~^")
JS_REGEX_KEYWORDS = {"return", "typeof", "case", "do", "else", "in", "of",
                     "new", "delete", "void", "throw", "yield", "await"}
SHADER_NAME_LAST_WORDS = {"shader", "wgsl"}
JS_NAME_LAST_WORDS = {"js"}
NAME_BEFORE_ASSIGNMENT = re.compile(r"([A-Za-z_$][A-Za-z0-9_$]*)\s*=\s*$")
JS_ASSIGNMENT_LOOKBEHIND = 200
C_QUOTES = "\"'"
WGSL_HAS_NO_STRING_OR_CHARACTER_LITERALS = ""


def language_of(path):
    name = os.path.basename(path)
    extension = os.path.splitext(name)[1]
    if extension in C_FAMILY:
        return "c"
    if extension in WGSL_FAMILY:
        return "wgsl"
    if extension in JS_FAMILY:
        return "js"
    if extension == ".py":
        return "python"
    if extension in HASH_FAMILY or name in HASH_NAMES:
        return "hash"
    if extension in MARKUP_FAMILY:
        return "markup"
    if extension in BATCH_FAMILY:
        return "batch"
    return None


def line_number_at(text, offset):
    return text.count("\n", 0, offset) + 1


def comment_lines(text, start, end):
    first_line = line_number_at(text, start)
    lines = text[start:end].split("\n")
    return [(first_line + index, line) for index, line in enumerate(lines)]


def skip_quoted(text, position, quote):
    position += 1
    while position < len(text) and text[position] != quote:
        if text[position] == "\\":
            position += 1
        elif text[position] == "\n" and quote != "`":
            break
        position += 1
    return position + 1


def skip_js_regex(text, position):
    position += 1
    in_class = False
    while position < len(text) and text[position] != "\n":
        character = text[position]
        if character == "\\":
            position += 1
        elif character == "[":
            in_class = True
        elif character == "]":
            in_class = False
        elif character == "/" and not in_class:
            return position + 1
        position += 1
    return position


def slash_starts_js_regex(text, position):
    before = text[:position].rstrip()
    if not before:
        return True
    if before[-1] in JS_REGEX_FOLLOWS:
        return True
    word = re.search(r"[A-Za-z_$]+$", before)
    return word is not None and word.group(0) in JS_REGEX_KEYWORDS


def last_word_of_name(name):
    words = re.findall(r"[A-Z]+(?![a-z])|[A-Z]?[a-z0-9]+", name)
    return words[-1].lower() if words else ""


def code_language_a_name_says(name):
    last_word = last_word_of_name(name)
    if last_word in SHADER_NAME_LAST_WORDS:
        return "shader"
    if last_word in JS_NAME_LAST_WORDS:
        return "js"
    return None


def find_wgsl_comments(text):
    return find_c_like_comments(text, False,
                                WGSL_HAS_NO_STRING_OR_CHARACTER_LITERALS)


def comments_in_code_string(code, language, first_line):
    if language == "js":
        lines = find_c_like_comments(code, True)
    else:
        lines = find_wgsl_comments(code)
    return [(first_line + number - 1, line) for number, line in lines]


def comments_in_js_template(text, position, end):
    window = text[max(0, position - JS_ASSIGNMENT_LOOKBEHIND):position]
    assigned = NAME_BEFORE_ASSIGNMENT.search(window)
    if assigned is None:
        return []
    language = code_language_a_name_says(assigned.group(1))
    if language is None:
        return []
    return comments_in_code_string(text[position + 1:end - 1], language,
                                   line_number_at(text, position))


def find_c_like_comments(text, is_js, quotes=C_QUOTES):
    found = []
    position = 0
    while position < len(text):
        character = text[position]
        pair = text[position:position + 2]
        if is_js and character == "`":
            end = skip_quoted(text, position, character)
            found += comments_in_js_template(text, position, end)
            position = end
        elif pair == "//":
            end = text.find("\n", position)
            end = len(text) if end < 0 else end
            found += comment_lines(text, position, end)
            position = end
        elif pair == "/*":
            end = text.find("*/", position + 2)
            end = len(text) if end < 0 else end + 2
            found += comment_lines(text, position, end)
            position = end
        elif character in quotes or (is_js and character == "`"):
            position = skip_quoted(text, position, character)
        elif is_js and character == "/" and slash_starts_js_regex(text, position):
            position = skip_js_regex(text, position)
        else:
            position += 1
    return found


def find_c_disabled_blocks(text):
    found = []
    depth = 0
    for line_number, line in enumerate(text.split("\n"), start=1):
        directive = line.strip()
        if depth == 0 and re.match(r"#\s*if\s+0\b", directive):
            depth = 1
        elif depth > 0 and re.match(r"#\s*if", directive):
            depth += 1
        elif depth > 0 and re.match(r"#\s*endif", directive):
            depth -= 1
        if depth > 0:
            found.append((line_number, line))
    return found


def find_python_comments(text):
    found = []
    tokens = tokenize.generate_tokens(io.StringIO(text).readline)
    for token in tokens:
        if token.type == tokenize.COMMENT:
            is_shebang = token.start[0] == 1 and token.string.startswith("#!")
            if not is_shebang:
                found.append((token.start[0], token.string))
    tree = ast.parse(text)
    found += find_python_embedded_code_comments(tree)
    for node in ast.walk(tree):
        is_bare_string = (isinstance(node, ast.Expr)
                          and isinstance(node.value, ast.Constant)
                          and isinstance(node.value.value, str))
        if is_bare_string:
            for line_number in range(node.lineno, node.end_lineno + 1):
                found.append((line_number, text.split("\n")[line_number - 1]))
    return found


def string_constants_in(node):
    return [inner for inner in ast.walk(node)
            if isinstance(inner, ast.Constant)
            and isinstance(inner.value, str)]


def node_has_a_value(node):
    return getattr(node, "value", None) is not None


def names_assigned_by(node):
    if isinstance(node, ast.Assign):
        targets = node.targets
    elif isinstance(node, (ast.AnnAssign, ast.AugAssign)):
        targets = [node.target]
    else:
        return []
    return [target.id if isinstance(target, ast.Name) else target.attr
            for target in targets
            if isinstance(target, (ast.Name, ast.Attribute))]


def mentions_node(node):
    if isinstance(node, ast.Name):
        return "node" in node.id.lower()
    if isinstance(node, ast.Constant) and isinstance(node.value, str):
        return os.path.basename(node.value) == "node"
    return False


def strings_after_node_eval_flag(node):
    if not isinstance(node, (ast.List, ast.Tuple)):
        return []
    elements = node.elts
    if not any(mentions_node(element) for element in elements):
        return []
    found = []
    for flag, script in zip(elements, elements[1:]):
        is_eval_flag = isinstance(flag, ast.Constant) and flag.value == "-e"
        if is_eval_flag:
            found += string_constants_in(script)
    return found


def strings_a_name_says_are_code(node):
    if not node_has_a_value(node):
        return []
    found = []
    for name in names_assigned_by(node):
        language = code_language_a_name_says(name)
        if language is not None:
            found += [(constant, language)
                      for constant in string_constants_in(node.value)]
    return found


def parameter_names_by_function(tree):
    parameters = {}
    for node in ast.walk(tree):
        if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)):
            positional = [argument.arg for argument in
                          node.args.posonlyargs + node.args.args]
            parameters.setdefault(node.name, []).append(positional)
    return parameters


def keyword_names_of(positional_lists):
    return {name for positional in positional_lists for name in positional}


def strings_bound_to_code_parameters(node, parameters):
    if not isinstance(node, ast.Call) or not isinstance(node.func, ast.Name):
        return []
    positional_lists = parameters.get(node.func.id)
    if positional_lists is None:
        return []
    bound = []
    for positional in positional_lists:
        bound += zip(positional, node.args)
    bound += [(keyword.arg, keyword.value) for keyword in node.keywords
              if keyword.arg in keyword_names_of(positional_lists)]
    found = []
    for name, argument in bound:
        language = code_language_a_name_says(name)
        if language is not None:
            found += [(constant, language)
                      for constant in string_constants_in(argument)]
    return found


def code_strings_in_python(tree):
    found = []
    parameters = parameter_names_by_function(tree)
    for node in ast.walk(tree):
        found += strings_a_name_says_are_code(node)
        found += strings_bound_to_code_parameters(node, parameters)
        found += [(constant, "js")
                  for constant in strings_after_node_eval_flag(node)]
    return found


def find_python_embedded_code_comments(tree):
    found = []
    seen = set()
    for constant, language in code_strings_in_python(tree):
        if id(constant) not in seen:
            seen.add(id(constant))
            found += comments_in_code_string(constant.value, language,
                                             constant.lineno)
    return found


def find_hash_comments(text, path):
    found = []
    is_shell = path.endswith(".sh")
    for line_number, line in enumerate(text.split("\n"), start=1):
        if line_number == 1 and line.startswith("#!"):
            continue
        quote = None
        for index, character in enumerate(line):
            if quote is not None:
                if character == quote:
                    quote = None
            elif character in "\"'":
                quote = character
            elif character == "#":
                previous = line[index - 1] if index > 0 else " "
                if is_shell and not previous.isspace():
                    continue
                if previous == "\\":
                    continue
                found.append((line_number, line[index:]))
                break
    return found


def find_markup_comments(text):
    found = []
    for match in re.finditer(r"<!--.*?-->", text, re.S):
        found += comment_lines(text, match.start(), match.end())
    for tag in ("script", "style"):
        pattern = r"<%s[^>]*>(.*?)</%s>" % (tag, tag)
        for match in re.finditer(pattern, text, re.S):
            body = match.group(1)
            offset_lines = line_number_at(text, match.start(1)) - 1
            for line_number, line in find_c_like_comments(body, tag == "script"):
                found.append((line_number + offset_lines, line))
    return found


def find_batch_comments(text):
    found = []
    for line_number, line in enumerate(text.split("\n"), start=1):
        if re.match(r"\s*(rem\b|::)", line, re.I):
            found.append((line_number, line))
    return found


def find_comments(path, text):
    language = language_of(path)
    if language == "c":
        return find_c_like_comments(text, False) + find_c_disabled_blocks(text)
    if language == "wgsl":
        return find_wgsl_comments(text)
    if language == "js":
        return find_c_like_comments(text, True)
    if language == "python":
        return find_python_comments(text)
    if language == "hash":
        return find_hash_comments(text, path)
    if language == "markup":
        return find_markup_comments(text)
    if language == "batch":
        return find_batch_comments(text)
    return []


def strip_markers(line):
    stripped = line.strip()
    stripped = re.sub(r"^(//+|/\*+|#+|<!--|\*+|rem\b|::)", "", stripped, flags=re.I)
    stripped = re.sub(r"(\*+/|-->)$", "", stripped)
    return stripped.strip()


def is_allowed(line):
    content = strip_markers(line)
    if content == "":
        return False
    if LICENSE_LINE.fullmatch(content):
        return True
    for directive in TOOL_DIRECTIVES:
        if directive.fullmatch(content):
            return True
    return False


def read_baseline():
    baseline = {}
    if not os.path.exists(BASELINE_PATH):
        return baseline
    with open(BASELINE_PATH, encoding="utf-8") as lines:
        for line in lines:
            count, path = line.split(" ", 1)
            baseline[path.strip()] = int(count)
    return baseline


def write_baseline(counts):
    with open(BASELINE_PATH, "w", encoding="utf-8") as lines:
        for path in sorted(counts):
            if counts[path] > 0:
                lines.write("%d %s\n" % (counts[path], path))


def tracked_files():
    listing = subprocess.check_output(["git", "ls-files", "-z"])
    return [path for path in listing.decode().split("\0") if path]


def unexplained_comments(path):
    if language_of(path) is None or not os.path.isfile(path):
        return []
    with open(path, encoding="utf-8", errors="replace") as source:
        text = source.read()
    lines = find_comments(path, text)
    return [(number, line) for number, line in lines
            if strip_markers(line) and not is_allowed(line)]


def count_all():
    counts = {}
    for path in tracked_files():
        counts[path] = len(unexplained_comments(path))
    return counts


def report_rises(counts, baseline):
    rises = []
    for path, count in sorted(counts.items()):
        allowed_count = baseline.get(path, 0)
        if count > allowed_count:
            rises.append(path)
            print("::error file=%s::%s: %d comment lines, the baseline allows %d"
                  % (path, path, count, allowed_count))
    return rises


def report_falls(counts, baseline):
    falls = []
    for path, allowed_count in sorted(baseline.items()):
        if counts.get(path, 0) < allowed_count:
            falls.append(path)
            print("::error file=%s::%s: %d comment lines, below the baseline's %d:"
                  " run .forgejo/comments.py update"
                  % (BASELINE_PATH, path, counts.get(path, 0), allowed_count))
    return falls


def check():
    counts = count_all()
    baseline = read_baseline()
    rises = report_rises(counts, baseline)
    falls = report_falls(counts, baseline)
    total = sum(counts.values())
    print("%d comment lines left in %d files"
          % (total, sum(1 for count in counts.values() if count)))
    return 1 if rises or falls else 0


def update():
    counts = count_all()
    baseline = read_baseline()
    if baseline and report_rises(counts, baseline):
        return 1
    write_baseline(counts)
    return 0


def show(paths):
    for path in paths:
        for line_number, line in unexplained_comments(path):
            print("%s:%d: %s" % (path, line_number, line.strip()))
    return 0


def main(arguments):
    command = arguments[0] if arguments else "check"
    if command == "check":
        return check()
    if command == "update":
        return update()
    if command == "show":
        return show(arguments[1:])
    print("usage: comments.py [check | update | show <path>...]")
    return 2


if __name__ == "__main__":
    os.chdir(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    sys.exit(main(sys.argv[1:]))
