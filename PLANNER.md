# Q3C 3.0 planner integration

This note describes how Q3C 3.0 presents its queries to the PostgreSQL
planner, why that changed from 2.x, and what it means for users.  The SQL
interface is unchanged: the same functions with the same signatures, and the
same btree index on `q3c_ang2ipix(ra, dec)`.

## Why it changed

In 2.x `q3c_join`, `q3c_radial_query`, `q3c_ellipse_query`, `q3c_poly_query`,
`q3c_ellipse_join` and `q3c_join_pm` were SQL functions. The planner inlined
each call into an OR of up to 100 btree range clauses on the ipix value, an
exact distance filter, and (for joins) a dummy operator `==<<>>==` that
carried the only selectivity Q3C controlled. Measured on a 4M-row table with a
dense band plus a sparse halo, this design had these effects:

* **Every piece got a separate estimate, and the estimates were multiplied.**
  Join estimates were about 1/8 of the uniform-sky value, plus the density
  error on top: 30x too low on average and 100x too low in dense regions.
  Cone estimates were about 3x too low.
* **Parameterised index probes were costed with default inequality
  selectivities.** Each inner probe of a cross-match was costed as returning
  1/9 of the table per range, so a join that runs in 0.1 s had a cost of
  1.7e11. Any selective filter on the catalogue then made a brute-force nested
  loop over the materialised target list look cheaper. Measured: more than
  60 s, or 9-10 s, instead of 0.1 s. This is the "plan changes when I add a
  clause" problem.
* **The OR of ranges could only be reached through a BitmapOr.** Bitmap heap
  scans ignore physical correlation, so on tables CLUSTERed on the q3c index,
  q3c paths were overcosted, and other indexes were ANDed in even when that
  was 15-20x slower.
* **Up to 84 of the 100 OR arms were empty ranges `(>=1 AND <-1)`**, and each
  was still probed and costed.
* **Generic plans were bad.** A prepared cone was estimated at 525k rows (8.9k
  actual). A join with a parameter radius was estimated at 1 row.
* **Anything that blocked SQL inlining fell back silently.** A STABLE function
  or scalar subquery as an argument gave a sequential scan that ran the SQL
  body for every row: more than 60 s instead of 0.1 ms.
* **Only the second coordinate pair of `q3c_join` could use an index.**
* **`q3c_join_pm` estimated selectivity from `max_epoch_delta` instead of the
  radius.**

## Design

### 1. Predicates are C functions

Each top-level predicate is a C function (`q3c_planner.c`) that evaluates
exactly the condition of the 2.x SQL body:

    q3c_ang2ipix(data point) IN ranges(region)  AND  exact geometric test

The input handling matches the old `*_it` functions (non-finite centres give
no ranges; the same errors for |dec| > 90, bad polygons, NULL proper-motion
join inputs, and so on). The exact test runs first. The ranges are computed
once per distinct region and cached in `fn_extra`. No inlining is involved,
so the worst case is a cheap C filter.

### 2. One selectivity per predicate: `q3c_support`

Every predicate carries `SUPPORT q3c_support`. For `SupportRequestSelectivity`
it returns a single number for the whole predicate:

* **Region known at plan time** (constants, or bound parameters in custom
  plans). The region's ipix ranges are integrated against the histogram of the
  q3c index column. Full pixels count fully; the rest of the region area is
  filled at the mean density of the partial pixels, with a correction for the
  cube projection's area distortion.
* **Region attached to another relation's rows** (joins, parameterised probes,
  LATERAL). The density cross-correlation of the two point sets is used:
  `sel = sum_cells f1(c) f2(c) * area / A(c)` over a coarse cell grid (cells at
  least ~10x the radius), with `f` taken from each side's ipix histogram.
  When a side is restricted by a q3c region with constants (for example,
  targets inside a field), its distribution is conditioned on that region.
* **Region unknown at plan time** (generic plans). A uniform sky is assumed,
  with `q3c.default_radius` or `q3c.default_join_radius` used if the size is
  unknown too.
