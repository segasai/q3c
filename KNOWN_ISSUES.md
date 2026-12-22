# Known issues / TODO

Open items from a code review done on 2026-08-04. Line numbers refer to commit
`75b93a8` (the remaining items all live in `q3c.c`/`gen_data.c`, which the
fixes below did not touch). Every claim was reproduced either with a
standalone harness (`q3cube.c` + `q3c_poly.c` + `dump.c` compiled with
`-DQ3C_STANDALONE`, exact-size output buffers, ASan/UBSan) or in a throwaway
PostgreSQL cluster with the extension loaded from a locally built `q3c.so`.

Already fixed, for context:

* `b9dd9c7` — out-of-bounds write in `q3c_output_stack()`. The bounds checks
  from that commit are kept, but the `*_query_run()`/depth-retry machinery it
  introduced was later removed again (see below): measurement showed the
  overflows that triggered the retry were themselves caused by the
  multi-face bugs, and with those fixed 400k random+adversarial regions never
  come closer than 96 of the 100 available range slots. If the ranges ever do
  not fit, the query functions now return an error which the SQL layer
  reports ("This is a bug in q3c, please report it") instead of retrying at a
  coarser depth.
* `75b93a8` — `q3c_ellipse_query()` silently dropped every row on a cube face
  where the projected curve was a hyperbola; guarded by the discriminant test
  in `q3c_fast_get_ellipse_xy_minmax_and_poly_coefs()`.
