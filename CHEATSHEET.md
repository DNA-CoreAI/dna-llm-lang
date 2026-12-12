@module NAME;
@budget(mem = INT KB|MB, steps = INT);
@data Name { field: type; }
@exact name(params?) -> scalar { let/assert/return }
@solve name(params?) { var/domain/constraints }
@export c_abi name(params?) -> scalar;
bool
u8
i32
i64
u64
exact<W>
vec<T, N>
grid<T, R, C>
var x: type domain LO..HI;
domain LO..HI
alldiff(arrayref)
atmost(n, arrayref, value)
sum(arrayref)
implies(bool, bool)
for i in LO..HI { ... }
let x: scalar = expr;
assert expr;

@dna 0.1;
@module canonical;
@budget(mem = 1MB, steps = 4096);
@data Input {
  clues: grid<u8, 2, 2>;
}
@solve solveit(inp: Input) {
  var cell: grid<u8, 2, 2> domain 0..3;
  alldiff(cell);
  atmost(1, cell, 0);
  sum(cell) == 4;
  for r in 0..2 {
    implies(inp.clues[r, 0] == 0, cell[r, 0] == inp.clues[r, 0]);
  }
}
@export c_abi solveit(inp: Input) -> i32;