* For semi- and anti-joins (`EXISTS`), it returns the fraction of outer rows
  with at least one match.

Estimates use the statistics of the q3c index column. The default 100-bucket
histogram is coarse for the whole sky, because Morton ordering scatters dense
structures across many ipix intervals. For non-uniform catalogues, raise it:

    ALTER INDEX mytable_q3c_idx ALTER COLUMN 1 SET STATISTICS 1000;
    ANALYZE mytable;

### 3. Access path: "Q3C Range Scan"

A `set_rel_pathlist_hook` adds a custom path for every q3c predicate that can
be driven by a btree index on `q3c_ang2ipix(ra, dec)` of the same columns.
Implicit `real -> double precision` casts are looked through, so both index
variants work.

* **Plain paths** are added for restriction clauses: cones, ellipses and
  polygons, `q3c_join` with constant centres, and ORs of these on the same
  coordinates (one scan over the merged ranges).
* **Parameterised paths** are added for join clauses, so the scan can be the
  inner side of a nested loop. A circle is symmetric, so `q3c_join` gets a
  path on whichever side has an index. The planner can then loop over a
  filtered catalogue and probe the target list's index. Proper-motion and
  ellipse joins are one-sided, as before (index on the second pair).
* **Execution.** Ranges are computed when the scan starts or restarts, from
  constants, parameters or outer-row values. Empty ranges are dropped and
  overlapping or adjacent ranges are merged. Then the btree is scanned once per
  range (`index_rescan` with `>= lo AND <= hi` keys). Rows come back in
  index order through a normal index scan, not a bitmap. The predicate stays
  in the scan's filter as the exact recheck.
* **Costing.** For each range the cost includes a btree descent and a leaf
  page, as `btcostestimate` charges. Heap I/O is interpolated between the
  uncorrelated and the fully clustered case using the index's correlation
  statistic, as `cost_index` does for plain index scans. Inner probes use the
  usual loop-count caching adjustment. The number of ranges is exact for
  constant regions and defaults to about 2 for join probes and 30 for cones.

EXPLAIN shows the node:

    Custom Scan (Q3C Range Scan) on big b
      Filter: q3c_join(s.ra, s."dec", ra, "dec", '0.0027'::double precision)
      Q3C Index: big_q3c
      Q3C Region: circle (join)
      Q3C Ranges per Scan: 2.1        (with ANALYZE)

### GUCs

| GUC | default | meaning |
|---|---|---|
| `q3c.enable_rangescan` | on | offer the Q3C Range Scan path (debugging aid; when off, q3c predicates are evaluated as filters) |
| `q3c.default_radius` | 0.1 | region radius (deg) assumed in estimates when it is not known at plan time |
| `q3c.default_join_radius` | 1/3600 | join radius (deg) assumed in estimates when it is not known at plan time |

## Compatibility

* **Results** are identical to 2.x:
  * the full regression suite passes, including the upgrade chain
    1.6.0 -> ... -> 2.0.6 -> 3.0.0 and the relocated-schema install;
  * 1,013 of 1,023 randomised old-vs-new comparisons of exact row-id sets and
    predicate values are identical. They cover cones at poles and across the
    RA wrap with radii up to 20 deg; ellipses; polygons (array and `polygon`);
    ORs of cones; forward, reversed and real-typed joins; ellipse joins;
    proper-motion joins with and without NULL motions; EXISTS; LEFT JOIN;
    LATERAL nearest neighbour; and about 760 edge-case predicate calls. Each
    query was run both through the range scan and with it disabled.
* **Intended differences**
  * Errors raised for bad polygons no longer carry a
    `CONTEXT: SQL function ... during inlining` line (`expected/errors.expected`
    updated).
  * If an argument is NULL and the radius is `Infinity`, 2.x evaluated
    `SIN(RADIANS('Infinity'))` and raised "input is out of range". With
    non-NULL arguments it returned false. 3.0 returns NULL/false consistently.
    This is the source of the 10 mismatches above.
  * The predicates are declared PARALLEL SAFE explicitly.
