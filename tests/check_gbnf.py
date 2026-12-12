#!/usr/bin/env python3
"""Small self-contained GBNF syntax sanity checker.

This is not a replacement for llama.cpp's own parser, but it catches the
failure modes that matter for this repository: unbalanced rules/groups,
unsupported EBNF-style operators, duplicate rule names, missing references,
missing root, and malformed string/character-class literals.
"""

from __future__ import annotations

import re
import sys
from dataclasses import dataclass
from pathlib import Path

RULE_RE = re.compile(r"^([a-z][a-z0-9-]*)\s*::=\s*(.*)$")
NAME_RE = re.compile(r"[a-z][a-z0-9-]*")

PRIMITIVES = [
    "@module", "@budget", "@data", "@exact", "@solve", "@export",
    "bool", "u8", "i32", "i64", "u64", "exact",
    "vec", "grid",
    "var", "domain", "alldiff", "atmost", "sum", "implies",
    "for", "let", "assert",
]


@dataclass
class Token:
    kind: str
    text: str
    line: int
    col: int


class GbnfError(ValueError):
    pass


def strip_comment(line: str) -> str:
    # The checked-in grammar intentionally does not use comments. This helper
    # is conservative: # inside quoted strings is preserved.
    out: list[str] = []
    in_string = False
    escaped = False
    for ch in line:
        if in_string:
            out.append(ch)
            if escaped:
                escaped = False
            elif ch == "\\":
                escaped = True
            elif ch == '"':
                in_string = False
        else:
            if ch == '"':
                in_string = True
                out.append(ch)
            elif ch == "#":
                break
            else:
                out.append(ch)
    return "".join(out)


def lex(text: str, line: int) -> list[Token]:
    tokens: list[Token] = []
    i = 0
    while i < len(text):
        ch = text[i]
        col = i + 1
        if ch.isspace():
            i += 1
            continue
        if text.startswith("::=", i):
            raise GbnfError(f"line {line}:{col}: stray ::= inside rule body")
        if ch == '"':
            j = i + 1
            escaped = False
            while j < len(text):
                cj = text[j]
                if escaped:
                    escaped = False
                elif cj == "\\":
                    escaped = True
                elif cj == '"':
                    break
                j += 1
            if j >= len(text):
                raise GbnfError(f"line {line}:{col}: unterminated string literal")
            tokens.append(Token("STRING", text[i : j + 1], line, col))
            i = j + 1
            continue
        if ch == "[":
            j = i + 1
            escaped = False
            while j < len(text):
                cj = text[j]
                if escaped:
                    escaped = False
                elif cj == "\\":
                    escaped = True
                elif cj == "]":
                    break
                j += 1
            if j >= len(text):
                raise GbnfError(f"line {line}:{col}: unterminated character class")
            tokens.append(Token("CLASS", text[i : j + 1], line, col))
            i = j + 1
            continue
        if ch in "()|*+?":
            tokens.append(Token(ch, ch, line, col))
            i += 1
            continue
        if ch in "{}":
            raise GbnfError(
                f"line {line}:{col}: unsupported EBNF operator '{ch}' in GBNF"
            )
        m = NAME_RE.match(text, i)
        if m:
            tokens.append(Token("NAME", m.group(0), line, col))
            i = m.end()
            continue
        raise GbnfError(f"line {line}:{col}: unexpected character {ch!r}")
    return tokens


