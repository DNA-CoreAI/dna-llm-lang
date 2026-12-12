#!/usr/bin/env python3
"""End-to-end acceptance harness for dna-llm-lang v0.1.

The harness intentionally executes generated artifacts rather than merely
checking that files were emitted. It writes all artifacts under build/acceptance
(ignored by git) and prints a compact gate table.
"""

from __future__ import annotations

import ctypes
import os
import re
import shutil
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build" / "acceptance"
IS_WINDOWS = os.name == "nt"
EXE = ".exe" if IS_WINDOWS else ""
LIBEXT = ".dll" if IS_WINDOWS else ".so"
SPEC_HINT = "Run 'dnac spec --brief' to refresh all 23 primitives."


@dataclass
class Result:
    gate: str
    ok: bool
    evidence: str


RESULTS: list[Result] = []


def add(gate: str, ok: bool, evidence: str) -> None:
    RESULTS.append(Result(gate, ok, evidence))
    print(f"{'PASS' if ok else 'FAIL'}: {gate}: {evidence}")


def run(cmd: list[str], name: str, check: bool = True) -> subprocess.CompletedProcess[str]:
    env = os.environ.copy()
    cargo_bin = str(Path.home() / ".cargo" / "bin")
    env["PATH"] = cargo_bin + os.pathsep + env.get("PATH", "")
    proc = subprocess.run(
        [str(x) for x in cmd],
        cwd=ROOT,
        env=env,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )
    (BUILD / f"{name}.stdout.log").write_text(proc.stdout, encoding="utf-8", errors="replace")
    (BUILD / f"{name}.stderr.log").write_text(proc.stderr, encoding="utf-8", errors="replace")
    if check and proc.returncode != 0:
        raise RuntimeError(
            f"{name} failed rc={proc.returncode}\nSTDOUT:\n{proc.stdout}\nSTDERR:\n{proc.stderr}"
        )
    return proc


def rustc_path() -> str | None:
    found = shutil.which("rustc")
    if found:
        return found
    candidate = Path.home() / ".cargo" / "bin" / ("rustc.exe" if IS_WINDOWS else "rustc")
    return str(candidate) if candidate.exists() else None


def compile_shared_cpp(src: Path, out: Path, name: str) -> None:
    cmd = [
        "g++",
        "-std=c++17",
        "-O3",
        "-Wall",
        "-Wextra",
        "-Werror",
    ]
    if not IS_WINDOWS:
        cmd.append("-fPIC")
    cmd.append("-shared")
    if IS_WINDOWS:
        cmd += ["-static", "-static-libgcc", "-static-libstdc++"]
    cmd += ["-o", str(out), str(src)]
    proc = run(cmd, name)
    if proc.stderr.strip():
        raise RuntimeError(f"{name} emitted compiler warnings/diagnostics:\n{proc.stderr}")


def compile_rust(src: Path, out: Path, name: str, rustc: str) -> None:
    proc = run(
        [rustc, "--edition=2021", "--crate-type", "cdylib", "-O", "-o", str(out), str(src)],
        name,
    )
    if proc.stderr.strip():
        raise RuntimeError(f"{name} emitted rustc warnings/diagnostics:\n{proc.stderr}")


class LedgerBatch(ctypes.Structure):
    _fields_ = [("amounts", ctypes.c_int64 * 256), ("count", ctypes.c_int32)]


class Board12(ctypes.Structure):
    _fields_ = [("clues", ctypes.c_uint8 * 144), ("blocked", ctypes.c_uint8 * 144)]


class ProbeInput(ctypes.Structure):
    _fields_ = [("limit", ctypes.c_int64), ("forbidden", ctypes.c_int32 * 3)]


def ledger_input(pattern: int) -> tuple[LedgerBatch, int]:
    batch = LedgerBatch()
    if pattern == 0:
        values = [i - 128 for i in range(256)]
    else:
        values = [((i * i + 17 * i) % 97) - 48 for i in range(256)]
    for i, value in enumerate(values):
        batch.amounts[i] = value
    batch.count = 256
    return batch, sum(values)


