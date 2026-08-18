/*
 * temporal_rtree_scan.c
 *
 * Query execution support for the temporal_rtree access method.
 *
 * PostgreSQL reaches this file through the ambeginscan, amrescan, amgettuple,
 * and amendscan callbacks registered in temporal_rtree.c.  Together these
 * callbacks implement the executor-facing lifecycle of an index scan.
 *
 * Scan lifecycle:
 *   1. ambeginscan  — executor calls this once to set up scan state.
 *   2. amrescan     — sets the actual search key (may be called multiple
 *                     times in a nested-loop join).
 *   3. amgettuple   — called in a loop to get matching TIDs one by one.
 *   4. amendscan    — clean up when the scan is done.
 *
 * Traversal model:
 *   - We maintain an explicit stack of (block, offset) pairs.
 *   - The finite R-tree root and the current tuple B-tree root are both pushed
 *     at the beginning of a scan.
 *   - Internal finite R-tree nodes are pruned with interval MBR predicates.
 *   - Internal current-tree nodes are pruned with start-time range predicates.
 *   - Leaf entries are always checked with the exact SQL strategy predicate
 *     before a heap TID is returned.
 *
 * amgettuple returns one matching heap TID at a time.  PostgreSQL repeatedly
 * calls it until it returns false, then visits the table rows identified by
 * those TIDs.  This AM does not support index-only scans because it cannot
 * reconstruct projected table columns from the index alone.
 */

#include "postgres.h"
#include "access/relscan.h"
#include "storage/bufmgr.h"
#include "utils/timestamp.h"

#include "temporal_rtree.h"

/* ----------------------------------------------------------------
 * Stack helpers
 * ---------------------------------------------------------------- */

static void
stack_push(TRTreeScanState *state, BlockNumber blkno, int offset)
{
    /* Grow stack if needed */
    if (state->stack_top >= state->stack_size)
    {
        state->stack_size *= 2;
        state->stack = (TRTreeStackEntry *)
            repalloc(state->stack,
                     state->stack_size * sizeof(TRTreeStackEntry));
    }
    state->stack[state->stack_top].blkno  = blkno;
    state->stack[state->stack_top].offset = offset;
    state->stack_top++;
}

static bool
stack_pop(TRTreeScanState *state, BlockNumber *blkno, int *offset)
{
    if (state->stack_top == 0)
        return false;
    state->stack_top--;
    *blkno  = state->stack[state->stack_top].blkno;
    *offset = state->stack[state->stack_top].offset;
    return true;
}

static bool
current_mbr_might_match(const TemporalKey *start_range,
                        const TemporalKey *query,
                        StrategyNumber strategy)
{
    if (strategy == 0)
        return true;

    switch (strategy)
    {
        case TRTREE_STRAT_OVERLAPS:
            return start_range->lower < query->upper;
        case TRTREE_STRAT_CONTAINS:
            return start_range->lower <= query->lower;
        case TRTREE_STRAT_CONTAINED:
            return query->upper == DT_NOEND &&
                   start_range->upper >= query->lower;
        case TRTREE_STRAT_EQUAL:
            return query->upper == DT_NOEND &&
                   start_range->lower <= query->lower &&
                   start_range->upper >= query->lower;
        default:
            return true;
    }
}

static bool
current_tree_can_match(const TemporalKey *query, StrategyNumber strategy)
{
    if (strategy == 0)
        return true;

    switch (strategy)
    {
        case TRTREE_STRAT_OVERLAPS:
        case TRTREE_STRAT_CONTAINS:
            return true;
        case TRTREE_STRAT_CONTAINED:
        case TRTREE_STRAT_EQUAL:
            /*
             * Open-ended rows can only be contained by, or equal to, another
             * open-ended query interval.
             */
            return query->upper == DT_NOEND;
        default:
            return true;
    }
}

