/*
 * temporal_rtree_build.c
 *
 * CREATE INDEX support for the temporal_rtree access method.
 *
 * PostgreSQL invokes this file through the ambuild and ambuildempty callbacks
 * registered in temporal_rtree.c.  The build path is responsible for creating
 * the physical index structure and loading every visible heap tuple into the
 * appropriate temporal structure.
 *
 * Build flow:
 *
 *   1. Initialize the metapage and both roots.
 *        - finite intervals start in the R-tree root;
 *        - open-ended/current intervals start in the current tuple B-tree root.
 *
 *   2. Ask PostgreSQL to scan the heap using table_index_build_scan().
 *
 *   3. For each live tuple, call temporal_rtree_insert().
 *        That function decides whether the row belongs in the finite R-tree
 *        or the current tuple B-tree based on the interval upper bound.
 *
 * This implementation deliberately uses insert-one-row-at-a-time loading.  A
 * production system could add a packed bulk loader later, but this path keeps
 * the CREATE INDEX logic simple and shares the same correctness guarantees as
 * normal INSERT/UPDATE maintenance.
 */

#include "postgres.h"
#include "access/tableam.h"
#include "catalog/index.h"
#include "storage/bufmgr.h"
#include "utils/memutils.h"
#include "utils/timestamp.h"

#include "temporal_rtree.h"

/* Forward declaration of the per-tuple callback */
static void trtree_build_callback(Relation index, ItemPointer tid,
                                  Datum *values, bool *isnull,
                                  bool tupleIsAlive, void *state);

/* ----------------------------------------------------------------
 * temporal_rtree_buildempty
 *
 * Called when CREATE INDEX is run on an empty table, or to initialize
 * the physical index file before ambuild populates it.
 *
 * We just need to write the meta page and an empty root leaf page.
 * ---------------------------------------------------------------- */
void
temporal_rtree_buildempty(Relation index)
{
    trtree_init_metapage(index);
}

/* ----------------------------------------------------------------
 * temporal_rtree_build
 *
 * Full index build for a non-empty table.
 *
 * Strategy:
 *   1. Initialize meta + root pages.
 *   2. Walk the heap tuple-by-tuple via table_index_build_scan().
 *   3. For each live tuple, call trtree_build_callback which inserts
 *      the temporal interval into the R-tree.
 *   4. Return heap/index tuple counts for pg_stat_user_indexes.
 *
 * For large tables a bulk-loading strategy (sort + pack) would be
 * faster, but the simple insert-one-at-a-time approach is correct
 * and easier to understand.
 * ---------------------------------------------------------------- */
IndexBuildResult *
temporal_rtree_build(Relation heap, Relation index, IndexInfo *indexInfo)
{
    TRTreeBuildState    state;
    IndexBuildResult   *result;

    /* Initialize the physical page structure */
    trtree_init_metapage(index);

    /* Zero the build state */
    state.heap_tuples  = 0.0;
    state.index_tuples = 0.0;
    state.index        = index;

    /*
     * table_index_build_scan() scans the heap and calls our callback
     * for every live tuple it finds.
     *
     * Arguments:
     *   heap          — the table relation
     *   index         — the index relation being built
     *   indexInfo     — IndexInfo from pg_index
     *   allow_sync    — allow syncscan (true)
     *   anyvisible    — include recently-dead tuples? (false = only live)
     *   progress      — report progress? (true)
     *   callback      — our per-tuple function
     *   callback_state — passed through to callback
     *   scan          — pass NULL so it creates its own scan
     */
    state.heap_tuples = table_index_build_scan(heap, index, indexInfo,
                                               true,    /* allow_sync */
                                               true,    /* progress */
                                               trtree_build_callback,
                                               &state,
                                               NULL);   /* scan */

    result = (IndexBuildResult *) palloc(sizeof(IndexBuildResult));
    result->heap_tuples  = state.heap_tuples;
    result->index_tuples = state.index_tuples;

    return result;
}

/* ----------------------------------------------------------------
 * trtree_build_callback
 *
 * Called by table_index_build_scan() for each live heap tuple.
 *
 * 'values' and 'isnull' are the indexed column values extracted
 * from the tuple.  For our index on (start_time, end_time) those
 * are values[0] = start_time, values[1] = end_time.
 *
 * We pack them into a TemporalKey and insert into the R-tree.
 * ---------------------------------------------------------------- */
static void
trtree_build_callback(Relation index,
                      ItemPointer tid,
                      Datum *values,
                      bool *isnull,
                      bool tupleIsAlive,
                      void *state)
{
    TRTreeBuildState *buildstate = (TRTreeBuildState *) state;

    /* Skip tuples with NULL start_time or end_time */
    if (isnull[0] )
        return;

    /*
     * temporal_rtree_insert does the actual R-tree insertion.
     * We pass checkUnique = UNIQUE_CHECK_NO since temporal indexes
     * are never unique.
     */
    temporal_rtree_insert(index,
                          values,
                          isnull,
                          tid,
                          NULL,                  /* heap rel — not needed here */
                          UNIQUE_CHECK_NO,
                          false,                 /* indexUnchanged */
                          NULL);                 /* indexInfo */

    buildstate->index_tuples += 1.0;
}
