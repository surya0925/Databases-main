# temporal_rtree — Custom PostgreSQL Index for Temporal Intervals

Course project (group: 23b0983, 23b0925, 23b0992, 23b1020) implementing `temporal_rtree`, a custom PostgreSQL index access method for `temporal_interval` values, built to speed up overlap/contains/contained-by queries over time ranges — e.g. "which employee records were valid during this period" — including intervals that are still open-ended (`infinity`).

## Design

- A custom `temporal_interval` type (`temporal_interval_in`/`_out`) with operators `&&` (overlap), `@>` (contains), `<@` (contained by), `=`.
- A custom index access method (`temporal_rtree_handler`) implementing the AM lifecycle: build, insert, scan, vacuum, and cost estimation (`temporal_rtree_build.c`, `temporal_rtree_insert.c`, `temporal_rtree_scan.c`, `temporal_rtree_vacuum.c`, `temporal_rtree_cost.c`).
- Finite intervals are indexed R-tree-style by bounding box; open-ended (`infinity`-terminated) intervals are kept in a separate structure so they don't distort the R-tree's bounding boxes (see `temporal_rtree.h` for the on-disk page layout).

> Note: `temporal_rtree.control` and `temporal_rtree_testing_guide.html` describe a later, simplified iteration that indexes via PostgreSQL's built-in GiST (`tstzrange`) and B-tree instead of a hand-rolled R-tree — while the `Makefile`/`.c` files here still build the full custom access method described above. The two describe different points in the project's iteration; check both before treating one as authoritative for grading/demo purposes.

## Build & install

```bash
make clean
make
sudo make install
```

```sql
DROP EXTENSION IF EXISTS temporal_rtree CASCADE;
CREATE EXTENSION temporal_rtree;
```

## Testing / benchmarking

`test.md` has the full benchmark script: create an `employee_history` table with a `temporal_interval` column, load synthetic data at increasing scale (50 / 5k / 50k / 500k rows, with a tunable fraction of open-ended `infinity` intervals), and compare `EXPLAIN (ANALYZE, BUFFERS)` for overlap/contains/contained-by queries before and after `CREATE INDEX ... USING temporal_rtree`.

See [`report.pdf`](./report.pdf) for the full write-up (motivation, implementation details, experimental setup on PostgreSQL 16) and [`temporal_rtree_testing_guide.html`](./temporal_rtree_testing_guide.html) for a step-by-step walkthrough.