* **Upgrade.** `ALTER EXTENSION q3c UPDATE TO '3.0.0'` replaces the predicate
  definitions in place and keeps the parameter names already installed. Views
  and functions that call the predicates keep working. The 2.x helpers
  (`q3c_nearby_it`, `q3c_radial_query_it`, ..., `==<<>>==`) are kept for SQL
  that calls them directly.
* **PostgreSQL versions.** The code uses planner support functions and
  custom-scan APIs available from PostgreSQL 13, plus
  `CUSTOMPATH_SUPPORT_PROJECTION` and `MarkGUCPrefixReserved` from 15 (guarded),
  and the PostgreSQL 18 `index_beginscan` signature (guarded). It has been
  built and tested on PostgreSQL 16 only.

## Measured effect (same data and settings for both versions)

Each pair of times is 2.0.6 -> 3.0.0. "Est/act" is the top-level row estimate
against actual rows.

| query | 2.0.6 | 3.0.0 |
|---|---|---|
| cone 2 deg + `mag<13` | BitmapAnd with mag index, 27 ms | range scan, 1.7 ms |
| cone 0.5 deg + `mag<12.2` | BitmapAnd, 20 ms | range scan, 0.2 ms |
| cross-match 20k x 4M at 10" (warm) | 102 ms | 76 ms |
| ... `+ b.mag<12.5` | brute force, > 60 s | 78 ms |
| ... `+ b.mag<12.1` | brute force, > 60 s | 93 ms (warm) |
| ... `+ b.mag<12.01` | brute force, 9.2 s | 11 ms |
| ... 100 targets `+ b.mag<12.3` | brute force, 2.3 s | 1.3 ms |
| `q3c_join` arguments reversed | 9.9 s | 86 ms |
| proper-motion join `+ b.mag<12.5` | > 60 s | 80 ms |
| generic plan, join radius `$1` `+ mag<12.5` | > 60 s | 71 ms |
| radius from STABLE function / scalar subquery | seq scan, > 60 s | 0.1 ms |
| LATERAL nearest neighbour (warm) | 133 ms | 108 ms |
| OR of two cones | 8.3 ms | 1.6 ms |
| join row estimate, whole sky 10" (est/act) | 6 / 198 | 168 / 198 |
| join row estimate, targets in a disc field (est/act) | 1 / 256 | 200 / 256 |
| cone row estimate, 5 deg in disc (est/act) | 25,381 / 55,648 | 53,397 / 55,648 |
| proper-motion join estimate, 10", delta = 30 yr (198 actual) | 686M (wrong argument) | 168 |
| total cost of the 0.1 s cross-match | 1.7e11 | 1.2e5 |

Both databases had the index statistics target at 10,000 for the estimates.

## Known limitations and possible next steps

* **No BitmapAnd.** The range scan cannot be combined with other indexes in a
  BitmapAnd. With correct costs on both sides the planner picks between "q3c
  scan + filter" and "other index + q3c filter". A bitmap-producing variant
  would be possible.
* **Large cones are not parallel-aware.** The node is parallel safe (it can be
  the inner side of a parallel cross-match) but does not split one large cone
  across workers. Distributing the ranges across workers would be
  straightforward.
* **No partitionwise-join reparameterisation.** It is not implemented, so
  partitionwise joins do not use the node. Ordinary parameterised Append over
  partitions does.
* **Correlated non-q3c filters are invisible.** A filter on the outer side
  that correlates with sky position (e.g. `abs(dec) < 5`) is not reflected in
  join estimates. No PostgreSQL estimator can see that. q3c region filters
  are handled.
* **Full pixels are rechecked.** Rows from full pixels still go through the
  exact test. Skipping it is safe in principle, but not done, to keep results
  bit-identical at pixel corners.
* **Costs follow PostgreSQL's page-cost conventions.** On small, fully cached
  tables with `random_page_cost = 4`, PostgreSQL can still prefer one near-full
  scan of a filtered catalogue over many index probes, as for any index.