def check_ledger_runtime(cpp_lib: Path, rust_lib: Path | None) -> str:
    evidence: list[str] = []
    for pattern in (0, 1):
        batch, expected = ledger_input(pattern)
        cpp = ctypes.CDLL(str(cpp_lib))
        cpp.sum_batch.argtypes = [ctypes.POINTER(LedgerBatch)]
        cpp.sum_batch.restype = ctypes.c_int64
        cpp_value = cpp.sum_batch(ctypes.byref(batch))
        if cpp_value != expected:
            raise RuntimeError(f"C++ ledger mismatch pattern={pattern}: got {cpp_value}, want {expected}")
        evidence.append(f"cpp[{pattern}]={cpp_value}")
        if rust_lib is not None:
            rs = ctypes.CDLL(str(rust_lib))
            rs.sum_batch.argtypes = [ctypes.POINTER(LedgerBatch)]
            rs.sum_batch.restype = ctypes.c_int64
            rs_value = rs.sum_batch(ctypes.byref(batch))
            if rs_value != cpp_value or rs_value != expected:
                raise RuntimeError(
                    f"Rust/C++ ledger mismatch pattern={pattern}: rust={rs_value}, cpp={cpp_value}, want={expected}"
                )
            evidence.append(f"rust[{pattern}]={rs_value}")
    return "; ".join(evidence)


def board_input() -> Board12:
    board = Board12()
    for r in range(12):
        for c in range(12):
            i = r * 12 + c
            blocked = 1 if (r == 11 and c == 11) else 0
            board.blocked[i] = blocked
            board.clues[i] = 0 if blocked else ((r + c) % 5)
    return board


def check_board_runtime(lib_path: Path, prefix: str) -> str:
    board = board_input()
    lib = ctypes.CDLL(str(lib_path))
    lib.solve_board.argtypes = [ctypes.POINTER(Board12)]
    lib.solve_board.restype = ctypes.c_int32
    rc = lib.solve_board(ctypes.byref(board))
    if rc != 0:
        raise RuntimeError(f"{prefix} solve_board rc={rc}, want 0")
    out = (ctypes.c_int32 * 144)()
    n = lib.solve_board_solution(out, 144)
    if n != 144:
        raise RuntimeError(f"{prefix} solution length {n}, want 144")
    for r in range(12):
        for c in range(12):
            i = r * 12 + c
            expected = 0 if board.blocked[i] else board.clues[i]
            if out[i] != expected:
                raise RuntimeError(f"{prefix} solution mismatch at ({r},{c}): got {out[i]}, want {expected}")
    return f"{prefix} rc=0, 144/144 cells match clue/blocked constraints"


def check_probe_runtime(lib_path: Path, prefix: str) -> str:
    inp = ProbeInput()
    inp.limit = 6
    lib = ctypes.CDLL(str(lib_path))
    lib.solve_probe.argtypes = [ctypes.POINTER(ProbeInput)]
    lib.solve_probe.restype = ctypes.c_int32
    rc = lib.solve_probe(ctypes.byref(inp))
    if rc != 0:
        raise RuntimeError(f"{prefix} solve_probe rc={rc}, want 0")
    out = (ctypes.c_int32 * 3)()
    n = lib.solve_probe_solution(out, 3)
    values = list(out[:3])
    if n != 3:
        raise RuntimeError(f"{prefix} solution length {n}, want 3")
    if len(set(values)) != 3:
        raise RuntimeError(f"{prefix} alldiff violated: {values}")
    if sum(1 for v in values if v == 0) > 1:
        raise RuntimeError(f"{prefix} atmost violated: {values}")
    if sum(values) != 6:
        raise RuntimeError(f"{prefix} sum constraint violated: {values}")
    if values[0] == 1 and values[1] == 1:
        raise RuntimeError(f"{prefix} implication violated: {values}")
    return f"{prefix} rc=0, solution={values}, composable constraints verified"


def confusion_module(body: str) -> str:
    template = """@module confused_case;
@budget(mem = 1MB, steps = 100);
@exact go() -> i64 {
__BODY__
}
@export c_abi go() -> i64;
"""
    return template.replace("__BODY__", body)


