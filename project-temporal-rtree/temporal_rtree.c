/*
 * temporal_rtree.c
 *
 * SQL-facing entry point for the temporal_rtree extension.
 *
 * PostgreSQL loads this module when CREATE EXTENSION temporal_rtree is run.
 * The most important function in this file is temporal_rtree_handler(), which
 * returns an IndexAmRoutine describing the capabilities and callbacks of the
 * access method.  After the handler is registered by the extension SQL file,
 * PostgreSQL can call this extension during CREATE INDEX, INSERT/UPDATE,
 * SELECT, VACUUM, and planner cost estimation.
 *
 * This file also exposes the temporal_interval input/output functions and the
 * SQL operator implementations used by the operator class:
 *
 *   &&  overlaps
 *   @>  contains
 *   <@  contained by
 *   =   exact interval equality
 *
 * The physical index algorithms live in the other C files.  This unit is the
 * catalog-facing bridge between PostgreSQL and the lower-level AM callbacks.
 */

#include "postgres.h"
#include "fmgr.h"
#include "access/amapi.h"
#include "access/reloptions.h"
#include "utils/rel.h"
#include "utils/builtins.h"
#include "utils/timestamp.h"
#include <ctype.h>

#include "temporal_rtree.h"

static bytea *
temporal_rtree_options(Datum reloptions, bool validate)
{
    /* We don't support any custom index reloptions, so just return NULL */
    return NULL;
}

static bool
temporal_rtree_canreturn(Relation indexRelation, int attno)
{
    /*
     * This AM returns heap TIDs only.  It cannot reconstruct indexed values
     * for PostgreSQL index-only scans.
     */
    return false;
}

PG_MODULE_MAGIC;

static char *
temporal_interval_trim(char *str)
{
    char *end;

    while (*str && isspace((unsigned char) *str))
        str++;

    end = str + strlen(str);
    while (end > str && isspace((unsigned char) end[-1]))
        *--end = '\0';

    return str;
}

static TimestampTz
temporal_interval_parse_timestamptz(const char *str, const char *raw)
{
    if (str == NULL || str[0] == '\0')
        ereport(ERROR,
                (errcode(ERRCODE_INVALID_TEXT_REPRESENTATION),
                 errmsg("invalid input syntax for temporal_interval: \"%s\"",
                        raw)));

    return DatumGetTimestampTz(DirectFunctionCall3(timestamptz_in,
                                                   CStringGetDatum(str),
                                                   ObjectIdGetDatum(InvalidOid),
                                                   Int32GetDatum(-1)));
}

/* ----------------------------------------------------------------
 * Operator functions
 * ---------------------------------------------------------------- */

PG_FUNCTION_INFO_V1(temporal_op_overlaps);
Datum
temporal_op_overlaps(PG_FUNCTION_ARGS)
{
    TemporalKey *a = (TemporalKey *) PG_GETARG_POINTER(0);
    TemporalKey *b = (TemporalKey *) PG_GETARG_POINTER(1);
    PG_RETURN_BOOL(tkey_overlaps(a, b));
}

PG_FUNCTION_INFO_V1(temporal_op_contains);
Datum
temporal_op_contains(PG_FUNCTION_ARGS)
{
    TemporalKey *a = (TemporalKey *) PG_GETARG_POINTER(0);
    TemporalKey *b = (TemporalKey *) PG_GETARG_POINTER(1);
    PG_RETURN_BOOL(tkey_contains(a, b));
}

PG_FUNCTION_INFO_V1(temporal_op_contained_by);
Datum
temporal_op_contained_by(PG_FUNCTION_ARGS)
{
    TemporalKey *a = (TemporalKey *) PG_GETARG_POINTER(0);
    TemporalKey *b = (TemporalKey *) PG_GETARG_POINTER(1);
    /* a is contained by b if b contains a */
    PG_RETURN_BOOL(tkey_contains(b, a)); 
}

PG_FUNCTION_INFO_V1(temporal_op_equal);
Datum
temporal_op_equal(PG_FUNCTION_ARGS)
{
    TemporalKey *a = (TemporalKey *) PG_GETARG_POINTER(0);
    TemporalKey *b = (TemporalKey *) PG_GETARG_POINTER(1);
    PG_RETURN_BOOL(tkey_equal(a, b));
}
/* ----------------------------------------------------------------
 * AM handler — fills in IndexAmRoutine
 * ---------------------------------------------------------------- */

PG_FUNCTION_INFO_V1(temporal_rtree_handler);

