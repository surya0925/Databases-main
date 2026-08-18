-- temporal_rtree--1.0.sql
--
-- Temporal indexing extension.
--
-- The extension exposes a custom temporal_interval type and temporal_rtree
-- access method.  It also provides helper functions that create PostgreSQL's
-- existing index implementations:
--
--   finite intervals:
--       tstzrange + GiST
--
--   current/open-ended intervals:
--       partial B-tree expression index on lower(valid_period)
--
-- In PostgreSQL, GiST is the standard framework used for R-tree-like range
-- indexing.  For temporal data this is simpler, safer, and more maintainable
-- than implementing a complete access method in C.
--
-- Recommended table shape:
--
--   CREATE TABLE employee_history (
--       emp_id       int,
--       name         text,
--       department   text,
--       salary       numeric,
--       valid_period tstzrange
--   );
--
-- Recommended interval convention:
--
--   Use half-open ranges: [start_time, end_time)
--
-- Current rows are represented with an unbounded upper range:
--
--   tstzrange('2024-01-01', NULL, '[)')

-- ================================================================
-- Custom temporal_interval type and temporal_rtree access method
-- ================================================================

CREATE TYPE temporal_interval;

CREATE FUNCTION temporal_interval_in(cstring)
RETURNS temporal_interval
AS '$libdir/temporal_rtree', 'temporal_interval_in'
LANGUAGE C
IMMUTABLE
STRICT;

CREATE FUNCTION temporal_interval_out(temporal_interval)
RETURNS cstring
AS '$libdir/temporal_rtree', 'temporal_interval_out'
LANGUAGE C
IMMUTABLE
STRICT;

CREATE TYPE temporal_interval (
    INPUT = temporal_interval_in,
    OUTPUT = temporal_interval_out,
    INTERNALLENGTH = 16,
    ALIGNMENT = double,
    STORAGE = plain
);

CREATE FUNCTION temporal_op_overlaps(temporal_interval, temporal_interval)
RETURNS boolean
AS '$libdir/temporal_rtree', 'temporal_op_overlaps'
LANGUAGE C
IMMUTABLE
STRICT;

CREATE FUNCTION temporal_op_contains(temporal_interval, temporal_interval)
RETURNS boolean
AS '$libdir/temporal_rtree', 'temporal_op_contains'
LANGUAGE C
IMMUTABLE
STRICT;

CREATE FUNCTION temporal_op_contained_by(temporal_interval, temporal_interval)
RETURNS boolean
AS '$libdir/temporal_rtree', 'temporal_op_contained_by'
LANGUAGE C
IMMUTABLE
STRICT;

CREATE FUNCTION temporal_op_equal(temporal_interval, temporal_interval)
RETURNS boolean
AS '$libdir/temporal_rtree', 'temporal_op_equal'
LANGUAGE C
IMMUTABLE
STRICT;

CREATE OPERATOR && (
    LEFTARG = temporal_interval,
    RIGHTARG = temporal_interval,
    PROCEDURE = temporal_op_overlaps,
    COMMUTATOR = &&
);

CREATE OPERATOR @> (
    LEFTARG = temporal_interval,
    RIGHTARG = temporal_interval,
    PROCEDURE = temporal_op_contains,
    COMMUTATOR = <@
);

CREATE OPERATOR <@ (
    LEFTARG = temporal_interval,
    RIGHTARG = temporal_interval,
    PROCEDURE = temporal_op_contained_by,
    COMMUTATOR = @>
);

CREATE OPERATOR = (
    LEFTARG = temporal_interval,
    RIGHTARG = temporal_interval,
    PROCEDURE = temporal_op_equal,
    COMMUTATOR = =
);

CREATE FUNCTION temporal_rtree_handler(internal)
RETURNS index_am_handler
AS '$libdir/temporal_rtree', 'temporal_rtree_handler'
LANGUAGE C;

CREATE ACCESS METHOD temporal_rtree
TYPE INDEX
HANDLER temporal_rtree_handler;

CREATE OPERATOR CLASS temporal_interval_ops
DEFAULT FOR TYPE temporal_interval USING temporal_rtree AS
    OPERATOR 1 && (temporal_interval, temporal_interval),
    OPERATOR 2 @> (temporal_interval, temporal_interval),
    OPERATOR 3 <@ (temporal_interval, temporal_interval),
    OPERATOR 4 =  (temporal_interval, temporal_interval);

-- Build a normalized temporal range from start/end timestamps.
-- Passing NULL as end_time creates an open-ended/current tuple.
CREATE OR REPLACE FUNCTION temporal_period(
    start_time timestamptz,
    end_time   timestamptz DEFAULT NULL
)
RETURNS tstzrange
LANGUAGE sql
IMMUTABLE
AS $$
    SELECT tstzrange(start_time, end_time, '[)')
$$;

