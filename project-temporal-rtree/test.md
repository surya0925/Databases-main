
## 

\timing on

## creating table

DROP TABLE IF EXISTS employee_history;
CREATE TABLE employee_history (
emp_id int,
department text,
salary numeric(10,2),
valid_period temporal_interval
);


## adding synthetic data 


## 50 data with roughly 30% data with infinity
INSERT INTO employee_history
SELECT
    g,
    (ARRAY['Engineering','Sales','HR','Finance','Marketing'])[1 + (random()*4)::int],
    (50000 + random()*100000)::numeric(10,2),
    (
      to_char(start_ts, 'YYYY-MM-DD HH24:MI:SSOF') || ',' ||
      CASE
        WHEN random() < 0.05 THEN 'infinity'
        ELSE to_char(
               start_ts + ((30 + random()*1460)::int || ' days')::interval,
               'YYYY-MM-DD HH24:MI:SSOF'
             )
      END
    )::temporal_interval
FROM (
    SELECT
      g,
      '2010-01-01 00:00:00+00'::timestamptz
      + ((random()*3650)::int || ' days')::interval AS start_ts
    FROM generate_series(1, 50) g
) s;

## 5k data with roughly 30% data with infinity

INSERT INTO employee_history
SELECT
    g,
    (ARRAY['Engineering','Sales','HR','Finance','Marketing'])[1 + (random()*4)::int],
    (50000 + random()*100000)::numeric(10,2),
    (
      to_char(start_ts, 'YYYY-MM-DD HH24:MI:SSOF') || ',' ||
      CASE
        WHEN random() < 0.05 THEN 'infinity'
        ELSE to_char(
               start_ts + ((30 + random()*1460)::int || ' days')::interval,
               'YYYY-MM-DD HH24:MI:SSOF'
             )
      END
    )::temporal_interval
FROM (
    SELECT
      g,
      '2010-01-01 00:00:00+00'::timestamptz
      + ((random()*3650)::int || ' days')::interval AS start_ts
    FROM generate_series(1, 10000) g
) s;

## 50k data with roughly 30% data with infinity

INSERT INTO employee_history
SELECT
    g,
    (ARRAY['Engineering','Sales','HR','Finance','Marketing'])[1 + (random()*4)::int],
    (50000 + random()*100000)::numeric(10,2),
    (
      to_char(start_ts, 'YYYY-MM-DD HH24:MI:SSOF') || ',' ||
      CASE
        WHEN random() < 0.30 THEN 'infinity'
        ELSE to_char(
               start_ts + ((30 + random()*1460)::int || ' days')::interval,
               'YYYY-MM-DD HH24:MI:SSOF'
             )
      END
    )::temporal_interval
FROM (
    SELECT
      g,
      '2010-01-01 00:00:00+00'::timestamptz
      + ((random()*3650)::int || ' days')::interval AS start_ts
    FROM generate_series(1, 50000) g
) s;

### 500k data with roughly 30% data with infinity 

INSERT INTO employee_history
SELECT
    g,
    (ARRAY['Engineering','Sales','HR','Finance','Marketing'])[1 + (random()*4)::int],
    (50000 + random()*100000)::numeric(10,2),
    (
      to_char(start_ts, 'YYYY-MM-DD HH24:MI:SSOF') || ',' ||
      CASE
        WHEN random() < 0.0001 THEN 'infinity'
        ELSE to_char(
               start_ts + ((30 + random()*1460)::int || ' days')::interval,
               'YYYY-MM-DD HH24:MI:SSOF'
             )
      END
    )::temporal_interval
FROM (
    SELECT
      g,
      '2010-01-01 00:00:00+00'::timestamptz
      + ((random()*3650)::int || ' days')::interval AS start_ts
    FROM generate_series(1, 1000000) g
) s;

## drop the index if already exists 

DROP INDEX IF EXISTS emp_temporal_idx;

## queries with 


## overlap 
SELECT count(*)
FROM employee_history
WHERE valid_period && '(2018-01-01 00:00:00+00,2018-12-31 00:00:00+00)'::temporal_interval;

SELECT * 
FROM employee_history
WHERE valid_period && '(2018-01-01 00:00:00+00,2018-12-31 00:00:00+00)'::temporal_interval limit 10;

### for timings 
EXPLAIN (ANALYZE, BUFFERS)
SELECT count(*)
FROM employee_history
WHERE valid_period && '(2018-01-01 00:00:00+00,2018-01-01 00:00:00+00)'::temporal_interval;

## contains

SELECT count(*)
FROM employee_history
WHERE valid_period @> '(2020-06-15 00:00:00+00,2020-06-15 00:00:00.000001+00)'::temporal_interval;

SELECT *
FROM employee_history
WHERE valid_period @> '(2020-06-15 00:00:00+00,2020-06-15 00:00:00.000001+00)'::temporal_interval limit 10;

### for timings 
EXPLAIN (ANALYZE, BUFFERS)
SELECT count(*)
FROM employee_history
WHERE valid_period @> '(2020-06-15 00:00:00+00,2020-06-15 00:00:00.000001+00)'::temporal_interval;

## contained by


SELECT count(*)
FROM employee_history
WHERE valid_period <@ '(2015-01-01 00:00:00+00,2022-01-01 00:00:00+00)'::temporal_interval;

SELECT *
FROM employee_history
WHERE valid_period <@ '(2015-01-01 00:00:00+00,2022-01-01 00:00:00+00)'::temporal_interval limit 10;

### for timings 
EXPLAIN (ANALYZE, BUFFERS)
SELECT count(*)
FROM employee_history
WHERE valid_period <@ '(2015-01-01 00:00:00+00,2022-01-01 00:00:00+00)'::temporal_interval;


## for testing index force seq scan to OFF
SET enable_seqscan = off;

## create index

CREATE INDEX emp_temporal_idx
ON employee_history
USING temporal_rtree (valid_period temporal_interval_ops);

## repeate above example to show time is reduced 

SET enable_seqscan = on;