Datum
temporal_rtree_handler(PG_FUNCTION_ARGS)
{
    IndexAmRoutine *amroutine = makeNode(IndexAmRoutine);

    amroutine->amstrategies   = 4;
    amroutine->amsupport      = 0;
    amroutine->amcanorderbyop = false;
    amroutine->amcanbackward  = false;
    amroutine->amcanunique    = false;
    amroutine->amcanmulticol  = true;
    amroutine->amoptionalkey  = false;
    amroutine->amsearcharray  = false;
    amroutine->amsearchnulls  = false;
    amroutine->amstorage      = false;
    amroutine->amclusterable  = false;
    amroutine->ampredlocks    = false;
    amroutine->amcanparallel  = false;
    amroutine->amcaninclude   = false;
    amroutine->amusemaintenanceworkmem = false;
    amroutine->amparallelvacuumoptions = 0;
    amroutine->amkeytype      = InvalidOid;

    amroutine->ambuild        = temporal_rtree_build;
    amroutine->ambuildempty   = temporal_rtree_buildempty;
    amroutine->aminsert       = temporal_rtree_insert;
    amroutine->ambulkdelete   = temporal_rtree_bulkdelete;
    amroutine->amvacuumcleanup = temporal_rtree_vacuumcleanup;
    amroutine->amcanreturn    = temporal_rtree_canreturn;
    amroutine->amcostestimate = temporal_rtree_costestimate;
    amroutine->amoptions = temporal_rtree_options; // <-- Add or update this line
    amroutine->amproperty     = NULL;
    amroutine->ambuildphasename = NULL;
    amroutine->amvalidate     = temporal_rtree_validate;
    amroutine->amadjustmembers = NULL;
    amroutine->ambeginscan    = temporal_rtree_beginscan;
    amroutine->amrescan       = temporal_rtree_rescan;
    amroutine->amgettuple     = temporal_rtree_gettuple;
    amroutine->amgetbitmap    = NULL;
    amroutine->amendscan      = temporal_rtree_endscan;
    amroutine->ammarkpos      = NULL;
    amroutine->amrestrpos     = NULL;
    amroutine->amestimateparallelscan = NULL;
    amroutine->aminitparallelscan     = NULL;
    amroutine->amparallelrescan       = NULL;

    PG_RETURN_POINTER(amroutine);
}

PG_FUNCTION_INFO_V1(temporal_interval_in);
Datum
temporal_interval_in(PG_FUNCTION_ARGS)
{
    char *raw = PG_GETARG_CSTRING(0);
    char *work = pstrdup(raw);
    char *str = temporal_interval_trim(work);
    char *comma;
    char *start_str;
    char *end_str;
    Size len;
    TimestampTz lower, upper;
    TemporalKey *key;

    /*
     * Accepted input forms:
     *
     *   'start,end'                    interval [start, end)
     *   '(start,end)' / '[start,end)'  same interval, with optional wrappers
     */
    len = strlen(str);
    if (len >= 2 &&
        ((str[0] == '(' && str[len - 1] == ')') ||
         (str[0] == '[' && str[len - 1] == ')') ||
         (str[0] == '[' && str[len - 1] == ']') ||
         (str[0] == '(' && str[len - 1] == ']')))
    {
        str[len - 1] = '\0';
        str = temporal_interval_trim(str + 1);
    }

    comma = strchr(str, ',');
    if (comma)
    {
        *comma = '\0';
        start_str = temporal_interval_trim(str);
        end_str = temporal_interval_trim(comma + 1);

        lower = temporal_interval_parse_timestamptz(start_str, raw);
        upper = temporal_interval_parse_timestamptz(end_str, raw);
    }
    else
        ereport(ERROR,
                (errcode(ERRCODE_INVALID_TEXT_REPRESENTATION),
                 errmsg("invalid input syntax for temporal_interval: \"%s\"", raw)));

    if (lower > upper)
        ereport(ERROR, (errcode(ERRCODE_DATA_EXCEPTION),
                        errmsg("temporal_rtree: start_time > end_time")));

    key = (TemporalKey *) palloc(sizeof(TemporalKey));
    key->lower = lower;
    key->upper = upper;

    PG_RETURN_POINTER(key);
}

PG_FUNCTION_INFO_V1(temporal_interval_out);
Datum
temporal_interval_out(PG_FUNCTION_ARGS)
{
    TemporalKey *key = (TemporalKey *) PG_GETARG_POINTER(0);
    char *start_str = DatumGetCString(DirectFunctionCall1(timestamptz_out, TimestampTzGetDatum(key->lower)));
    char *end_str = DatumGetCString(DirectFunctionCall1(timestamptz_out, TimestampTzGetDatum(key->upper)));
    char *result = psprintf("(%s, %s)", start_str, end_str);
    PG_RETURN_CSTRING(result);
}
