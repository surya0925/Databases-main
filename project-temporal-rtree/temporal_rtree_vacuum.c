/*
 * temporal_rtree_vacuum.c
 *
 * VACUUM support for the temporal_rtree access method.
 *
 * PostgreSQL calls ambulkdelete during VACUUM to remove index entries whose
 * heap tuples are no longer visible to any transaction.  After that pass,
 * amvacuumcleanup updates index statistics and metapage tuple counts.
 *
 * Vacuum flow:
 *
 *   1. Walk every index page except the metapage.
 *   2. Ignore internal pages and pages already marked deleted.
 *   3. On leaf pages, ask PostgreSQL's vacuum callback whether each heap TID
 *      is dead.
 *   4. Remove dead leaf entries in-place and WAL-log the page modification.
 *   5. Mark newly empty pages as deleted and return them to the free-space map.
 *   6. Recompute current/open-ended tuple counts and refresh metapage stats.
 *
 * This implementation does not rebalance the R-tree after deletions.  The
 * index remains correct, but long-running workloads with many deletes may
 * accumulate empty or sparsely populated pages until the index is rebuilt.
 */

#include "postgres.h"
#include "access/generic_xlog.h"
#include "commands/vacuum.h"
#include "storage/bufmgr.h"
#include "storage/indexfsm.h"

#include "temporal_rtree.h"

static double
count_current_tuples(Relation index)
{
    BlockNumber blkno;
    BlockNumber nblocks = RelationGetNumberOfBlocks(index);
    double      count = 0.0;

    for (blkno = TRTREE_ROOTPAGE; blkno < nblocks; blkno++)
    {
        Buffer buf = ReadBuffer(index, blkno);
        Page   page;
        TRTreePageOpaque opaque;

        LockBuffer(buf, BUFFER_LOCK_SHARE);
        page = BufferGetPage(buf);
        opaque = TRTreePageGetOpaque(page);

        if ((opaque->flags & TRTREE_PAGE_CURRENT) &&
            (opaque->flags & TRTREE_PAGE_LEAF) &&
            !(opaque->flags & TRTREE_PAGE_DELETED))
            count += opaque->num_entries;

        UnlockReleaseBuffer(buf);
    }

    return count;
}

static void
vacuum_update_meta(Relation index, TRTreeMetaPageData *old_meta,
                   double total_tuples, double current_tuples)
{
    Buffer            buf;
    Page              page;
    TRTreeMetaPage    meta;
    GenericXLogState *state;

    buf = ReadBuffer(index, TRTREE_METAPAGE);
    LockBuffer(buf, BUFFER_LOCK_EXCLUSIVE);

    state = GenericXLogStart(index);
    page = GenericXLogRegisterBuffer(state, buf, 0);
    meta = TRTreePageGetMeta(page);

    meta->root = old_meta->root;
    meta->height = old_meta->height;
    meta->num_tuples = total_tuples;
    meta->current_root = old_meta->current_root;
    meta->current_height = old_meta->current_height;
    meta->current_tuples = current_tuples;

    GenericXLogFinish(state);
    UnlockReleaseBuffer(buf);
}

/* ----------------------------------------------------------------
 * temporal_rtree_bulkdelete
 *
 * Walk all pages in the index file.
 * On each leaf page, scan entries and remove any whose heap TID
 * the callback reports as dead.
 * ---------------------------------------------------------------- */