-- Convenience predicate for point-in-time validity.
--
-- This is written in the same logical shape as the two-index layout:
--
--   finite rows:
--       NOT upper_inf(period) AND period @> t
--
--   current rows:
--       upper_inf(period) AND lower(period) <= t
--
-- Because this is a simple SQL-language immutable function, PostgreSQL can
-- inline it in many plans.  When inlined, the planner can see the partial-index
-- predicates and use the GiST and B-tree indexes created by
-- temporal_create_indexes().
CREATE OR REPLACE FUNCTION temporal_valid_at(
    period tstzrange,
    t      timestamptz
)
RETURNS boolean
LANGUAGE sql
IMMUTABLE
STRICT
AS $$
    SELECT (
        NOT upper_inf(period)
        AND period @> t
    ) OR (
        upper_inf(period)
        AND lower(period) <= t
    )
$$;

-- Convenience predicate for range overlap.
CREATE OR REPLACE FUNCTION temporal_overlaps(
    period      tstzrange,
    query_start timestamptz,
    query_end   timestamptz
)
RETURNS boolean
LANGUAGE sql
IMMUTABLE
STRICT
AS $$
    SELECT period && tstzrange(query_start, query_end, '[)')
$$;

-- Create the two-index temporal layout on a tstzrange column:
--
--   1. A partial GiST index for finite intervals.
--   2. A partial B-tree expression index for current/open-ended intervals.
--
-- Example:
--
--   SELECT temporal_create_indexes(
--       'employee_history'::regclass,
--       'valid_period'
--   );
--
-- The generated indexes are equivalent to:
--
--   CREATE INDEX ... USING gist (valid_period)
--   WHERE NOT upper_inf(valid_period);
--
--   CREATE INDEX ... USING btree (lower(valid_period))
--   WHERE upper_inf(valid_period);
CREATE OR REPLACE FUNCTION temporal_create_indexes(
    table_name    regclass,
    period_column name,
    index_prefix  text DEFAULT NULL
)
RETURNS void
LANGUAGE plpgsql
AS $$
DECLARE
    schema_name   text;
    relation_name text;
    prefix        text;
    finite_index  text;
    current_index text;
BEGIN
    SELECT n.nspname, c.relname
    INTO schema_name, relation_name
    FROM pg_class c
    JOIN pg_namespace n ON n.oid = c.relnamespace
    WHERE c.oid = table_name;

    IF schema_name IS NULL OR relation_name IS NULL THEN
        RAISE EXCEPTION 'relation % does not exist', table_name;
    END IF;

    IF NOT EXISTS (
        SELECT 1
        FROM pg_attribute
        WHERE attrelid = table_name
          AND attname = period_column
          AND NOT attisdropped
    ) THEN
        RAISE EXCEPTION 'column %.% does not exist', table_name, period_column;
    END IF;

    prefix := COALESCE(index_prefix, relation_name || '_' || period_column);
    finite_index := left(prefix || '_finite_gist_idx', 63);
    current_index := left(prefix || '_current_btree_idx', 63);

    EXECUTE format(
        'CREATE INDEX IF NOT EXISTS %I ON %s USING gist (%I) WHERE NOT upper_inf(%I)',
        finite_index,
        table_name,
        period_column,
        period_column
    );

    EXECUTE format(
        'CREATE INDEX IF NOT EXISTS %I ON %s USING btree (lower(%I)) WHERE upper_inf(%I)',
        current_index,
        table_name,
        period_column,
        period_column
    );
END;
$$;

-- Drop indexes created by temporal_create_indexes().
CREATE OR REPLACE FUNCTION temporal_drop_indexes(
    table_name    regclass,
    period_column name,
    index_prefix  text DEFAULT NULL
)
RETURNS void
LANGUAGE plpgsql
AS $$
DECLARE
    schema_name   text;
    relation_name text;
    prefix        text;
    finite_index  text;
    current_index text;
BEGIN
    SELECT n.nspname, c.relname
    INTO schema_name, relation_name
    FROM pg_class c
    JOIN pg_namespace n ON n.oid = c.relnamespace
    WHERE c.oid = table_name;

    IF schema_name IS NULL OR relation_name IS NULL THEN
        RAISE EXCEPTION 'relation % does not exist', table_name;
    END IF;

    prefix := COALESCE(index_prefix, relation_name || '_' || period_column);
    finite_index := left(prefix || '_finite_gist_idx', 63);
    current_index := left(prefix || '_current_btree_idx', 63);

    EXECUTE format('DROP INDEX IF EXISTS %I.%I', schema_name, finite_index);
    EXECUTE format('DROP INDEX IF EXISTS %I.%I', schema_name, current_index);
END;
$$;

COMMENT ON FUNCTION temporal_period(timestamptz, timestamptz)
IS 'Constructs a half-open tstzrange temporal period. NULL end_time means current/open-ended.';

COMMENT ON FUNCTION temporal_valid_at(tstzrange, timestamptz)
IS 'Returns true when a temporal period contains a point in time.';

COMMENT ON FUNCTION temporal_overlaps(tstzrange, timestamptz, timestamptz)
IS 'Returns true when a temporal period overlaps a half-open query range.';

COMMENT ON FUNCTION temporal_create_indexes(regclass, name, text)
IS 'Creates a PostgreSQL-native temporal index layout: GiST for finite ranges and B-tree for current open-ended rows.';

COMMENT ON FUNCTION temporal_drop_indexes(regclass, name, text)
IS 'Drops the helper indexes created by temporal_create_indexes.';