* `1e96715` — three related bugs
  that lost rows from large (>25 degree) cone and ellipse searches spread
  over several cube faces, in both the join path (`q3c_get_nearby()`) and the
  query path (`q3c_radial_query()`/`q3c_ellipse_query()`):
  1. the `Q3C_MINDISCR` guards in `q3c_fast_get_{equatorial,polar}_ellipse_xy_minmax()`
     wrote an inverted single-point box instead of the whole face, so a face
     with a degenerate (hyperbolic) projection got a single-pixel range and
     its rows never came out of `q3c_ellipse_join()`;
  2. `q3c_get_nearby()` never clamped the main-face box, so a box wider than
     the face produced a negative shift count (UB; empty ipix range on
     x86-64, division by zero on ISAs where over-wide shifts yield 0) and the
     main face contributed nothing;
  3. `q3c_multi_face_check()` chose the neighbouring faces by a fixed side
     order. A region of <= 35 degrees radius touches at most 3 faces, but the
     gnomonic projection of a large region can spill beyond three sides of
     the main face; the fixed order then sometimes probed a face the region
     does not touch and dropped one it does (e.g. a 34-degree cone at
     `ra=175.15 dec=-46.86` covers faces 5, 3, 2 but got faces 3 and 4).
     `q3c_multi_face_check()` now reports the neighbour behind every
     overflowing side and the callers drop the untouched ones with
     `q3c_facebox_disjoint()`; boxes are clamped with `q3c_clip_facebox()`.

  Measured with the standalone harness (sample points inside each region,
  check each point's ipix against the returned ranges): before the fix
  239/1000 random regions with 25-35 degree radii missed some of their own
  points (up to ~50% of the rows for some `q3c_ellipse_query()` cases);
  after it 0/1000, and 0/500 in a separate `q3c_ellipse_query()` sweep.
  Regression-tested in `sql/large_query.sql`.
* `ae92b94` — the static cache of `pgq3c_ellipse_query_it()` was keyed only on
  the centre and the major axis, so two ellipse searches in one backend that
  differed only in axis ratio or position angle reused the first one's ipix
  ranges and dropped rows (measured: up to ~60% of the rows of the second
  search). `axis_ratio` and `PA` are now part of the cache key, as they
  already were in `pgq3c_ellipse_nearby_it()`. Regression-tested at the tail
  of `sql/ellipse.sql`.

---

## 1. Non-finite and out-of-domain arguments are not rejected

The SQL-facing functions validate `iteration`, `full_flag` and `|dec| > 90`,
but not finiteness — and a NaN passes the `|dec| > 90` test. `isfinite()`
checks exist only at `q3c.c:230`, `:268`, `:523`, `:615`, `:703`. Gaps:

* `pgq3c_radial_query_it()` — no check on `ra`, `dec` or `radius`.
* `pgq3c_ellipse_query_it()` — no check on any argument.
* `pgq3c_nearby_it()` — checks `ra`/`dec`, not `radius`.
* `axis_ratio` is never range-checked, so `axis_ratio > 1` makes
  `e = sqrt(1 - ar*ar)` a NaN (`q3c.c:842` in `pgq3c_ellipse_query_it`, `:732` in
  `pgq3c_ellipse_nearby_it`, `:1270` in `pgq3c_in_ellipse`).
* polygon vertices are not checked either (`convert_pgarray2poly()`,
  `convert_pgpoly2poly()`).

The NaN reaches the float→int64 casts, which yield `INT64_MIN`, and then
`1 <<` expressions with garbage shift counts. Confirmed under UBSan:

```
SELECT q3c_radial_query(0,0,0,0,'NaN');       -> shift exponent is negative
SELECT q3c_ellipse_query(0,0,0,0,1,2,0);      -> shift exponent is negative  (axis_ratio=2)
q3c_get_nearby() with a NaN radius            -> shift exponent is negative,
                                                 signed integer overflow
```

(Both statements above are constant-folded by the planner, so they reach the
code with no table involved; today they return `f` on x86-64 rather than
failing.) Note: the box clamping added by the multi-face fix turns a NaN box
into a whole-face box, which papers over some of these paths, but garbage-in
should be rejected at the SQL boundary rather than silently searched.

On x86-64 the shift count is masked, so the result is garbage ranges rather
than a crash. On an ISA where an over-wide shift yields 0 (e.g. aarch64) the
subsequent `nside / n0` is an integer division by zero — SIGFPE in the
backend, which makes the postmaster recycle every other session.

Fix direction: `isfinite()` checks plus `0 < axis_ratio <= 1` at the SQL
boundary, rejecting with `elog(ERROR)` in the style of
`q3c_check_iteration()`.

## 2. `pgq3c_sel()` / `pgq3c_seljoin()` cast to `Const` without checking

`q3c.c:131` and `:175`:

```c
other = estimate_expression_value(root, vardata.var);
radDatum = ((Const *) other)->constvalue;
```

`estimate_expression_value()` returns a `Const` only if the expression folds
to one. Any user can write the `==<<>>==` operator with a non-constant left
operand, in which case `other` is e.g. a `Var` and its bytes are
reinterpreted as a `Datum`/`bool` — type confusion producing a garbage
selectivity (not an out-of-bounds read, `Var` is the larger node). The
existing comment in the function already flags this ("this needs more
protections against crazy inputs").

Also `ReleaseVariableStats(vardata)` is never called, so a stats syscache
entry is leaked on every planner call.

Fix: `if (!IsA(other, Const)) { /* return a default selectivity */ }` and
release the stats.

## 3. Polygon array handling

* `q3c.c:980` — `if ((in_ra[i] != ra_cur) || ...)` compares against
  `in_ra[i]`/`in_dec[i]` before they have been written; on the first call those
  are fresh `MemoryContextAlloc()` bytes. Reading them is undefined behaviour.
  Combined with the static `good_cache` in `pgq3c_poly_query_it()`, a spurious
  "identical" verdict would return uninitialised palloc'd memory to the client
  as bigints. The probability is negligible (it needs a bit-exact match on 2n
  doubles), but the read itself should go: initialise the buffer, or gate the
  comparison on `ready`/`iteration` the way `pgq3c_in_poly()` does.
* `q3c.c:939` — the array element type is hard-coded to `FLOAT8OID` instead of
  being read from the array header; safe only because of the SQL signature.
* `q3c.c:938` — `ARR_NDIM` is not checked, so a 2-D `double precision[]` is
  silently flattened (a 2×3 array is accepted as 3 vertices).

## 4. Minor

* `q3c_get_version()` uses `strncpy()` without guaranteeing NUL termination,
  and the size in `pgq3c_get_version()` is held in a `char` (`q3c.c:200`) —
  raising it above 127 silently makes it negative. Not attacker-reachable
  today (the version string is a build-time constant).
* Each of `q3c_radial_query()`, `q3c_poly_query()`, `q3c_ellipse_query()`
  declares two `Q3C_STACK_SIZE` square stacks — about 530 KB of stack per
  call, against PostgreSQL's 2 MB default `max_stack_depth`. Not a bug, but
  there is little headroom; `palloc` would be safer. Deferred: `q3cube.c`
  must stay PostgreSQL-agnostic (`Q3C_STANDALONE`), so this needs the buffers
  allocated by the callers in `q3c.c` and threaded through the signatures.
* The parameter names of `q3c_in_ellipse()` suggest `(point, centre, ...)`
  while the implementation and the SQL wrapper use `(centre, point, ...)`;
  purely a naming confusion, but it has already cost one debugging session.
* `gen_data.c` (test tool only): `epoch` is used uninitialised at `:126` when
  `--withpm` is given without `--epoch=`/`--randomepoch`, and a negative or
  zero `npoints` (`:73`) makes the `while (npointsleft)` loop run away.

---

Note: this file describes ways to make the extension return wrong results or,
on some platforms, crash a backend. Consider keeping it out of published tags
until the items are addressed.