IndexBulkDeleteResult *
temporal_rtree_bulkdelete(IndexVacuumInfo *info,
                           IndexBulkDeleteResult *stats,
                           IndexBulkDeleteCallback callback,
                           void *callback_state)
{
    Relation    index = info->index;
    BlockNumber blkno;
    BlockNumber nblocks;

    if (stats == NULL)
        stats = (IndexBulkDeleteResult *)
                palloc0(sizeof(IndexBulkDeleteResult));

    nblocks = RelationGetNumberOfBlocks(index);

    /*
     * Scan every block from 1 (skip meta page) to the end.
     */
    for (blkno = TRTREE_ROOTPAGE; blkno < nblocks; blkno++)
    {
        Buffer      buf;
        Page        page;
        int         n, i;
        bool        any_deleted = false;

        vacuum_delay_point();

        buf  = ReadBufferExtended(index, MAIN_FORKNUM, blkno,
                                  RBM_NORMAL, info->strategy);
        LockBuffer(buf, BUFFER_LOCK_SHARE);
        page = BufferGetPage(buf);

        /* Skip internal pages and deleted pages */
        if (!TRTreePageIsLeaf(page) ||
            (TRTreePageGetOpaque(page)->flags & TRTREE_PAGE_DELETED))
        {
            UnlockReleaseBuffer(buf);
            continue;
        }

        n = TRTreePageNumEntries(page);

        /* Quick check: does this page have any dead entries? */
        for (i = 0; i < n; i++)
        {
            TRTreeEntry *entry = TRTreePageGetEntry(page, i);
            if (callback(&entry->ptr, callback_state))
            {
                any_deleted = true;
                break;
            }
        }

        if (!any_deleted)
        {
            /* BUG FIX 2: We must count live tuples on untouched pages! */
            stats->num_index_tuples += n;
            UnlockReleaseBuffer(buf);
            continue;
        }

        UnlockReleaseBuffer(buf);

        /* Page has dead entries — re-read with exclusive lock */
        buf  = ReadBufferExtended(index, MAIN_FORKNUM, blkno,
                                  RBM_NORMAL, info->strategy);
        LockBuffer(buf, BUFFER_LOCK_EXCLUSIVE);
        page = BufferGetPage(buf);

        /* Ensure it wasn't modified while unlocked */
        if (!TRTreePageIsLeaf(page) ||
            (TRTreePageGetOpaque(page)->flags & TRTREE_PAGE_DELETED))
        {
            UnlockReleaseBuffer(buf);
            continue;
        }

        n = TRTreePageNumEntries(page);

        /* New scope block to fix C90 variable declaration warnings */
        {
            GenericXLogState *xlog_state = GenericXLogStart(index);
            Page modified_page = GenericXLogRegisterBuffer(xlog_state, buf, 0);
            bool page_is_empty;

            for (i = n - 1; i >= 0; i--)
            {
                TRTreeEntry *entry = TRTreePageGetEntry(modified_page, i);

                if (callback(&entry->ptr, callback_state))
                {
                    trtree_page_delete_entry(modified_page, i);
                    stats->tuples_removed += 1;
                }
                else
                {
                    stats->num_index_tuples += 1;
                }
            }

            /* BUG FIX 1: Evaluate emptiness BEFORE destroying modified_page */
            page_is_empty = (TRTreePageNumEntries(modified_page) == 0);

            if (page_is_empty)
            {
                /* BUG FIX 3: Apply the DELETED flag cleanly inside the same WAL record */
                TRTreePageGetOpaque(modified_page)->flags |= TRTREE_PAGE_DELETED;
            }

            GenericXLogFinish(xlog_state);

            if (page_is_empty)
            {
                RecordFreeIndexPage(index, blkno);
            }
        }

        UnlockReleaseBuffer(buf);
    }

    return stats;
}
/* ----------------------------------------------------------------
 * temporal_rtree_vacuumcleanup
 *
 * Called after ambulkdelete.  Update index statistics.
 * ---------------------------------------------------------------- */
IndexBulkDeleteResult *
temporal_rtree_vacuumcleanup(IndexVacuumInfo *info,
                              IndexBulkDeleteResult *stats)
{
    Relation            index = info->index;
    TRTreeMetaPageData  meta;

    if (info->analyze_only)
        return stats;

    if (stats == NULL)
        stats = (IndexBulkDeleteResult *)
                palloc0(sizeof(IndexBulkDeleteResult));

    meta = trtree_get_meta(index);

    /* Update our meta page tuple counts. */
    vacuum_update_meta(index, &meta, meta.num_tuples - stats->tuples_removed,
                       count_current_tuples(index));

    /* Update pg_class.relpages / reltuples */
    stats->num_pages = RelationGetNumberOfBlocks(index);
    stats->estimated_count = false;

    return stats;
}
