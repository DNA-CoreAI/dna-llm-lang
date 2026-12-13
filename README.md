# dna-llm-lang

**dna-llm-lang** is an independent, clean-room open-source prototype of the
DNA-IR v0.1 language: a tiny AI-oriented intermediate representation with
compile-time resource budgets and translation to C++17 and Rust.

This repository is intentionally separate from any private solver or runtime
implementation. The solver included in the generated prototype code is a
small textbook backtracker, present only so the end-to-end language pipeline
can be tested. No private constraint-propagation engine, internal solver
algorithm, benchmark artifact, or patent-unpublished implementation detail is
part of this repository.

> **Status: v0.1 prototype / technology preview.** The parser, budget gate,
> C++ emitter, Rust emitter, grammar files, and acceptance harness are real
> and executable, but the language is not yet production complete. See
> [`VALIDATION.md`](VALIDATION.md) for exact gate evidence and honest known
> deviations.

## What is here

- `spec/dna_ir_v0.1.md` — public language specification, including v0.1.1
  errata decisions.
- `grammars/dna_v0.1.ebnf` — standard EBNF grammar.
- `grammars/dna_v0.1.gbnf` — llama.cpp-style GBNF constrained-decoding
  grammar.
- `compiler/dnac.cpp` — single-file, zero-heavy-dependency C++17 compiler
  prototype.
- `examples/` — small `.dna` modules used as executable acceptance tests.
- `tests/` — grammar and end-to-end acceptance harnesses.

## Agent mounting note

Before authoring or repairing `.dna`, read [`CHEATSHEET.md`](CHEATSHEET.md)
(or run `dnac spec --brief`). It is the intentionally thin primitive refresher
for AI agents; keep it in context instead of guessing syntax from other
languages.

## Design rules implemented in v0.1

1. **Low-entropy surface language** — 23 orthogonal primitives, no macros,
   no implicit memory allocation, and a deliberately small statement set.
2. **Mandatory `@budget(mem = ..., steps = ...)`** — every module declares a
   memory and step budget. `dnac check` performs a conservative static memory
   estimate and rejects over-budget modules with a nonzero exit before any
   code generation.
3. **Static contiguous layouts** — `vec<T, N>` and `grid<T, R, C>` are fixed
   size; generated C++ uses `alignas(64)` structures, `__restrict` pointers,
   a fixed static arena for mutable solver state, and a pure C ABI.
4. **No hidden solver dependency** — `@solve` is compiled to a transparent,
   textbook finite-domain backtracking loop with a runtime step fuse.
5. **One source, multiple targets** — `dnac translate` can emit both C++17
   and Rust from the same `.dna` module.

## Quick start

Requirements for the C++ path:

- a C++17 compiler (validated locally with TDM-GCC/g++ 10.3 on Windows);
- Python 3.10+ only for the acceptance harnesses (the compiler itself is C++17).

Build `dnac`:

```sh
g++ -std=c++17 -O2 -Wall -Wextra -Werror -o dnac.exe compiler/dnac.cpp
```

Print the sub-500-token primitive refresher (also checked in as
[`CHEATSHEET.md`](CHEATSHEET.md)):

```sh
./dnac.exe spec --brief
```

Static-check a module:

```sh
./dnac.exe check examples/ledger_sum.dna
```

Translate one source to both targets:

```sh
./dnac.exe translate examples/ledger_sum.dna --emit=cpp,rust --out-dir=dist
```

Build a native shared library through the generated C++17 path:

```sh
./dnac.exe build examples/ledger_sum.dna --emit=cpp --out=dist/ledger_sum.dll
```

`dnac build` copies generated source into an ASCII-only temporary build lane
before invoking `g++`, then copies the artifact back. This avoids a known
MinGW failure mode when the repository path contains non-ASCII characters.

Run the acceptance suite:

```sh
python tests/run_acceptance.py
```

