# DNA-IR v0.1 Language Specification

DNA-IR is a deliberately small intermediate representation intended to be easy
for language models to emit and easy for a static compiler to validate. It is
not a general-purpose programming language. It is a constrained description of
fixed-layout data, exact arithmetic kernels, finite-domain search problems,
and a C ABI export boundary.

This document is the public v0.1/v0.1.1 specification for the independent
`dna-llm-lang` repository. It incorporates the errata decisions listed in
Section 7.

## 1. Design rules

1. **Low entropy:** the language has 23 orthogonal primitives and one standard
   spelling for each construct.
2. **Explicit resource budget:** every module declares
   `@budget(mem = ..., steps = ...)` immediately after `@module`. A compiler
   must statically estimate memory before code generation and must hard-reject
   a module whose estimate exceeds the declared memory budget.
3. **Fixed contiguous layout:** all collections are fixed-size `vec` or
   `grid` values. There are no raw pointers, dynamic arrays, garbage
   collection, or implicit heap allocation in the language.
4. **Intent/implementation separation:** `@exact` describes exact arithmetic
   kernels; `@solve` describes finite-domain variables and hard constraints.
   The language does not mandate a particular solver implementation.
5. **C ABI interoperability:** an exported function has a plain C ABI using
   fixed-width integer types and C-layout data structures.

## 2. The 23 primitives

| Category | Primitive tokens | Count |
|---|---|---:|
| Top-level structure | `@module`, `@budget`, `@data`, `@exact`, `@solve`, `@export` | 6 |
| Scalar types | `bool`, `u8`, `i32`, `i64`, `u64`, `exact<W>` | 6 |
| Static collection layouts | `vec<T, N>`, `grid<T, R, C>` | 2 |
| Constraint/search vocabulary | `var`, `domain`, `alldiff`, `atmost`, `sum`, `implies` | 6 |
| Control/assertion vocabulary | `for`, `let`, `assert` | 3 |
| **Total** | | **23** |

`return` is required syntax inside `@exact` but is treated as a terminator
rather than an independent orthogonal primitive in the v0.1 count.

## 3. Lexical structure

- Comments begin with `//` and continue to end of line.
- A module may optionally begin with the physical-first-line metadata
  directive `@dna 0.1;`. The complete directive must fit on line 1. The
  directive form is part of the grammar rather than a comment so constrained
  decoding and compiler validation can see it; it is metadata and is not one
  of the 23 language primitives.
- `IDENT` is `[a-zA-Z_][a-zA-Z0-9_]*`.
- `INT_LIT` is a nonempty decimal digit sequence. Negative integers must be
  expressed by subtraction (for example `0 - 1`), because unary minus is not
  a primitive.
- `SIZE_LIT` is `INT_LIT` followed by `KB` or `MB`; the multipliers are
  binary (`1024` and `1024*1024`).
- `true` and `false` are Boolean literals.

## 4. Reference grammar

The machine-readable grammar lives in `../grammars/dna_v0.1.ebnf`. In short:

```ebnf
program      ::= version_decl? module_decl budget_decl data_decl* (exact_decl | solve_decl)+ export_decl ;
version_decl ::= "@dna" INT_LIT "." INT_LIT ";" ;
module_decl  ::= "@module" IDENT ";" ;
budget_decl  ::= "@budget" "(" "mem" "=" SIZE_LIT "," "steps" "=" INT_LIT ")" ";" ;
data_decl    ::= "@data" IDENT "{" field_decl+ "}" ;
exact_decl   ::= "@exact" IDENT "(" param_list? ")" "->" scalar_type "{" exact_stmt+ "}" ;
solve_decl   ::= "@solve" IDENT "(" param_list? ")" "{" solve_stmt+ "}" ;
export_decl  ::= "@export" "c_abi" IDENT "(" param_list? ")" "->" scalar_type ";" ;
```

Top-level declarations are ordered: at most one leading `@dna` version
directive, exactly one `@module`, exactly one `@budget`, zero or more `@data`
blocks, one or more `@exact`/`@solve` blocks, and exactly one terminal
`@export`.

