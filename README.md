# Dna-llm-lang

**A minimal, AI-native low-level language (`.dna`) with compile-time memory budgets and deterministic translation to C++17 and Rust.**

> **Status: v0.1 Technology Preview** — The parser, `@budget` static gate, C++17/Rust emitters, EBNF/GBNF grammars, and 14/14 acceptance harness are executable today. See [`VALIDATION.md`](VALIDATION.md) for gate evidence and known v0.1 boundaries, and [`DESIGN.md`](DESIGN.md) for our **32-primitive permanent cap**.

## Why `.dna`?

Mainstream languages carry huge syntax surfaces, hidden allocations, and undefined behavior—causing LLMs to hallucinate syntax or blow up memory on low-level code.

**`.dna` narrows the surface to 23 orthogonal primitives** so AI agents can write fast, deterministic compute kernels with guardrails enforced *before* compilation:

- **Zero-hallucination grammar**: ships with ready-to-use `EBNF` & `GBNF` files for `llama.cpp` / `vLLM` constrained decoding, plus [`CHEATSHEET.md`](CHEATSHEET.md) (`dnac spec --brief`) for cloud LLMs.
- **Compile-time `@budget` fuse**: every module declares `@budget(mem = ..., steps = ...)`. `dnac check` statically estimates memory and rejects over-budget modules before code generation.
- **Cache-friendly C ABI output**: fixed-size `vec<T, N>` / `grid<T, R, C>`, `alignas(64)` structs, `__restrict` pointers, static mutable arena, and dual C++17 + Rust targets from one source.
- **Zero hidden dependencies**: single-file C++17 compiler (`compiler/dnac.cpp`) with a transparent textbook backtracker for testing `@solve` end-to-end.

## Quick Start

**Requirements**: C++17 compiler (tested with `g++ 10.3` / TDM-GCC on Windows); optional Rust toolchain (`rustc`) for Rust backend verification; Python 3.10+ for the test harness.

```sh
# 1. Build the single-file compiler
g++ -std=c++17 -O2 -Wall -Wextra -Werror -o dnac.exe compiler/dnac.cpp

# 2. Static-check syntax, types, and @budget memory limits
./dnac.exe check examples/ledger_sum.dna

# 3. Translate one .dna source to both C++17 and Rust
./dnac.exe translate examples/ledger_sum.dna --emit=cpp,rust --out-dir=dist

# 4. Build a native C-ABI shared library (handles non-ASCII repo paths safely)
./dnac.exe build examples/ledger_sum.dna --emit=cpp --out=dist/ledger_sum.dll

# 5. Run the full acceptance suite
python tests/run_acceptance.py
```

### Using with AI Agents & Local LLMs

- **Cloud LLMs / Coding Agents**: mount [`CHEATSHEET.md`](CHEATSHEET.md) (or run `./dnac.exe spec --brief`) so the agent never drifts into C++/Python syntax during long sessions.
- **Local LLMs (`llama.cpp` / `vLLM`)**: enforce syntax at token-sampling time via `grammars/dna_v0.1.gbnf` or `grammars/dna_v0.1.ebnf`:

```sh
llama-cli \
  -m ./models/your-local-model.gguf \
  --grammar-file ./grammars/dna_v0.1.gbnf \
  -p "Write a 12x12 board validation module with a 4MB memory budget."
```

## Scaling to Large Codebases with `repo-xray`

Pair `dnac` with our companion tool **[`DNA-CoreAI/repo-xray`](https://github.com/DNA-CoreAI/repo-xray)** for a complete AI-native engineering loop—with **zero code dependency** between the two repositories:

| Layer | Tool | What it enforces |
| :--- | :--- | :--- |
| **Micro (per-module)** | `dnac check` | Syntax, types, `@budget` compile-time memory fuse, deterministic C++/Rust output |
| **Macro (whole-repo)** | `repo-xray` | Polyglot dependency graph (incl. `.dna`), `--diff-gate` PR checks, `--ratchet` baselines |

**Closed-loop CI / Agent workflow**:

1. Feed `repo-xray`'s compact topology digest to the AI before editing.
2. Author `.dna` modules with GBNF / `CHEATSHEET.md`.
3. Gate every changed file with `dnac check`, then enforce repo-wide invariants with `repo-xray`:

```sh
# Example on this repository
dnac check examples/ledger_sum.dna && \
dnac check examples/board12.dna && \
repo-xray --diff-gate --ratchet

# Generic POSIX loop for src/*.dna
for f in src/*.dna; do dnac check "$f" || exit 1; done && \
  repo-xray --diff-gate --ratchet
```

## Repository Map

| Path | Description |
| :--- | :--- |
| `compiler/dnac.cpp` | Single-file, zero-heavy-dependency C++17 compiler prototype |
| `spec/dna_ir_v0.1.md` | Public DNA-IR v0.1 specification & errata |
| `grammars/` | `dna_v0.1.ebnf` (vLLM/standard) & `dna_v0.1.gbnf` (`llama.cpp`) |
| `CHEATSHEET.md` | Thin 23-primitive refresher for AI coding agents |
| `DESIGN.md` | Language constitution (32-primitive permanent cap & roadmap) |
| `VALIDATION.md` | Acceptance gate results & honest v0.1 known limitations |
| `examples/` & `tests/` | Executable `.dna` modules & end-to-end verification harnesses |

## License & Clean-Room Boundary

- **License**: Released under the permissive **MIT License** (see [`LICENSE`](LICENSE)).
- **Clean-room boundary**: This repository is strictly independent from any private solver engine, proprietary runtime, benchmark artifact, or unpublished patent material. The generated `@solve` loop uses only a small textbook backtracker to keep the compiler pipeline self-contained and verifiable. Please preserve this boundary in all contributions.

## Ecosystem & Maintainers

Built and maintained by **DNA-CoreAI** (谛纳科技).

- **[`dna-llm-lang`](https://github.com/DNA-CoreAI/dna-llm-lang)** — Minimal AI-native language (`.dna`) & deterministic C++/Rust/C translator.
- **[`repo-xray`](https://github.com/DNA-CoreAI/repo-xray)** — Multi-language architecture X-ray with `--diff-gate` & `--ratchet`.
- **DNA-Seed** — Local-CPU deterministic dual-core engine & benchmarks · Website: `dinadna.com` · Contact: `dina@dinadna.com`
