#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""The code atlas: functions and call edges from the source tree, injected
into template.html as one self-contained page.

    python3 tools/archmap/build.py                    # notes/archmap/archmap.html
    python3 tools/archmap/build.py --out x.atlas --dagre dagre.min.js

--dagre inlines the layout library instead of loading it from cdnjs (for
Forgejo's sandboxed iframe renderer, see .forgejo/workflows/atlas.yml).
"""
import argparse, json, os, re, sys
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))

# compartment id -> (layer, label, dirs, small-change hint)
COMPS = [
 ("Q1",   "browser", "Page UI",            ["quixote/www"],     "one .js file: a control, the review screen, a destination"),
 ("Q2",   "browser", "Page engine (wasm)", ["quixote/engine"],  "one ftweb.c section: expose a libft step to the page"),
 ("S3",   "sancho",  "Web server (ftwebd)",["sancho/server"],   "one server file: an endpoint, an event, a TLS setting"),
 ("S2",   "sancho",  "libsancho",          ["sancho"],          "one sc_*.c: queue rule, motion limit, WebDAV retry"),
 ("S1",   "sancho",  "SCSI I/O (ftio)",    ["ftio"],            "io_scsi_posix.c: timeouts, sense handling"),
 ("Lplan","libft",   "Planning",           ["libft/plan"],      "one planner: share cut rule, Dmax"),
 ("Lsci", "libft",   "Image science",      ["libft/science"],   "one algorithm: detection, NR, print module"),
 ("Lcodec","libft",  "Codecs",             ["libft/codec"],     "one encoder: JPEG option, TIFF tag"),
 ("Lcore","libft",   "Core types & formats",["libft/core"],     "one ft_*.c: job key, focus text field"),
 ("ft",   "cli",     "ft (scanner console)",["ft"],             "one cmd file: a new flag"),
]
LAYERS = {
 "browser": "Quixote · browser page",
 "sancho":  "Sancho · scanner bridge",
 "libft":   "libft · shared C core",
 "cli":     "Command-line tools",
}

# entry points: (label, file, function, what starts it). Resolved to ids at
# build time; one that no longer exists is dropped with a warning.
ENTRIES = [
 ("Scanner bridge", "sancho/server/ftwebd.c", "main", "ftwebd: serves the page and /api, owns the scanner"),
 ("Console tool", "ft/main.c", "main", "ft: scanner commands from a terminal"),
 ("Engine on files", "quixote/engine/ftdev.c", "main", "ftdev: the page's engine on files (preview, share JPEG, DNG, Dmax)"),
 ("Page engine boot", "quixote/www/ftweb.js", "ready", "loads ftweb.wasm; every ft(...) call goes through here"),
 ("Engine handle", "quixote/engine/ftweb.c", "ftw_new", "creates the wasm engine the page drives"),
 ("Review screen", "quixote/www/review.js", "review", "opens a strip; index.html's route() calls it"),
]

KW = set("""if for while switch return sizeof defined case else do typeof
 new catch function await async void delete in of throw yield super""".split())

def rel(p): return os.path.relpath(p, ROOT)

def comp_of(path):
    d = os.path.dirname(path)
    for c in COMPS:
        if d in c[3]: return c[0]
    return None

def strip_code(s, keep_strings=False):
    s = re.sub(r"/\*.*?\*/", " ", s, flags=re.S)
    s = re.sub(r"//[^\n]*", " ", s)
    if not keep_strings:
        s = re.sub(r'"(?:\\.|[^"\\\n])*"', '""', s)
        s = re.sub(r"'(?:\\.|[^'\\\n])*'", "''", s)
        s = re.sub(r"`(?:\\.|[^`\\])*`", "``", s, flags=re.S)
    return s

def comment_above(lines, i):
    """Comment block ending right above line i -> first sentence."""
    j = i - 1
    buf = []
    while j >= 0 and lines[j].strip() == "": j -= 1
    if j < 0: return ""
    if lines[j].strip().endswith("*/"):
        while j >= 0:
            buf.insert(0, lines[j])
            if "/*" in lines[j]: break
            j -= 1
    else:
        while j >= 0 and lines[j].strip().startswith("//"):
            buf.insert(0, lines[j]); j -= 1
    t = " ".join(re.sub(r"^\s*(/\*+|\*/|\*|//)\s?", "", l).replace("*/", "") for l in buf)
    t = re.sub(r"\s+", " ", t).strip()
    if t.startswith("SPDX") or not t: return ""
    m = re.match(r"(.{20,240}?[.:;])(\s|$)", t)
    return (m.group(1) if m else t[:240]).strip()

def file_desc(lines):
    """First real comment in a file, skipping SPDX/includes."""
    txt = "\n".join(lines[:60])
    for m in re.finditer(r"/\*(.*?)\*/|((?:^\s*//[^\n]*\n)+)", txt, flags=re.S | re.M):
        body = m.group(1) or m.group(2) or ""
        body = re.sub(r"^\s*(\*|//)\s?", "", body, flags=re.M)
        body = re.sub(r"\s+", " ", body).strip()
        if not body or body.startswith("SPDX") or "Copyright" in body[:40]: continue
        mm = re.match(r"(.{20,300}?[.])(\s|$)", body)
        return (mm.group(1) if mm else body[:300]).strip()
    return ""

C_DEF = re.compile(r"^(?!typedef|struct\s+\w+\s*\{|enum|union|#|return|if|else|for|while)"
                   r"[A-Za-z_][\w\s\*,]*?\b([A-Za-z_]\w*)\s*\(")

def parse_c(path):
    src = open(path, encoding="utf-8", errors="replace").read()
    lines = src.split("\n")
    funcs = []
    i = 0
    while i < len(lines):
        L = lines[i]
        m = C_DEF.match(L)
        if m and "=" not in L.split("(")[0] and not L.rstrip().endswith(";"):
            # accumulate signature until '{' or ';'
            j = i; sig = L
            while "{" not in sig and ";" not in sig and j < i + 12 and j + 1 < len(lines):
                j += 1; sig += "\n" + lines[j]
            if "{" in sig and sig.index("{") < (sig.index(";") if ";" in sig else 1 << 30):
                name = m.group(1)
                if sig.rstrip().endswith("}") and sig.count("{") == sig.count("}"):
                    end = j
                else:
                    end = j + 1
                    while end < len(lines) and not lines[end].startswith("}"): end += 1
                body = "\n".join(lines[j:end + 1])
                funcs.append(dict(name=name, line=i + 1, end=end + 1,
                    static=L.lstrip().startswith("static"),
                    sig=re.sub(r"\s+", " ", sig.split("{")[0]).strip()[:200],
                    desc=comment_above(lines, i), body=body))
                i = end + 1; continue
        i += 1
    return lines, funcs

def header_docs(paths):
    docs = {}
    for p in paths:
        lines = open(p, encoding="utf-8", errors="replace").read().split("\n")
        for i, L in enumerate(lines):
            m = C_DEF.match(L)
            if m:
                d = comment_above(lines, i)
                if d and m.group(1) not in docs: docs[m.group(1)] = d
    return docs

JS_DEF = [re.compile(r"^(?:async\s+)?function\s*\*?\s*([A-Za-z_$][\w$]*)\s*\("),
          re.compile(r"^(?:const|let|var)\s+([A-Za-z_$][\w$]*)\s*=\s*(?:async\s*)?(?:\([^)]*\)|[A-Za-z_$][\w$]*)\s*=>"),
          re.compile(r"^(?:const|let|var)\s+([A-Za-z_$][\w$]*)\s*=\s*(?:async\s+)?function\b")]

def parse_js(path):
    src = open(path, encoding="utf-8", errors="replace").read()
    lines = src.split("\n")
    starts = []
    for i, L in enumerate(lines):
        for r in JS_DEF:
            m = r.match(L)
            if m: starts.append((i, m.group(1))); break
    funcs = []
    for k, (i, name) in enumerate(starts):
        nxt = starts[k + 1][0] if k + 1 < len(starts) else len(lines)
        end = i
        if lines[i].rstrip().endswith("{") or "{" in lines[i] and lines[i].count("{") > lines[i].count("}"):
            e = i + 1
            while e < nxt and not lines[e].startswith("}"): e += 1
            end = min(e, nxt - 1)
        else:
            e = i
            while e + 1 < nxt and not re.search(r";\s*$", lines[e]) and lines[e + 1].startswith((" ", "\t", ")")): e += 1
            end = e
        funcs.append(dict(name=name, line=i + 1, end=end + 1, static=False,
            sig=lines[i].strip()[:200], desc=comment_above(lines, i),
            body="\n".join(lines[i:end + 1])))
    return lines, funcs

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(ROOT, "notes", "archmap", "archmap.html"))
    ap.add_argument("--dagre", help="dagre.min.js to inline instead of the cdnjs tag")
    ap.add_argument("--csv", help="also write the tables (load_pg.sh) into this directory")
    args = ap.parse_args()
    files, funcs = [], []
    hdrs = []
    for c in COMPS:
        for d in c[3]:
            ad = os.path.join(ROOT, d)
            for f in sorted(os.listdir(ad)):
                p = os.path.join(ad, f)
                if f.endswith(".h"): hdrs.append(p)
                if not os.path.isfile(p) or not f.endswith((".c", ".js")): continue
                lines, fs = (parse_c if f.endswith(".c") else parse_js)(p)
                fid = rel(p)
                hp = p[:-2] + ".h" if f.endswith(".c") else None
                desc = file_desc(lines)
                if (not desc or desc.startswith("include")) and hp and os.path.exists(hp):
                    desc = file_desc(open(hp, encoding="utf-8", errors="replace").read().split("\n"))
                files.append(dict(id=fid, comp=c[0], lang="js" if f.endswith(".js") else "c",
                                  lines=len(lines), desc=desc))
                seen = set()
                for fn in fs:
                    fn["file"] = fid; fn["comp"] = c[0]
                    fn["id"] = fid + "::" + fn["name"]
                    if fn["id"] in seen:  # #ifdef variants of one function
                        fn["id"] += "@" + str(fn["line"])
                    seen.add(fn["id"])
                    funcs.append(fn)
    hdoc = header_docs(hdrs)
    # indexes
    by_name = defaultdict(list)
    for fn in funcs: by_name[fn["name"]].append(fn)
    for fn in funcs:
        if not fn["desc"] and fn["name"] in hdoc: fn["desc"] = hdoc[fn["name"]]
    lang = lambda fn: "js" if fn["file"].endswith(".js") else "c"
    def resolve(name, frm):
        cands = by_name.get(name)
        if not cands: return None
        same = [c for c in cands if c["file"] == frm["file"]]
        if same: return same[0]
        glob = [c for c in cands if not c["static"] and lang(c) == lang(frm)]
        if not glob: return None
        if len(glob) == 1: return glob[0]
        sc = [c for c in glob if c["comp"] == frm["comp"]]
        return (sc or glob)[0]

    # wasm: ops table in ftweb.js  ->  op name -> [ftw_* C funcs]
    ops = {}
    fwj = os.path.join(ROOT, "quixote/www/ftweb.js")
    txt = open(fwj, encoding="utf-8").read()
    for m in re.finditer(r"^\s{2}([A-Za-z_]\w*):\s*(.*?)(?=^\s{2}[A-Za-z_]\w*:|^\};)", txt, flags=re.S | re.M):
        ops[m.group(1)] = sorted(set(re.findall(r"X\.(ftw_\w+)", m.group(2))))
    # http: route seg -> server handler funcs
    routes = defaultdict(set)
    for fn in funcs:
        if fn["comp"] != "S3": continue
        for r in re.findall(r'strcmp\(seg\[1\],\s*"([a-z_-]+)"\)', fn["body"]):
            routes[r].add(fn["id"])

    edges = defaultdict(int)   # (from, to, kind) -> count
    idx = {fn["id"]: fn for fn in funcs}
    for fn in funcs:
        raw = fn["body"]
        code = strip_code(raw)
        first = True
        for name in re.findall(r"\b([A-Za-z_$][\w$]*)\s*\(", code):
            if first and name == fn["name"]: first = False; continue
            if name in KW: continue
            t = resolve(name, fn)
            if t and t["id"] != fn["id"]: edges[(fn["id"], t["id"], "call")] += 1
        if lang(fn) == "js":
            keep = strip_code(raw, keep_strings=True)
            for op in re.findall(r'\bft\(\s*"([A-Za-z_]\w*)"', keep):
                for cfn in ops.get(op, []):
                    for t in by_name.get(cfn, []):
                        edges[(fn["id"], t["id"], "wasm")] += 1
            for r in re.findall(r'fetch\(\s*[`"\']/api/([a-z_-]+)', keep):
                for h in routes.get(r, []):
                    edges[(fn["id"], h, "http")] += 1
        if fn["file"].endswith("ftweb.js"):
            for cfn in re.findall(r"X\.(ftw_\w+)", raw):
                for t in by_name.get(cfn, []):
                    edges[(fn["id"], t["id"], "wasm")] += 1

    entries = []
    for lab, f, n, why in ENTRIES:
        t = next((x for x in by_name.get(n, []) if x["file"] == f), None)
        if t: entries.append(dict(label=lab, id=t["id"], why=why))
        else: print("build.py: entry point missing:", f, n, file=sys.stderr)
    hot = {f["id"] for f in files if f["lines"] >= 1000}
    data = dict(
        generated=__import__("datetime").date.today().isoformat(),
        layers=[dict(id=k, label=v) for k, v in LAYERS.items()],
        comps=[dict(id=c[0], layer=c[1], label=c[2], dirs=c[3], hint=c[4]) for c in COMPS],
        files=[dict(f, hot=f["id"] in hot) for f in files],
        funcs=[dict(id=f["id"], name=f["name"], file=f["file"], comp=f["comp"], line=f["line"],
                    len=f["end"] - f["line"] + 1, static=f["static"], sig=f["sig"], desc=f["desc"])
               for f in funcs],
        entries=entries,
        edges=[[a, b, k, n] for (a, b, k), n in edges.items()],
    )
    if args.csv:
        write_csv(args.csv, data)
    tpl = open(os.path.join(HERE, "template.html"), encoding="utf-8").read()
    out = tpl.replace("/*__DATA__*/null", json.dumps(data, separators=(",", ":")).replace("</", "<\\/"))
    if args.dagre:
        lib = open(args.dagre, encoding="utf-8").read().replace("</script", "<\\/script")
        tag = '<script src="https://cdnjs.cloudflare.com/ajax/libs/dagre/0.8.5/dagre.min.js"></script>'
        if tag not in out: sys.exit("build.py: dagre script tag not found in template")
        out = out.replace(tag, "<script>" + lib + "</script>")
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    open(args.out, "w", encoding="utf-8").write(out)
    kinds = defaultdict(int)
    for (a, b, k) in edges: kinds[k] += 1
    print(f"files {len(files)}  funcs {len(funcs)}  edges {dict(kinds)}  "
          f"undoc {sum(1 for f in funcs if not f['desc'])}  bytes {len(out)}", file=sys.stderr)

def write_csv(out, data):
    """The atlas as tables for codeatlas.* in Postgres (load_pg.sh)."""
    import csv, subprocess
    os.makedirs(out, exist_ok=True)
    fn = {f["id"]: f for f in data["funcs"]}
    files = {f["id"]: f for f in data["files"]}
    callers, callees, outside = defaultdict(set), defaultdict(set), defaultdict(set)
    other_files = defaultdict(set)
    for a, b, kind, n in data["edges"]:
        if a not in fn or b not in fn: continue
        callers[b].add(a); callees[a].add(b)
        if fn[a]["comp"] != fn[b]["comp"]: outside[b].add(fn[a]["comp"])
        if fn[a]["file"] != fn[b]["file"]: other_files[b].add(fn[a]["file"])
    def w(name, header, rows):
        with open(os.path.join(out, name + ".csv"), "w", newline="", encoding="utf-8") as fh:
            c = csv.writer(fh); c.writerow(header); c.writerows(rows)
    layer = {l["id"]: l["label"] for l in data["layers"]}
    per = defaultdict(lambda: [0, 0, 0])
    for f in data["files"]:
        per[f["comp"]][0] += 1; per[f["comp"]][2] += f["lines"]
    for f in data["funcs"]: per[f["comp"]][1] += 1
    w("blocks", ["id", "layer", "layer_label", "label", "dirs", "hint", "files", "functions", "lines"],
      [[c["id"], c["layer"], layer[c["layer"]], c["label"], ", ".join(c["dirs"]), c["hint"], *per[c["id"]]] for c in data["comps"]])
    nf = defaultdict(int)
    for f in data["funcs"]: nf[f["file"]] += 1
    w("files", ["id", "block", "lang", "lines", "functions", "big", "description"],
      [[f["id"], f["comp"], f["lang"], f["lines"], nf[f["id"]], f["hot"], f["desc"]] for f in data["files"]])
    def scope(i):
        if outside[i]: return "crosses blocks"
        if other_files[i]: return "inside block"
        return "local"
    w("functions", ["id", "name", "file", "block", "line", "length", "is_static", "signature", "description",
                    "callers", "callees", "outside_blocks", "scope"],
      [[f["id"], f["name"], f["file"], f["comp"], f["line"], f["len"], f["static"], f["sig"], f["desc"],
        len(callers[f["id"]]), len(callees[f["id"]]), len(outside[f["id"]]), scope(f["id"])] for f in data["funcs"]])
    w("calls", ["caller", "callee", "kind", "sites", "caller_name", "callee_name", "caller_file", "callee_file",
                "caller_block", "callee_block"],
      [[a, b, k, n, fn[a]["name"], fn[b]["name"], fn[a]["file"], fn[b]["file"], fn[a]["comp"], fn[b]["comp"]]
       for a, b, k, n in data["edges"] if a in fn and b in fn])
    try:
        sha = subprocess.run(["git", "-C", ROOT, "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
    except OSError:
        sha = ""
    import datetime
    w("meta", ["generated_at", "git_commit"],
      [[datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds"), os.environ.get("GITHUB_SHA", sha)]])

if __name__ == "__main__":
    main()
