# DNA Language Design Constitution

## Article I — The 32-Primitive Ceiling (constitutional red line, never to be crossed)

The core primitive count of the DNA language is permanently capped at **32**, with **28–32** as the terminal sweet spot. This cap is a constitutional red line: it may never be raised, in any version, for any reason. Feature pressure is resolved by composition, tooling, or libraries — never by new primitives.

Three hard engineering reasons:

1. **Exactly the C89 keyword count (32)** — instant recognition of the discipline: as minimal as classic C, but with zero undefined behavior, compile-time OOM prevention, and AI-generation-native design.
2. **The full language spec fits in < 1,500 tokens** — small enough for 3B–35B local models and cloud LLMs alike to hold in a single system prompt without confusion. Beyond ~45–50 primitives, models start dropping rules and inventing syntax.
3. **Zero drag on the GBNF constrained-decoding state machine** — at ≤32 highly orthogonal primitives, per-token mask overhead stays microsecond-scale with no measurable generation slowdown.

## Article II — Primitive budget allocation

- **v0.1 ships exactly the current 23 primitives, unchanged.** Do not touch them for v0.1 release.
- The remaining **6–9 golden slots** are reserved for genuinely high-frequency low-level necessities in v0.2/v0.3, candidates in priority order:
  1. **Bounded slice views (`view` / `@slice`)** — protocol parsing, binary frames, text scanning without raw-index off-by-one errors.
  2. **Fixed-width vector batching (`simd` / `@vec`)** — `i32x8` / `u8x16` mapping directly to AVX2/NEON; 8x-speed kernels without handwritten intrinsics.
  3. **Single-instruction bit ops (`popcnt` / `clz` / `ctz`)** — bitmaps, graph algorithms, compression, crypto; direct single-CPU-instruction mapping.
  4. **Deterministic fixed-point (`@fixed`)** — industrial control, DSP, financial rates: decimal arithmetic with 100% cross-platform determinism, MCU-compatible.
  5. **Inline deterministic self-test (`@test` / `@expect`)** — deterministic cases beside each function, executed by `dnac check`; writing and verifying welded together.
  6. **Zero-cost error-code returns (`result` / `@err`)** — lightweight integer status codes instead of heavy exception unwinding; no swallowed boundary errors.

## Article III — Consequences

- Requests for classes, inheritance, coroutines, GC, macros, or syntactic sugar are out of scope **by constitution**, not by taste. This document is the permanent answer to such proposals.
- The spec surface tokens `@module`, `@budget`, `@export` are stable external-analyzer format (see spec §stable-format contract); incompatible surface changes require a spec version bump.
