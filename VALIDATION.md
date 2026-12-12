# Validation report — dna-llm-lang v0.1

Date: 2026-12-13 (local UTC+08:00)

This file records what was actually executed. It is intentionally explicit
about prototype limits; passing gates below do **not** mean the language or
solver is production complete.

## Environment

- OS: Windows (MSYS/bash shell used for commands)
- C++ compiler: `g++.exe (tdm64-1) 10.3.0`
- Rust compiler: `rustc 1.100.1 (20ddd0171 2026-11-25)`, installed user-locally
  with rustup minimal profile during this validation because `rustc`/`cargo`
  were initially absent
- Python: 3.13.2 (acceptance harness only; `dnac` itself is C++17)

## Input-spec provenance check

The two user-supplied files `dna_ir_v0_1.md` and `dna_ir_v0_1_1.md` were byte
identical (`cmp` exit 0; both SHA-256
`838c316c1c9c0f348a1b54f8f5e598053c8353b56094c696e41355ef7d54c247`). The v0.1.1
text was therefore treated as identical to v0.1, with the separate errata
incorporated into `spec/dna_ir_v0.1.md`.

Clean-room boundary check: this repository uses only the public spec/errata
and the explicitly authorized clean-room `dnac.cpp` implementation as a
reference/adaptation starting point. No file or content from private solver
cores, private tools, benchmark result directories, or internal algorithms was
copied here.

## Acceptance gate table

Latest command:

```sh
python tests/run_acceptance.py
```

Result: **14/14 gates passed, exit code 0**.

| gate | result | evidence |
|---|---|---|
| compiler self-build | PASS | g++ -Wall -Wextra -Werror clean; spec --brief 204.0/500 char/4 budget, 23 primitive lines, exact CHEATSHEET.md, canonical @dna roundtrip |
| grammar self-test | PASS | GBNF CHECK PASS: H:\dna-llm-lang\grammars\dna_v0.1.gbnf (98 rules, 23 primitives present); optional @dna production present in EBNF+GBNF |
| ledger_sum static check | PASS | dnac check PASS; @dna 0.1 declared/accepted and 0.2 hard-rejected |
| ledger_sum translate cpp,rust | PASS | ledger_sum.cpp and ledger_sum.rs emitted |
| ledger_sum generated C++ compile | PASS | g++ shared library clean (no warnings) |
| ledger_sum generated Rust compile | PASS | rustc cdylib clean (no warnings) |
| ledger_sum C++/Rust runtime equality | PASS | @dna 0.1 versioned source roundtrip; cpp[0]=-128; rust[0]=-128; cpp[1]=-192; rust[1]=-192 |
| dnac build subcommand | PASS | ASCII temp-lane g++ build produced artifact |
| board12 static memory < 4MB | PASS | compiler total estimate=29760 bytes (< 4194304) |
| board12 generated C++ compile | PASS | g++ shared library clean (no warnings) |
| board12 generated C++ runtime | PASS | cpp rc=0, 144/144 cells match clue/blocked constraints |
| board12 generated Rust compile/runtime | PASS | rustc clean; rust rc=0, 144/144 cells match clue/blocked constraints |
| composable constraint probe | PASS | cpp rc=0, solution=[0, 1, 5], composable constraints verified; rust rc=0, solution=[0, 1, 5], composable constraints verified; both targets clean |
| fail_budget hard rejection | PASS | rc=1; rejection marker present; corrective matrix E001,E002,E003,E004,E005,E006,E007,E008; spec-brief hint present in every rejection |

The composable-constraint probe additionally exercises `alldiff`, `atmost`,
`sum`, nested `implies`, and `let` inside `@solve`, because those were errata
hot spots. It is an extra regression gate, not part of the minimum requested
acceptance list.

The anti-forgetting gates intentionally keep the table at 14 rows while adding
assertions inside existing rows: `dnac spec --brief` must exactly match
`CHEATSHEET.md` after newline normalization, expose 23 primitive-signature
lines, stay below the chars/4 approximate 500-token budget, and its embedded
canonical example must compile as declared `@dna 0.1`. The negative compiler
row also executes the checked-in C-style-`for` confusion file plus generated
`while`, `def`/`func`/`fn`, JavaScript-`var`, `printf`/`cout`, Python-block,
missing-semicolon, `class`, and `#include` cases; every rejection must end in
the corrective `dnac spec --brief` refresher hint.