The token spellings, ordering, and parameter/result shapes of `@module`,
`@budget`, and `@export` are a stable-format contract for external analyzers:
tools may parse those declarations without invoking `dnac`, and incompatible
surface-format changes require a language-specification version bump. The
optional `@dna` directive is deliberately outside that triple so legacy v0.1
files remain valid; analyzers that consume versioned files must skip exactly
one leading `@dna MAJOR.MINOR;` line before reading `@module`.

## 5. Types

### Scalar types

| DNA type | v0.1 C ABI representation |
|---|---|
| `bool` | `uint8_t` / `u8` with values 0 or 1 |
| `u8` | `uint8_t` / `u8` |
| `i32` | `int32_t` / `i32` |
| `i64` | `int64_t` / `i64` |
| `u64` | `uint64_t` / `u64` |
| `exact<W>` | v0.1 prototype narrows `W <= 64` to signed 64-bit arithmetic |

A conforming implementation must reject `exact<W>` widths it cannot represent.
The v0.1 prototype accepts only `1 <= W <= 64` and honestly documents the
narrowing to `i64`.

### Collection types

- `vec<T, N>` is a contiguous array of exactly `N` scalar values.
- `grid<T, R, C>` is a contiguous row-major array of exactly `R*C` scalar
  values. Index `[r, c]` maps to `[r*C + c]`.

Collection extents must be positive compile-time integer literals.

## 6. Statements and expressions

### `@exact`

An exact block contains `let`, compile-time bounded `for`, `assert`, and
`return` statements. Loop ranges are half-open (`lo..hi`) and both bounds are
integer literals. Arithmetic expressions are strictly left-associative: the
grammar intentionally has no operator-precedence tower. Use parentheses for
explicit grouping.

`sum(ref)` may aggregate a static array-like reference. In the v0.1 prototype
`sum` over caller-supplied data arrays is supported, which makes exact kernels
such as fixed-size ledger summation concise without introducing mutation or a
hidden heap.

### `@solve`

A solve block declares finite-domain variables with:

```dna
var cell: grid<u8, 12, 12> domain 0..4;
```

The domain bounds are inclusive integer literals. Composite variables are
flattened in row-major order. `for` loops in solve blocks are compile-time
unrolled. `let` inside a solve block is a compile-time named expression that is
inlined during flattening; it does not create a decision variable.

Constraint expressions are composable Boolean expressions. In particular,
`alldiff`, `atmost`, `sum`, and `implies` may occur inside an expression tree
where Boolean interpretation is meaningful.

### Constraint primitive shapes

- `alldiff(ref)` — all flattened slots in a solve-variable array are pairwise
  distinct.
- `atmost(n, ref, value)` — at most `n` flattened slots in `ref` equal
  `value`; `n` may be an integer literal or an arithmetic expression.