static bool
current_leaf_entry_matches(const TemporalKey *indexed,
                           const TemporalKey *query,
                           StrategyNumber strategy,
                           bool *done)
{
    *done = false;

    switch (strategy)
    {
        case TRTREE_STRAT_OVERLAPS:
            if (indexed->lower >= query->upper)
                *done = true;
            return tkey_overlaps(indexed, query);
        case TRTREE_STRAT_CONTAINS:
            if (indexed->lower > query->lower)
                *done = true;
            return tkey_contains(indexed, query);
        case TRTREE_STRAT_CONTAINED:
            if (query->upper != DT_NOEND)
            {
                *done = true;
                return false;
            }
            return tkey_contains(query, indexed);
        case TRTREE_STRAT_EQUAL:
            if (query->upper != DT_NOEND)
            {
                *done = true;
                return false;
            }
            if (indexed->lower > query->lower)
                *done = true;
            return tkey_equal(indexed, query);
        default:
            return tkey_matches(indexed, query, strategy);
    }
}

/* ----------------------------------------------------------------
 * temporal_rtree_beginscan
 *
 * Called once by the executor before starting a scan.
 * Allocates the IndexScanDesc and our TRTreeScanState.
 * The actual search key isn't known yet — amrescan sets it.
 * ---------------------------------------------------------------- */
IndexScanDesc
temporal_rtree_beginscan(Relation index, int nkeys, int norderbys)
{
    IndexScanDesc  scan;
    TRTreeScanState *state;

    /* Allocate standard IndexScanDesc */
    scan = RelationGetIndexScan(index, nkeys, norderbys);

    /* Allocate our private state */
    state = (TRTreeScanState *) palloc0(sizeof(TRTreeScanState));

    state->stack_size   = TRTREE_STACK_INIT_SIZE;
    state->stack        = (TRTreeStackEntry *)
                           palloc(state->stack_size *
                                  sizeof(TRTreeStackEntry));
    state->stack_top    = 0;
    state->current_buf  = InvalidBuffer;
    state->first_call   = true;

    scan->opaque = state;
    return scan;
}

/* ----------------------------------------------------------------
 * temporal_rtree_rescan
 *
 * Called to (re)set the search key before each scan or nested-loop
 * iteration.  Resets the DFS stack to start from the root.
 * ---------------------------------------------------------------- */
void
temporal_rtree_rescan(IndexScanDesc scan,
                      ScanKey keys, int nkeys,
                      ScanKey orderbys, int norderbys)
{
    TRTreeScanState    *state = (TRTreeScanState *) scan->opaque;
    TRTreeMetaPageData  meta;

    /* Release any pinned buffer from a previous scan */
    if (state->current_buf != InvalidBuffer)
    {
        UnlockReleaseBuffer(state->current_buf);
        state->current_buf = InvalidBuffer;
    }

    /* Reset DFS stack */
    state->stack_top = 0;
    state->first_call = true;

    /* Store the scan keys (there should be exactly 1 for our operator class) */
    scan->numberOfKeys = nkeys; /* Sync the scan descriptor with the passed-in nkeys */

    if (keys && nkeys > 0)
    {
        TemporalKey *qk;
        /*
         * ScanKey holds the operator strategy number and the query value.
         * For temporal queries the query value is a TemporalKey (two timestamps).
         */
        state->strategy = keys[0].sk_strategy;

        /*
         * The query datum is our TemporalKey struct.
         * (Caller casts (start, end) to TemporalKey before calling amrescan.)
         */
        qk = (TemporalKey *) DatumGetPointer(keys[0].sk_argument);
        state->query    = *qk;

        scan->keyData = keys;
    }
    else
    {
        /* Safe default for full index scans like SELECT count(*) */
        state->strategy = 0; 
    }

    /* Push both roots: finite intervals live in the R-tree, open-ended
     * intervals live in the current tuple B-tree.
     */
    meta = trtree_get_meta(scan->indexRelation);

    if (meta.current_tuples > 0 &&
        current_tree_can_match(&state->query, state->strategy))
        stack_push(state, meta.current_root, 0);

    if (meta.num_tuples > 0)
        stack_push(state, meta.root, 0);
}

