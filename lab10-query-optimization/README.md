# Lab 10 — Query Optimization & EXPLAIN ANALYZE

A written report (see [`lab10-report.pdf`](./lab10-report.pdf)) analyzing PostgreSQL query plans with `EXPLAIN ANALYZE`, in two parts.

**Part 1 — an IPL cricket scoreboard system.** Diagnoses 10–15s scoreboard delays: a recursive-CTE bulk insert of 10,000 `ipl_deliveries` rows only takes ~21.5ms (ruling out data generation as the cause), but a lookup by `ball_id` runs as a full **sequential scan** (1.256ms) with no index. Creating `idx_ball_id` switches the plan to an **index scan** and drops execution time to 0.079ms — though it also makes each subsequent insert slower (40.9ms) since the index must be maintained on write, illustrating the classic read/write trade-off of adding an index.

**Part 2 — the university schema** (`takes`, `teaches`, `student`). Compares scan strategies chosen by the planner: a sequential scan on `teaches` (small table, no index, matches many rows — sequential is cheapest), a **bitmap index scan + bitmap heap scan** on `takes` when filtering by an indexed `id` plus a non-indexed `grade` (index narrows the candidate rows, filter applied afterward), and a **nested loop join** between `student` (outer) and `takes` (inner, index on `takes(id)`) for per-student lookups.

Read the full report for the query plans, timings, and reasoning behind each planner choice.