def check_corrective_diagnostics(dnac: Path) -> tuple[bool, str]:
    failures: list[str] = []
    codes: list[str] = []

    proc = run([str(dnac), "check", "tests/confused_syntax.dna"], "15_confused_cfor", check=False)
    output = proc.stdout + proc.stderr
    if proc.returncode == 0 or "error[E001]: C-style for-loop is not valid in .dna" not in output or SPEC_HINT not in output:
        failures.append("c-style-for")
    else:
        codes.append("E001")

    cases: dict[str, tuple[str, str]] = {
        "while": ("    while true {\n        return 0;\n    }", "error[E002]"),
        "def": ("def helper():\n    return 0", "error[E003]"),
        "func": ("func helper() {\n    return 0;\n}", "error[E003]"),
        "fn": ("fn helper() -> i64 {\n    return 0;\n}", "error[E003]"),
        "var_js": ("    var x = 1;\n    return x;", "error[E004]"),
        "printf": ("    printf(\"hi\");\n    return 0;", "error[E005]"),
        "cout": ("    cout << 1;\n    return 0;", "error[E005]"),
        "class": ("class Foo {\n};\n    return 0;", "error[E006]"),
        "python_colon": ("    if x:\n        return 0", "error[E007]"),
        "missing_semi": ("    let x: i64 = 1\n    return x;", "error[E007]"),
        "include": ("#include <stdio.h>\n    return 0;", "error[E008]"),
    }
    for name, (body, marker) in cases.items():
        path = BUILD / f"confused_{name}.dna"
        path.write_text(confusion_module(body), encoding="utf-8")
        proc = run([str(dnac), "check", str(path)], f"15_confused_{name}", check=False)
        output = proc.stdout + proc.stderr
        if proc.returncode == 0 or marker not in output or SPEC_HINT not in output:
            failures.append(name)
        else:
            code = marker[len("error["):-1]
            if code not in codes:
                codes.append(code)

    if failures:
        return False, "corrective diagnostic failures: " + ",".join(failures)
    unique_codes = ",".join(sorted(set(codes)))
    return True, f"corrective matrix {unique_codes}; spec-brief hint present in every rejection"


