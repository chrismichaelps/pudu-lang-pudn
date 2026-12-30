#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
"""Keeps the C code of the laboratory airy: variable definitions, loops, conditions and
similar blocks stand apart from their neighbours by an empty line.

spacing.py [--check] <file>...      add what is missing, or only say where it is
"""

import re
import sys

CONTROL = re.compile(r"(if|for|while|switch|do)\b")

LABEL = re.compile(r"(case\b.*|default\s*):")

NOT_A_TYPE = {"return", "goto", "else", "case", "default", "break", "continue", "if", "for", "while", "switch", "do", "sizeof", "typedef"}

DEFINITION = re.compile(r"(?:(?:static|const|volatile|register|unsigned|signed|struct|union|enum|_Thread_local)\s+)*([A-Za-z_]\w*)(?:\s+const)?(?:\s+\**|\s*\*+\s*)(?:const\s+)?(?:\(\*)?[A-Za-z_]\w*\)?\s*(?:[=;,\[({]|$)")


def bare(line, in_comment):
    """The line without comments, texts and characters, and whether a comment goes on."""

    out, i = "", 0

    while i < len(line):
        if in_comment:
            end = line.find("*/", i)

            if end < 0:
                return out, True

            i, in_comment = end + 2, False
        elif line.startswith("/*", i):
            in_comment, i = True, i + 2
        elif line[i] in "\"'":
            quote, i = line[i], i + 1

            while i < len(line) and line[i] != quote:
                i += 2 if line[i] == "\\" else 1

            out, i = out + "0", i + 1
        else:
            out, i = out + line[i], i + 1

    return out, in_comment


def is_definition(code):
    match = DEFINITION.match(code)

    return bool(match) and match.group(1) not in NOT_A_TYPE and not re.match(r"[A-Za-z_]\w*\s*\(", code)


def spaced(lines):
    out = []

    stack = []          # What each open brace is: a body, a type, or a list of values

    parens = 0

    in_comment = False

    macro = False

    before = "open"     # What the last statement was

    top = None          # The last thing outside of functions was a one-line function

    whole = True        # The last line ended a statement

    pending = None      # Where a comment that belongs to the next statement begins

    kind = "other"

    for line in lines:
        code, now_comment = bare(line, in_comment)

        code = code.strip()

        inside = "body" in stack and stack[-1] == "body"

        starts = whole and not in_comment and not macro

        if not line.strip():
            if not (out and not out[-1].strip()):
                out.append(line)

            before, pending, top = "blank" if before != "open" else "open", None, None

            in_comment = now_comment

            continue

        if code.startswith("#") or macro:
            macro = line.rstrip().endswith("\\")

            before, pending, top = "preprocessor", None, None

            out.append(line)

            in_comment = now_comment

            continue

        if not code:
            if pending is None:
                pending = len(out)

            out.append(line)

            in_comment = now_comment

            continue

        if starts:
            if code.startswith("}"):
                kind = "close"
            elif CONTROL.match(code):
                kind = "control"
            elif LABEL.match(code):
                kind = "label"
            elif code.startswith("return"):
                kind = "return"
            elif is_definition(code):
                kind = "definition"
            else:
                kind = "other"

            at = pending if pending is not None else len(out)

            apart = False

            if inside and kind != "close" and before not in ("open", "blank", "preprocessor", "label"):
                apart = kind == "control" or before == "control" or kind != before and "definition" in (kind, before) or kind == "return" or pending is not None

                apart = apart or kind == "label"

            if inside and kind == "label" and before == "label" and pending is None:
                apart = False

            one_line = not stack and re.search(r"\)\s*\{.*\}$", code) is not None

            if not stack and (one_line or top) and top is not None:
                apart = apart or one_line or top

            if apart and at > 0 and out[at - 1].strip():
                out.insert(at, "")

            if not stack:
                top = one_line

        out.append(line)

        pending = None

        for i, c in enumerate(code):
            if c == "(":
                parens += 1
            elif c == ")":
                parens -= 1
            elif c == "{":
                head = code[:i].rstrip()

                if head.endswith(("=", ",", "{", "(")) or parens > 0 or (stack and stack[-1] == "values"):
                    stack.append("values")
                elif head.endswith(")") and re.search(r"\(\s*[\w ]+(\[[^]]*\])?\s*\)$", head) and re.search(r"[=,(&]\s*\([^()]*\)$", head):
                    stack.append("values")
                elif not head and not whole:
                    stack.append("values")
                elif re.search(r"\b(struct|enum|union)\b[^()]*$", head):
                    stack.append("type")
                else:
                    stack.append("body")
            elif c == "}" and stack:
                closed = stack.pop()

                if closed == "body":
                    kind = "control" if stack else "other"

        whole = parens == 0 and code.endswith((";", "{", "}", ":")) and not (stack and stack[-1] == "values")

        if whole:
            before = "open" if code.endswith("{") else "label" if kind == "label" and code.endswith(":") else kind

            if kind == "label" and not code.endswith((":", "{")):
                before = "line-label"

        in_comment = now_comment

    return out


def main():
    check = "--check" in sys.argv

    bad = 0

    for path in [p for p in sys.argv[1:] if p != "--check"]:
        with open(path, encoding="utf-8") as f:
            text = f.read()

        new = "\n".join(spaced(text.split("\n")))

        if [x for x in new.split("\n") if x.strip()] != [x for x in text.split("\n") if x.strip()]:
            sys.exit(f"{path}: more than empty lines would change")

        if new != text and check:
            bad += 1

            old, fresh = text.split("\n"), new.split("\n")

            first = next(i for i, (a, b) in enumerate(zip(old, fresh)) if a != b)

            print(f"{path}:{first + 1}: an empty line is missing", file=sys.stderr)
        elif new != text:
            with open(path, "w", encoding="utf-8") as f:
                f.write(new)

    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