## Explicit non-ASCII build-lane check

A copy of `examples/ledger_sum.dna` was built from the deliberately non-ASCII
path `H:\tmp\dnac-nonascii-测试\ledger_sum.dna` with output in the same
directory. `dnac build` succeeded (exit 0). The visible compile lane in the
log was ASCII-only:

```text
<USER>/dnac_build_lane/ledger_sum.cpp
<USER>/dnac_build_lane/ledger_sum.dll
```

and the resulting DLL was copied back to the non-ASCII output directory.

## Budget-gate evidence

`tests/fail_budget.dna` declares a 64x64 grid and solve variable domain but
only a 1KB memory budget. The compiler printed the static report and then:

```text
[dnac] COMPILE-TIME BUDGET REJECTION: estimate 353376 exceeds declared mem budget 1024 -- program refused before code generation or execution.
```

The exact total can change if the conservative estimator is refined; the
important gate is nonzero exit before emission. The acceptance harness checks
both conditions.

## Honest prototype deviations and limitations

1. **Toy solve backend.** `@solve` code uses a transparent textbook
   finite-domain backtracker with a runtime step fuse. It has no propagation,
   CDCL, learned clauses, private solver core, or production performance
   claim.
2. **Exact-width narrowing.** `exact<W>` is accepted only for `1 <= W <= 64`
   and lowered to signed 64-bit arithmetic. `u64` expressions also pass
   through the prototype's internal signed i64 expression representation.
3. **Type checking is useful but not complete.** The checker validates names,
   scopes, arity, shapes, Boolean/numeric categories, export signatures, loop
   bounds, and collection extents. It does not yet enforce a full bitwidth-
   exact zero-implicit-conversion type system. This is a deliberate v0.1
   limitation because the language currently has no cast primitive.
4. **Exact assertions have no distinct error channel.** In generated v0.1
   exact exports, assertion failure returns numeric zero. That is visible in
   generated code but semantically limited; a future ABI should expose a
   status/result pair.
5. **`let` is a scoped immutable binding.** The narrative ledger pseudocode's
   loop-carried accumulator pattern is not a well-defined mutable update in
   v0.1. The checked-in ledger example therefore uses `sum(b.amounts)` rather
   than relying on shadowed `let` accumulation.
6. **Rust FFI uses unsafe at the boundary.** Exact functions dereference raw
   C pointers in small FFI glue. The solve backend additionally uses mutable
   static arena state through unsafe code. Generated Rust has no `Vec`, `Box`,
   or heap allocation, but it is not claimed to be `#![forbid(unsafe_code)]`
   or fully `no_std`.
7. **Runtime indexing is unchecked.** Static shapes are checked at compile
   time, but dynamic array indexes in generated code are not yet bounds
   checked.
8. **One solve block.** The prototype accepts at most one `@solve` block per
   module and one terminal `@export`. Direct `vec`/`grid` parameters are
   rejected; wrap composite inputs in `@data` structs.
9. **No fast tier or C backend.** There is no Copy-and-Patch/QBE/Cranelift
   tier, no pure C11 emitter, and no automatic `.h` emitter in this snapshot.
10. **Memory estimator is conservative.** It counts declared public data
    layouts even though callers own that memory, uses a fixed 8192-byte
    runtime allowance, and adds scheduler/recursion safety margins. Generated
    C++ additionally contains a compile-time `static_assert` that
    `sizeof(DnaArena)` does not exceed the declared memory budget.
11. **GBNF validation level.** `tests/check_gbnf.py` validates balanced rules,
    references, unsupported EBNF operators, root presence, and primitive
    spellings. No `llama-cli` binary was available in the environment, so the
    grammar was not additionally parsed by llama.cpp's own compiled parser.
    The grammar uses the documented llama.cpp GBNF subset (dashed lowercase
    rules, literals, classes, grouping, alternation, `* + ?`).