def main() -> int:
    BUILD.mkdir(parents=True, exist_ok=True)

    # 0. Compiler self-build with warnings denied.
    dnac = ROOT / ("dnac.exe" if IS_WINDOWS else "dnac")
    proc = run(
        ["g++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror", "-o", str(dnac), str(ROOT / "compiler" / "dnac.cpp")],
        "00_compile_dnac",
    )
    brief_proc = run([str(dnac), "spec", "--brief"], "00_spec_brief")
    brief = brief_proc.stdout
    cheat = (ROOT / "CHEATSHEET.md").read_text(encoding="utf-8")
    blocks = brief.strip().split("\n\n")
    primitive_lines = len(blocks[0].splitlines()) if blocks else 0
    approx_tokens = len(brief) / 4
    canonical_ok = False
    if len(blocks) == 2:
        canonical_src = BUILD / "cheatsheet_canonical.dna"
        canonical_src.write_text(blocks[1] + "\n", encoding="utf-8")
        canonical_proc = run([str(dnac), "check", str(canonical_src)], "00_canonical_check")
        canonical_ok = (
            "language version: 0.1 (declared)" in canonical_proc.stdout
            and "budget check: PASS" in canonical_proc.stdout
        )
    spec_ok = (
        brief == cheat
        and primitive_lines == 23
        and approx_tokens < 500
        and canonical_ok
    )
    add(
        "compiler self-build",
        proc.returncode == 0 and not proc.stderr.strip() and spec_ok,
        f"g++ -Wall -Wextra -Werror clean; spec --brief {approx_tokens:.1f}/500 char/4 budget, "
        f"{primitive_lines} primitive lines, exact CHEATSHEET.md, canonical @dna roundtrip",
    )

    # 1. Grammar self-test.
    proc = run([sys.executable, str(ROOT / "tests" / "check_gbnf.py")], "01_gbnf_check")
    gbnf = (ROOT / "grammars" / "dna_v0.1.gbnf").read_text(encoding="utf-8")
    ebnf = (ROOT / "grammars" / "dna_v0.1.ebnf").read_text(encoding="utf-8")
    versioned_grammar = (
        "root ::= version-decl? module-decl" in gbnf
        and "version-decl ::= at-dna int-lit dot int-lit semi" in gbnf
        and "program      ::= version_decl? module_decl" in ebnf
        and 'version_decl ::= "@dna" INT_LIT "." INT_LIT ";" ;' in ebnf
    )
    add(
        "grammar self-test",
        "GBNF CHECK PASS" in proc.stdout and versioned_grammar,
        proc.stdout.strip() + "; optional @dna production present in EBNF+GBNF",
    )

    # 2. ledger static check + translation.
    proc = run([str(dnac), "check", "examples/ledger_sum.dna"], "02_ledger_check")
    ledger_src = (ROOT / "examples" / "ledger_sum.dna").read_text(encoding="utf-8")
    mismatched_src = BUILD / "ledger_version_mismatch.dna"
    mismatched_src.write_text(ledger_src.replace("@dna 0.1;", "@dna 0.2;", 1), encoding="utf-8")
    mismatch = run([str(dnac), "check", str(mismatched_src)], "02_version_mismatch", check=False)
    mismatch_output = mismatch.stdout + mismatch.stderr
    version_gate = (
        "language version: 0.1 (declared)" in proc.stdout
        and mismatch.returncode != 0
        and "error[E010]: unsupported @dna version 0.2" in mismatch_output
        and SPEC_HINT in mismatch_output
    )
    add(
        "ledger_sum static check",
        "budget check: PASS" in proc.stdout and version_gate,
        "dnac check PASS; @dna 0.1 declared/accepted and 0.2 hard-rejected",
    )

    proc = run(
        [str(dnac), "translate", "examples/ledger_sum.dna", "--emit=cpp,rust", "--out-dir=" + str(BUILD)],
        "03_ledger_translate",
    )
    ledger_cpp_src = BUILD / "ledger_sum.cpp"
    ledger_rs_src = BUILD / "ledger_sum.rs"
    add(
        "ledger_sum translate cpp,rust",
        ledger_cpp_src.exists() and ledger_rs_src.exists(),
        "ledger_sum.cpp and ledger_sum.rs emitted",
    )

    ledger_cpp_lib = BUILD / f"ledger_sum_cpp{LIBEXT}"
    compile_shared_cpp(ledger_cpp_src, ledger_cpp_lib, "04_ledger_cpp_compile")
    add("ledger_sum generated C++ compile", True, "g++ shared library clean (no warnings)")

    rustc = rustc_path()
    ledger_rs_lib: Path | None = None
    rust_status = "environment-blocked"
    if rustc:
        ledger_rs_lib = BUILD / f"ledger_sum_rs{LIBEXT}"
        compile_rust(ledger_rs_src, ledger_rs_lib, "05_ledger_rust_compile", rustc)
        rust_status = "rustc cdylib clean (no warnings)"
        add("ledger_sum generated Rust compile", True, rust_status)
    else:
        add(
            "ledger_sum generated Rust compile",
            False,
            "rustc not installed; install with rustup and rerun (environmental blocker)",
        )

    evidence = check_ledger_runtime(ledger_cpp_lib, ledger_rs_lib)
    add(
        "ledger_sum C++/Rust runtime equality",
        rust_status != "environment-blocked",
        "@dna 0.1 versioned source roundtrip; " + evidence,
    )

    # 3. dnac build subcommand through ASCII temp lane.
    built_ledger = BUILD / f"ledger_sum_build{LIBEXT}"
    proc = run(
        [str(dnac), "build", "examples/ledger_sum.dna", "--emit=cpp", "--out=" + str(built_ledger)],
        "07_dnac_build_ledger",
    )
    add("dnac build subcommand", built_ledger.exists() and built_ledger.stat().st_size > 0, "ASCII temp-lane g++ build produced artifact")

    # 4. board12 static memory report, translation, compilation, and runtime.
    proc = run([str(dnac), "check", "examples/board12.dna"], "08_board_check")
    m = re.search(r"total estimate\s+:\s+(\d+) bytes", proc.stdout)
    total = int(m.group(1)) if m else -1
    mem_ok = 0 < total < 4 * 1024 * 1024
    add("board12 static memory < 4MB", mem_ok, f"compiler total estimate={total} bytes (< 4194304)")

    proc = run(
        [str(dnac), "translate", "examples/board12.dna", "--emit=cpp,rust", "--out-dir=" + str(BUILD)],
        "09_board_translate",
    )
    board_cpp_src = BUILD / "board12.cpp"
    board_rs_src = BUILD / "board12.rs"
    board_cpp_lib = BUILD / f"board12_cpp{LIBEXT}"
    compile_shared_cpp(board_cpp_src, board_cpp_lib, "10_board_cpp_compile")
    add("board12 generated C++ compile", True, "g++ shared library clean (no warnings)")

    evidence = check_board_runtime(board_cpp_lib, "cpp")
    add("board12 generated C++ runtime", True, evidence)

    if rustc:
        board_rs_lib = BUILD / f"board12_rs{LIBEXT}"
        compile_rust(board_rs_src, board_rs_lib, "11_board_rust_compile", rustc)
        evidence = check_board_runtime(board_rs_lib, "rust")
        add("board12 generated Rust compile/runtime", True, "rustc clean; " + evidence)
    else:
        add("board12 generated Rust compile/runtime", False, "rustc not installed (environmental blocker)")

    # 5. Composable-constraint probe: alldiff/atmost/sum/implies plus let-in-solve.
    proc = run(
        [str(dnac), "translate", "tests/constraint_probe.dna", "--emit=cpp,rust", "--out-dir=" + str(BUILD)],
        "12_probe_translate",
    )
    probe_cpp_src = BUILD / "constraint_probe.cpp"
    probe_rs_src = BUILD / "constraint_probe.rs"
    probe_cpp_lib = BUILD / f"constraint_probe_cpp{LIBEXT}"
    compile_shared_cpp(probe_cpp_src, probe_cpp_lib, "13_probe_cpp_compile")
    evidence = check_probe_runtime(probe_cpp_lib, "cpp")
    if rustc:
        probe_rs_lib = BUILD / f"constraint_probe_rs{LIBEXT}"
        compile_rust(probe_rs_src, probe_rs_lib, "14_probe_rust_compile", rustc)
        evidence += "; " + check_probe_runtime(probe_rs_lib, "rust")
        add("composable constraint probe", True, evidence + "; both targets clean")
    else:
        add("composable constraint probe", False, evidence + "; rustc missing for Rust half")

    # 6. Deliberate over-budget rejection and corrective foreign-syntax gates.
    proc = run([str(dnac), "check", "tests/fail_budget.dna"], "15_fail_budget", check=False)
    rejected = proc.returncode != 0 and "COMPILE-TIME BUDGET REJECTION" in (proc.stdout + proc.stderr)
    confusion_ok, confusion_evidence = check_corrective_diagnostics(dnac)
    add(
        "fail_budget hard rejection",
        rejected and confusion_ok,
        f"rc={proc.returncode}; rejection marker present; {confusion_evidence}",
    )

    failed = [r for r in RESULTS if not r.ok]
    print("\nAcceptance gate table")
    print("| gate | result | evidence |")
    print("|---|---|---|")
    for r in RESULTS:
        print(f"| {r.gate} | {'PASS' if r.ok else 'FAIL'} | {r.evidence} |")
    print(f"\n{len(RESULTS) - len(failed)}/{len(RESULTS)} gates passed")
    return 1 if failed else 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:  # noqa: BLE001 - acceptance harness must report, not traceback-hide
        print(f"FAIL: acceptance harness exception: {exc}", file=sys.stderr)
        print("\nAcceptance gate table")
        print("| gate | result | evidence |")
        print("|---|---|---|")
        for r in RESULTS:
            print(f"| {r.gate} | {'PASS' if r.ok else 'FAIL'} | {r.evidence} |")
        raise SystemExit(1)