/* ----------------------------------------------------------------
 * temporal_rtree_gettuple
 *
 * Hot path: called in a tight loop by the executor.
 * Returns true and sets scan->xs_heaptid when a match is found.
 * Returns false when no more matches exist.
 *
 * DFS algorithm:
 *
 *   while stack not empty:
 *     (blkno, offset) = stack.pop()
 *     page = read(blkno)
 *     if page is INTERNAL:
 *       for entry in page[offset..]:
 *         if entry.MBR might match query:
 *           stack.push(child_blkno, 0)
 *     if page is LEAF:
 *       for entry in page[offset..]:
 *         if entry.key matches query:
 *           save (blkno, next_offset) on stack so we can resume
 *           set scan->xs_heaptid = entry.ptr
 *           return true
 *   return false
 * ---------------------------------------------------------------- */
bool
temporal_rtree_gettuple(IndexScanDesc scan, ScanDirection dir)
{
    TRTreeScanState *state = (TRTreeScanState *) scan->opaque;
    BlockNumber      blkno;
    int              offset;

    /*
     * We only support forward scans.
     * Backward scan would require reversing the DFS, not needed here.
     */
    if (dir == BackwardScanDirection)
        elog(ERROR, "temporal_rtree does not support backward scans");

    while (stack_pop(state, &blkno, &offset))
    {
        Buffer   buf  = ReadBuffer(scan->indexRelation, blkno);
        Page     page;
        int      n;
        bool     is_leaf;

        LockBuffer(buf, BUFFER_LOCK_SHARE);
        page    = BufferGetPage(buf);
        n       = TRTreePageNumEntries(page);
        is_leaf = TRTreePageIsLeaf(page);

        if (is_leaf)
        {
            /* ---- Leaf page: check entries for actual matches ---- */
            bool is_current = (TRTreePageGetOpaque(page)->flags &
                               TRTREE_PAGE_CURRENT) != 0;

            for (int i = offset; i < n; i++)
            {
                TRTreeEntry *entry = TRTreePageGetEntry(page, i);

                /* FIX: Handle full index scans (no WHERE clause) */
                bool match = true;
                if (scan->numberOfKeys > 0)
                {
                    if (is_current)
                    {
                        bool done = false;

                        match = current_leaf_entry_matches(&entry->key,
                                                           &state->query,
                                                           state->strategy,
                                                           &done);
                        if (done && !match)
                            break;
                    }
                    else
                    {
                        match = tkey_matches(&entry->key, &state->query,
                                             state->strategy);
                    }
                }

                if (match)
                {
                    UnlockReleaseBuffer(buf);
                    stack_push(state, blkno, i + 1);

                    scan->xs_heaptid      = entry->ptr;
                    scan->xs_recheckorderby = false;
                    scan->xs_recheck = false;

                    return true;
                }
            }
            /* No match on this leaf page — continue DFS */
        }
        else
        {
            /* ---- Internal page: push promising children ---- */
            bool is_current = (TRTreePageGetOpaque(page)->flags &
                               TRTREE_PAGE_CURRENT) != 0;

            for (int i = offset; i < n; i++)
            {
                TRTreeEntry *entry = TRTreePageGetEntry(page, i);

                /* FIX: Handle full index scans (no WHERE clause) */
                bool might_match = true;
                if (scan->numberOfKeys > 0)
                {
                    if (is_current)
                    {
                        might_match = current_mbr_might_match(&entry->key,
                                                              &state->query,
                                                              state->strategy);
                        if (!might_match &&
                            (state->strategy == TRTREE_STRAT_OVERLAPS ||
                             state->strategy == TRTREE_STRAT_CONTAINS))
                            break;
                    }
                    else
                        might_match = tkey_mbr_might_match(&entry->key,
                                                           &state->query,
                                                           state->strategy);
                }

                if (might_match)
                {
                    BlockNumber child_blkno = PtrToBlockNumber(&entry->ptr);
                    stack_push(state, child_blkno, 0);
                }
            }
        }

        UnlockReleaseBuffer(buf);
    }

    /* Stack exhausted — no more matches */
    return false;
}

/* ----------------------------------------------------------------
 * temporal_rtree_endscan
 *
 * Clean up scan resources.
 * ---------------------------------------------------------------- */
void
temporal_rtree_endscan(IndexScanDesc scan)
{
    TRTreeScanState *state = (TRTreeScanState *) scan->opaque;

    if (state->current_buf != InvalidBuffer)
        UnlockReleaseBuffer(state->current_buf);

    pfree(state->stack);
    pfree(state);
    scan->opaque = NULL;
}