class BodyParser:
    def __init__(self, tokens: list[Token], rule: str):
        self.tokens = tokens
        self.rule = rule
        self.pos = 0
        self.refs: set[str] = set()

    def error(self, tok: Token | None, message: str) -> GbnfError:
        if tok is None:
            return GbnfError(f"rule {self.rule}: end of body: {message}")
        return GbnfError(f"rule {self.rule} line {tok.line}:{tok.col}: {message}")

    def peek(self) -> Token | None:
        if self.pos >= len(self.tokens):
            return None
        return self.tokens[self.pos]

    def pop(self) -> Token:
        tok = self.peek()
        if tok is None:
            raise self.error(None, "unexpected end")
        self.pos += 1
        return tok

    def parse_expr(self) -> None:
        self.parse_seq()
        while self.peek() is not None and self.peek().kind == "|":
            self.pop()
            if self.peek() is None or self.peek().kind in {"|", ")"}:
                raise self.error(self.peek(), "empty alternative")
            self.parse_seq()

    def parse_seq(self) -> None:
        count = 0
        while True:
            tok = self.peek()
            if tok is None or tok.kind in {"|", ")"}:
                break
            self.parse_postfix()
            count += 1
        if count == 0:
            raise self.error(self.peek(), "empty sequence")

    def parse_postfix(self) -> None:
        self.parse_atom()
        while self.peek() is not None and self.peek().kind in {"*", "+", "?"}:
            self.pop()

    def parse_atom(self) -> None:
        tok = self.pop()
        if tok.kind in {"STRING", "CLASS"}:
            return
        if tok.kind == "NAME":
            self.refs.add(tok.text)
            return
        if tok.kind == "(":
            if self.peek() is not None and self.peek().kind == ")":
                raise self.error(self.peek(), "empty group")
            self.parse_expr()
            close = self.peek()
            if close is None or close.kind != ")":
                raise self.error(close, "missing closing ')'")
            self.pop()
            return
        raise self.error(tok, f"unexpected token {tok.text!r}")

    def finish(self) -> set[str]:
        self.parse_expr()
        rest = self.peek()
        if rest is not None:
            raise self.error(rest, f"unexpected trailing token {rest.text!r}")
        return self.refs


def load_rules(path: Path) -> tuple[dict[str, str], dict[str, int]]:
    if not path.exists():
        raise GbnfError(f"missing grammar file: {path}")
    logical: list[tuple[int, str]] = []
    current_line = 0
    current = ""
    for lineno, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        line = strip_comment(raw).strip()
        if not line:
            continue
        if RULE_RE.match(line):
            if current:
                logical.append((current_line, current))
            current_line = lineno
            current = line
        else:
            if not current:
                raise GbnfError(f"line {lineno}: content before first rule")
            current += " " + line
    if current:
        logical.append((current_line, current))

    rules: dict[str, str] = {}
    lines: dict[str, int] = {}
    for lineno, line in logical:
        m = RULE_RE.match(line)
        if not m:
            raise GbnfError(f"line {lineno}: malformed rule header")
        name, body = m.groups()
        if name in rules:
            raise GbnfError(f"line {lineno}: duplicate rule {name!r}")
        if not body.strip():
            raise GbnfError(f"line {lineno}: empty rule body for {name!r}")
        rules[name] = body
        lines[name] = lineno
    return rules, lines


def validate(path: Path) -> list[str]:
    rules, lines = load_rules(path)
    if "root" not in rules:
        raise GbnfError("grammar has no root rule")
    all_refs: dict[str, set[str]] = {}
    for name, body in rules.items():
        parser = BodyParser(lex(body, lines[name]), name)
        all_refs[name] = parser.finish()
    missing: list[str] = []
    for name, refs in sorted(all_refs.items()):
        for ref in sorted(refs):
            if ref not in rules:
                missing.append(f"{name} -> {ref}")
    if missing:
        raise GbnfError("undefined rule references: " + ", ".join(missing))

    # Detect direct unsupported repetition of repetition visually. The parser
    # accepts it for simplicity, but llama.cpp-style grammars do not need it.
    for name, body in rules.items():
        compact = re.sub(r'"(?:\\.|[^"\\])*"', '""', body)
        if re.search(r"[*+?]\s*[*+?]", compact):
            raise GbnfError(f"rule {name}: repeated postfix operator")

    return sorted(rules)


def main(argv: list[str]) -> int:
    repo = Path(__file__).resolve().parents[1]
    path = Path(argv[1]) if len(argv) > 1 else repo / "grammars" / "dna_v0.1.gbnf"
    try:
        rule_names = validate(path)
        text = path.read_text(encoding="utf-8")
        missing_primitives = [p for p in PRIMITIVES if p not in text]
        if missing_primitives:
            raise GbnfError(
                "grammar does not mention all 23 primitive spellings; missing: "
                + ", ".join(missing_primitives)
            )
    except GbnfError as exc:
        print(f"GBNF CHECK FAIL: {exc}", file=sys.stderr)
        return 1
    print(f"GBNF CHECK PASS: {path} ({len(rule_names)} rules, 23 primitives present)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
