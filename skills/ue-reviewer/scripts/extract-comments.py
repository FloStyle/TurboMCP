#!/usr/bin/env python3
"""Extract the comment text of C++ files, and optionally lint it with ste-lint.py.

The STE linter reads prose. It cannot read C++. This script gives it only the
comment text, one comment block per paragraph, and maps each finding back to
the source file and line.

Usage:
    extract-comments.py FILE [FILE ...]               # all comments of the files
    extract-comments.py --lines 120-140,200 FILE      # only comments on these lines
    git diff -U0 FILE | extract-comments.py --diff   # only comments on added lines
    p4 diff -du FILE | extract-comments.py --diff     # same, for Perforce
    extract-comments.py --lint [--disable RULES] ...  # run ste-lint.py, report file:line

Rules:
    - Copyright header lines are skipped.
    - Comment markers (//, ///, //~, /*, /**, */, leading *) are removed.
    - Tokens that look like code (Foo::Bar, BeginPlay, Get(), b_flag, TArray<X>)
      are put in backticks. The linter then counts each one as one word.
    - String and character literals are skipped, so TEXT("a // b") is not a comment.

Exit codes: 0 clean, 1 hard STE findings (with --lint), 2 usage error.
Stdlib only. Python 3.8 or later.
"""
import argparse
import json
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
LINTER = os.path.join(HERE, "ste-lint.py")

COPYRIGHT = re.compile(r"copyright", re.I)
TRAIL_PUNCT = re.compile(r"[.,:!?]+$")
CODE_CHARS = re.compile(r"::|->|[<>()\[\]_={}#\\]")
CAMEL = re.compile(r"[a-z0-9][A-Z]|^[A-Z]{2,}[a-z]")
MID_DOT = re.compile(r"\w\.\w")


def comments_of(text):
    """Yield (line_number, comment_text, block_id) for each comment line of C++ source."""
    i, n, line, block = 0, len(text), 1, 0
    state = "code"
    buf, buf_line = [], 1
    last_line_comment_line = -2
    while i < n:
        c = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if state == "code":
            if c == "/" and nxt == "/":
                j = text.find("\n", i)
                j = n if j == -1 else j
                body = text[i + 2:j]
                trailing = _code_before(text, i)
                if line != last_line_comment_line + 1 or trailing:
                    block += 1
                # A trailing comment never joins the comment on the next line.
                last_line_comment_line = -2 if trailing else line
                yield line, body, block
                i = j
                continue
            if c == "/" and nxt == "*":
                state = "block"
                block += 1
                buf, buf_line = [], line
                i += 2
                continue
            if c == '"' or c == "'":
                if c == '"' and i > 0 and text[i - 1] == "R":
                    m = re.match(r'R"([^(\s]*)\(', text[i - 1:])
                    if m:
                        end = text.find(")" + m.group(1) + '"', i)
                        end = n if end == -1 else end + len(m.group(1)) + 2
                        line += text.count("\n", i, end)
                        i = end
                        continue
                quote = c
                i += 1
                while i < n and text[i] != quote and text[i] != "\n":
                    i += 2 if text[i] == "\\" else 1
                i += 1
                continue
            if c == "\n":
                line += 1
            i += 1
            continue
        # inside /* ... */
        if c == "*" and nxt == "/":
            buf_text = "".join(buf)
            for k, part in enumerate(buf_text.split("\n")):
                yield buf_line + k, part, block
            state = "code"
            i += 2
            continue
        if c == "\n":
            line += 1
        buf.append(c)
        i += 1


def _code_before(text, pos):
    start = text.rfind("\n", 0, pos) + 1
    return text[start:pos].strip() != ""


def clean(body):
    s = body.strip()
    s = re.sub(r"^[/~!*<]+", "", s).strip()
    if re.fullmatch(r"[-=*/~#\s]*", s):
        return ""
    return s


def looks_like_code(core):
    if "`" in core or not core:
        return False
    if CODE_CHARS.search(core) or CAMEL.search(core) or MID_DOT.search(core):
        return True
    return False


def mask_code(s):
    out = []
    for tok in s.split(" "):
        lead = ""
        while tok.startswith("(") and tok.count("(") > tok.count(")"):
            lead += "("
            tok = tok[1:]
        m = TRAIL_PUNCT.search(tok)
        trail = m.group(0) if m else ""
        core = tok[: len(tok) - len(trail)] if trail else tok
        while core.endswith(")") and core.count(")") > core.count("("):
            trail = ")" + trail
            core = core[:-1]
        if looks_like_code(core):
            core = "`" + core.replace("`", "") + "`"
        out.append(lead + core + trail)
    return " ".join(out)