12. **`u32` narrative-example inconsistency.** The narrative example used
    `u32`, but `u32` is absent from the normative 23-primitive scalar table.
    This repository keeps the 23-primitive boundary and uses `i32` for the
    ledger `count` field. The discrepancy is recorded as spec erratum 4.
13. **Concurrent build-lane use is not isolated.** `dnac build` uses a shared
    `dnac_build_lane` directory name. Parallel `dnac` processes can collide;
    use serialized builds in v0.1.
14. **Corrective scan is intentionally heuristic.** The foreign-syntax scan is
    a cheap line-oriented pre-parse orienting layer, not a second grammar.
    It targets high-confidence C++/Python/JavaScript/Rust shapes and every
    diagnostic points back to `dnac spec --brief`; it is not a general natural
    language error recovery system.
15. **Version directive is strict.** `@dna 0.1;` is optional metadata and must
    be complete on physical line 1 when present. The prototype accepts exactly
    0.1, treats omission as implicit 0.1, and hard-rejects other versions
    rather than guessing forward-compatible semantics.

## Reproduction

```sh
# compiler
g++ -std=c++17 -O2 -Wall -Wextra -Werror -o dnac.exe compiler/dnac.cpp

# individual smoke commands
./dnac.exe spec --brief
./dnac.exe check examples/ledger_sum.dna
./dnac.exe translate examples/ledger_sum.dna --emit=cpp,rust --out-dir=build/manual
./dnac.exe build examples/ledger_sum.dna --emit=cpp --out=build/manual/ledger_sum.dll

# full acceptance suite
python tests/run_acceptance.py
```

If Rust is not already installed, a user-local installation can be performed
with rustup:

```powershell
curl.exe -L https://win.rustup.rs/x86_64 -o rustup-init.exe
.\rustup-init.exe -y --profile minimal --default-toolchain stable
```

Then reopen the shell or prepend `%USERPROFILE%\.cargo\bin` to `PATH` and run
the acceptance suite again.

## v0.1.1 integrity patch (dogfood-driven)

The first AI dogfood audit (`H:\dna-dogfood\DOGFOOD_REPORT.md`, external to
this repo) found three real defects; all are fixed and regression-locked in
this patch, with the acceptance suite still at 14/14 gates:

1. **Shadowed `let` emitted invalid C++** (Rust was well-defined; C++ hit
   undefined behavior because the declarator is in scope in its own
   initializer). Ruling: shadowing is now a compile-time error everywhere,
   with a corrective message pointing at the planned v0.2 loop-carried-state
   primitive. Repro evidence: `dnac check` on a shadowing program now fails
   with `shadowing is not valid in .dna v0.1`.
2. **`steps` budget was not enforced for `@exact`.** Since `@exact` has no
   calls, no recursion, no `while`, and only integer-literal `for` ranges,
   worst-case steps are exactly computable at compile time. The compiler now
   estimates them (1 per statement; a loop costs `(hi-lo) * (1 + body)`)
   and hard-rejects modules whose worst `@exact` invocation exceeds the
   declared budget — strictly stronger than runtime enforcement. Evidence:
   a `steps = 1` module running a 100-iteration loop is now rejected at
   compile time with `worst-case @exact step count 201 exceeds declared
   steps budget 1` (201 = 100 × (1+1) + 1, matching the documented cost
   model). `@solve` search remains runtime-fused because depth is dynamic.
3. **Direct `vec`/`grid` parameter spec/grammar mismatch.** The grammar
   admitted collection-typed parameters the implementation correctly
   rejected; spec, EBNF, and GBNF now carry the explicit v0.1 ruling: wrap
   composite data in `@data` structs.

Additionally the foreign-syntax corrective matrix gained E011 (`++`/`--`),
E012 (`if`/`else` branching), and E013 (`%`, `^`, `&`, `|`, `~` bitwise or
modulo operators), each with v0.2-roadmap-aware corrective guidance. The
`spec --brief` card remains exactly 23 primitive lines at ~204/500 tokens;
enforcement of the new rules is deliberately carried by the error channel,
not the card.