The harness reports grammar validity, compile-time budget rejection, C++/Rust
compilation, and runtime result equality. If Rust is not installed, the harness
marks the Rust execution gate as skipped/environment-blocked rather than
pretending it passed.

## Constraint decoding

`grammars/dna_v0.1.gbnf` is intended for llama.cpp-style grammar-constrained
sampling. Example:

```sh
llama-cli \
  -m ./models/your-local-model.gguf \
  --grammar-file ./grammars/dna_v0.1.gbnf \
  -p "Write a 12x12 board validation module with a 4MB memory budget."
```

`grammars/dna_v0.1.ebnf` is the reference form for tools that accept EBNF,
such as vLLM guided grammar integrations. The EBNF/GBNF pair constrains syntax
only; `dnac check` remains the authoritative semantic and budget gate.

## Scaling to Large Codebases with repo-xray

`dnac` and the companion [`repo-xray`](https://github.com/DNA-CoreAI/repo-xray)
project are intended to form a two-tool closed loop with separate correctness
scopes:

- **`dnac` owns micro-level correctness** for each `.dna` module: syntax and
  type checking, the `@budget` compile-time memory fuse, deterministic
  zero-error emission, and rejection before unsafe generated code can exist.
- **`repo-xray` owns macro-level architecture** across the whole repository:
  polyglot whole-repo xray analysis (including native `.dna` support),
  `--diff-gate` change gating, and `--ratchet` anti-regression baselines.

There is **no code dependency** between the two projects. The linkage is a
documentation and format contract: repo-xray consumes the stable `.dna`
top-level declarations and repository topology, while `dnac` remains the
authoritative compiler gate.

The intended write-time loop for an AI agent or CI job is:

1. **Pre-write topology digest** — capture the current repository dependency
   and architecture baseline with repo-xray before editing.
2. **dna-constrained authoring** — generate or edit `.dna` modules using the
   EBNF/GBNF constrained surface language.
3. **Micro gate** — run `dnac check` on every changed `.dna` module so bad
   types, malformed exports, and over-budget memory are rejected immediately.
4. **Post-write macro gate** — run repo-xray diff/ratchet checks; if the
   change violates architecture or regression policy, reject it with the
   precise violating dependency edges and feed those edges back to the author
   or agent for repair.

For this repository, a directly executable CI-shaped command sequence is:

```sh
dnac check examples/ledger_sum.dna && \
dnac check examples/board12.dna && \
repo-xray --diff-gate --ratchet
```

Because v0.1 `dnac check` accepts one `.dna` file per invocation, the generic
POSIX form for a project whose modules live directly under `src/` is:

```sh
for f in src/*.dna; do dnac check "$f" || exit 1; done && \
  repo-xray --diff-gate --ratchet
```

Use recursive module discovery appropriate to your CI shell when `.dna` files
are nested more deeply. The important contract is the ordering: compiler-budget
micro gates first, then whole-repository topology/regression gates.

## License and licensing intent

The v0.1 repository skeleton, language specification, grammars, compiler
prototype, examples, and tests are currently provided under the permissive
MIT license unless an individual file states otherwise.

The longer-term upstream project intends to explore dual licensing for the
compiler/runtime components (permissive/open use plus a commercial license for
closed commercial embedding). That intent is documented here only; no such
additional restriction is imposed on this v0.1 repository snapshot.

## Ecosystem & Maintainers

Built and maintained by **DNA-CoreAI** (谛纳科技).

- **[`repo-xray`](https://github.com/DNA-CoreAI/repo-xray)** — Multi-language architecture X-ray with `--diff-gate`, `--ratchet`, and `--refactor`.
- **[`dna-llm-lang`](https://github.com/DNA-CoreAI/dna-llm-lang)** — Minimal AI-native language (`.dna`) & deterministic C++/Rust/C translator.
- **DNA-Seed** — Local-CPU deterministic dual-core engine & benchmarks · Website: `dinadna.com` · Contact: `dina@dinadna.com`