- `sum(ref)` — arithmetic sum of all flattened slots in `ref` (or, in the
  prototype's exact-kernel extension, a static data array).
- `implies(a, b)` — Boolean implication, equivalent to `(!a) || b` where
  nonzero means true.
- `expr cmp_op expr` — comparison expression.

### Assertions

`assert` accepts a comparison or arithmetic Boolean expression. Comparison
expressions evaluate to 0 or 1. The v0.1 C ABI has no separate error channel;
the prototype documents exact-assert failure behavior in `VALIDATION.md`.

## 7. v0.1.1 errata and implementation rulings

The original v0.1 text contained four inconsistencies. Rulings 1-4 resolve
those inconsistencies; ruling 5 is an additive anti-forgetting metadata
clarification adopted by this repository:

1. **Assert comparisons:** although the first grammar draft only allowed an
   arithmetic expression after `assert`, examples used forms such as
   `assert acc >= 0`. The grammar is therefore extended so `assert` accepts a
   comparison expression.
2. **`let` in `@solve`:** the first grammar draft omitted `let` from
   `solve_stmt` while examples used it. It is now allowed and means an inline
   compile-time named expression.
3. **Composable constraints:** examples used constraint forms inside
   `implies`. Constraint primitives are therefore composable Boolean
   expression forms rather than top-level-only statements.
4. **`u32` in the narrative ledger example:** the narrative example used a
   `u32` field even though `u32` is not one of the 23 primitive scalar type
   spellings in the normative table. The v0.1 prototype does not add a 24th
   primitive; the checked-in `examples/ledger_sum.dna` uses `i32` for that
   padding/count field instead. A future spec revision may either add `u32`
   deliberately or remove it from the example.
5. **Optional `@dna` version directive:** a file may begin with `@dna 0.1;`
   as a complete physical-first-line declaration. The directive spelling is
   grammatical rather than a comment because comments disappear before both
   constrained decoding and compiler validation. It is metadata, not a 24th
   primitive. Omitting it means implicit v0.1 for backward compatibility.
   This prototype accepts exactly version 0.1 and hard-rejects mismatches;
   warning-and-continuing would imply forward-compatibility semantics that
   v0.1 does not define.

Additionally, arithmetic is strictly left-associative. This is intentional:
there is no hidden precedence table for a model or user to remember.

6. **No shadowing (v0.1.1):** reusing a visible local name in a nested scope
   is a compile-time error. The two backends disagree on shadowing semantics
   (Rust binds the right-hand side to the outer variable; in C++ the
   declarator is in scope within its own initializer, which is undefined
   behavior), so the only honest portable semantics is no shadowing at all.
   Loop-carried state is a planned v0.2 primitive; until then, choose a fresh
   name.
7. **Compile-time `@exact` step accounting (v0.1.1):** `@exact` code has no
   function calls, no recursion, no `while`, and every `for` range is a pair
   of integer literals, so its worst-case step count is exactly computable
   before code generation. Cost model: 1 step per executed statement; a
   `for` loop costs `(hi - lo) * (1 + body cost)`, the extra 1 per iteration
   charging the loop control itself. A compiler must hard-reject a module
   whose worst single `@exact` invocation exceeds the declared steps budget
   (saturating arithmetic protects the estimate itself). `@solve` search
   remains runtime-enforced because search depth is dynamic.
8. **Direct `vec`/`grid` parameters (v0.1.1 clarification):** although the
   grammar shape `param ::= IDENT ":" (type_expr | IDENT)` admits collection
   types, direct `vec`/`grid` parameters are not implemented in v0.1; wrap
   composite data in `@data` structs and pass the struct type instead. A v0.1
   compiler must reject direct collection parameters with a corrective
   diagnostic rather than silently miscompiling them.
9. **Foreign-operator corrective diagnostics (v0.1.1):** because `%`, `^`,
   `&`, `|`, `~`, `++`, `--`, and `if`/`else` never appear in valid v0.1
   programs, a compiler should diagnose them as foreign-syntax slips (E011,
   E012, E013) with corrective guidance instead of generic lexer errors.

## 8. Compiler requirements

A v0.1 compiler prototype must provide at least:

```sh
dnac spec --brief
dnac check file.dna
dnac translate file.dna --emit=cpp,rust --out-dir=DIR
dnac build file.dna --emit=cpp --out=LIB
```

`check` must parse, perform static semantic checks, print the static memory
report, and return nonzero when the estimate exceeds the declared memory
budget.

The C++ target must use fixed-width types, `alignas(64)` public data layouts,
restricted pointer parameters, a fixed static arena for mutable solver state,
and `extern "C"` export symbols. The Rust target must use `#[repr(C,
align(64))]`, fixed arrays, `extern "C"` symbols, and no heap allocation in
generated code.

## 9. Return codes for generated solve functions

Generated `@solve` exports return `i32` status codes:

| Code | Meaning |
|---:|---|
| 0 | `SOLVED` |
| 1 | `UNSAT` |
| 2 | `BUDGET_EXCEEDED` |

The reference prototype also emits a `<solve>_solution` helper for acceptance
testing. That helper is a prototype convenience, not a stable v0.1 language
primitive.

## 10. Known v0.1 boundaries

- The generated solver is a simple backtracker. It is correct for small fixed
  domains but intentionally makes no claim about propagation, CDCL, or
  production-scale performance.
- `exact<W>` is narrowed to signed 64-bit arithmetic for `W <= 64`.
- Array indexes are not yet checked at runtime in generated code; safe input
  construction is required.
- There is no fast Copy-and-Patch/QBE tier in this prototype.
- C emission is not implemented in this repository snapshot, despite being a
  possible future target.