def parse_ranges(spec):
    keep = set()
    for part in spec.split(","):
        part = part.strip()
        if not part:
            continue
        if "-" in part:
            a, b = part.split("-", 1)
            keep.update(range(int(a), int(b) + 1))
        else:
            keep.add(int(part))
    return keep


def parse_diff(stream):
    """Return {path: set(added_line_numbers)} from a unified diff (p4 diff -du, git diff)."""
    added, path, new_line = {}, None, 0
    for raw in stream:
        ln = raw.rstrip("\r\n").lstrip("\ufeff")
        if ln.startswith("+++ "):
            path = ln[4:].split("\t")[0].strip()
            path = re.sub(r"^b/", "", path)
            added.setdefault(path, set())
            continue
        if ln.startswith("==== ") and " - " in ln:
            # p4 diff header: ==== //depot/...#3 - C:\Work\...\File.cpp ====
            path = ln.split(" - ", 1)[1].rsplit(" ====", 1)[0].strip()
            added.setdefault(path, set())
            continue
        m = re.match(r"^@@ -\d+(?:,\d+)? \+(\d+)(?:,\d+)? @@", ln)
        if m:
            new_line = int(m.group(1))
            continue
        if path is None or ln.startswith("--- "):
            continue
        if ln.startswith("+"):
            added[path].add(new_line)
            new_line += 1
        elif ln.startswith("-"):
            continue
        elif ln.startswith(" ") or ln == "":
            new_line += 1
    return added


def build(files_and_lines):
    """Return (text, mapping) where mapping[i] = (path, source_line) for output line i+1."""
    lines, mapping = [], []
    for path, keep in files_and_lines:
        try:
            with open(path, encoding="utf-8-sig", errors="replace") as fh:
                text = fh.read()
        except OSError as e:
            sys.stderr.write(f"cannot read {path}: {e.strerror}\n")
            sys.exit(2)
        last_block = None
        for src_line, body, block in comments_of(text):
            if keep is not None and src_line not in keep:
                continue
            s = clean(body)
            if not s or COPYRIGHT.search(s):
                continue
            if block != last_block and lines:
                lines.append("")
                mapping.append((path, src_line))
            last_block = block
            lines.append(mask_code(s))
            mapping.append((path, src_line))
        if lines and lines[-1] != "":
            lines.append("")
            mapping.append((path, 0))
    return "\n".join(lines) + "\n", mapping


def main(argv):
    p = argparse.ArgumentParser(prog="extract-comments.py", allow_abbrev=False)
    p.add_argument("paths", nargs="*", metavar="FILE")
    p.add_argument("--lines", metavar="RANGES", help="keep only these source lines, for example 10-40,77")
    p.add_argument("--diff", action="store_true", help="read a unified diff on stdin, keep comments on added lines")
    p.add_argument("--lint", action="store_true", help="run ste-lint.py on the result and map findings to file:line")
    p.add_argument("--disable", default="", metavar="RULES", help="rules to pass to ste-lint.py --disable")
    p.add_argument("--json", action="store_true", help="with --lint, print findings as JSON")
    a = p.parse_args(argv)

    if a.diff:
        sys.stdin.reconfigure(encoding="utf-8", errors="replace")
        added = parse_diff(sys.stdin)
        targets = [(path, rows) for path, rows in added.items()
                   if rows and path.lower().endswith((".h", ".hpp", ".cpp", ".inl"))]
    else:
        if not a.paths:
            p.error("give FILE paths, or --diff with a diff on stdin")
        keep = parse_ranges(a.lines) if a.lines else None
        targets = [(path, keep) for path in a.paths]

    text, mapping = build(targets)
    if not a.lint:
        sys.stdout.write(text)
        return 0

    cmd = [sys.executable, LINTER, "--json"]
    if a.disable:
        cmd += ["--disable", a.disable]
    r = subprocess.run(cmd, input=text, capture_output=True, text=True, encoding="utf-8")
    if r.returncode == 2:
        sys.stderr.write(r.stderr)
        return 2
    data = json.loads(r.stdout)
    for v in data["violations"]:
        idx = v["line"] - 1
        path, src = mapping[idx] if 0 <= idx < len(mapping) else ("?", 0)
        v["file"], v["line"] = path, src
    if a.json:
        print(json.dumps(data, indent=2))
    else:
        for v in data["violations"]:
            print(f'{v["file"]}:{v["line"]} [{v["rule"]}, {v["level"]}] "{v["match"]}": {v["message"]}')
        print(f'{data["count"]} findings, {data["hard_count"]} hard, {data["words"]} words of comment text.')
    return 1 if data["hard_count"] > 0 else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
