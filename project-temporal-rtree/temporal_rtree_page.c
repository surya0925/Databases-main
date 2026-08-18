/*
 * temporal_rtree_page.c
 *
 * Low-level page and metapage management for the temporal_rtree AM.
 *
 * PostgreSQL index access methods never read or write index files directly.
 * All I/O goes through the buffer manager, and every persistent page change is
 * made through PostgreSQL's WAL machinery.  This file owns that low-level
 * responsibility for temporal_rtree.
 *
 * The higher-level files call into this module whenever they need to:
 *
 *   - create the initial physical index file during CREATE INDEX;
 *   - allocate a new page during an R-tree or current B-tree split;
 *   - append or delete entries from a page;
 *   - read or update the metapage that stores root pointers and statistics.
 *
 * Physical layout:
 *
 *   block 0: metapage
 *       Magic/version fields, finite R-tree root, current B-tree root, tree
 *       heights, and approximate tuple counts.
 *
 *   block 1: initial finite-interval R-tree root
 *       Used for intervals with a finite upper timestamp.
 *
 *   block 2: initial current/open-ended tuple B-tree root
 *       Used for intervals whose upper timestamp is DT_NOEND/infinity.
 *
 * Page layout:
 *
 *   [PageHeaderData]          <- standard PG header (LSN, checksum, flags)
 *   [TRTreeEntry 0]           <- entries grow downward from header
 *   [TRTreeEntry 1]
 *   ...
 *   [TRTreeEntry N-1]
 *   [free space]
 *   [TRTreePageOpaqueData]    <- at the very end (PageGetSpecialPointer)
 */

#include "postgres.h"
#include "access/generic_xlog.h"
#include "storage/bufmgr.h"
#include "storage/indexfsm.h"
#include "storage/smgr.h"

#include "temporal_rtree.h"

/* ----------------------------------------------------------------
 * trtree_init_page
 *
 * Initialize a blank page as either a leaf or an internal node.
 * Called when allocating a new page for the R-tree.
 * ---------------------------------------------------------------- */
void
trtree_init_page(Page page, uint16 flags)
{
    TRTreePageOpaque opaque;

    /*
     * PageInit sets up the standard PageHeaderData and marks the
     * page's special-area size (where our opaque data lives).
     */
    PageInit(page, BLCKSZ, sizeof(TRTreePageOpaqueData));

    opaque = TRTreePageGetOpaque(page);
    opaque->flags        = flags;
    opaque->num_entries  = 0;
    opaque->right_sibling = InvalidBlockNumber;
    opaque->free_end     = BLCKSZ - sizeof(TRTreePageOpaqueData);
}

/* ----------------------------------------------------------------
 * trtree_init_metapage
 *
 * Write the meta page, the finite-interval R-tree root, and the
 * current/open-ended tuple B-tree root.
 * Called once by ambuildempty when the index relation is first created.
 * ---------------------------------------------------------------- */
void
trtree_init_metapage(Relation index)
{
    Buffer          metabuf,
                    rootbuf,
                    currentbuf;
    Page            metapage,
                    rootpage,
                    currentpage;
    TRTreeMetaPage  meta;
    GenericXLogState *state;

    /*
     * Extend the index relation to have at least 3 pages:
     *   block 0: meta
     *   block 1: R-tree root for finite intervals
     *   block 2: B-tree root for upper = infinity
     */
    metabuf = ReadBufferExtended(index, MAIN_FORKNUM, P_NEW,
                                 RBM_NORMAL, NULL);
    Assert(BufferGetBlockNumber(metabuf) == TRTREE_METAPAGE);

    rootbuf = ReadBufferExtended(index, MAIN_FORKNUM, P_NEW,
                                 RBM_NORMAL, NULL);
    Assert(BufferGetBlockNumber(rootbuf) == TRTREE_ROOTPAGE);

    currentbuf = ReadBufferExtended(index, MAIN_FORKNUM, P_NEW,
                                    RBM_NORMAL, NULL);
    Assert(BufferGetBlockNumber(currentbuf) == TRTREE_CURRENT_ROOTPAGE);

    LockBuffer(metabuf, BUFFER_LOCK_EXCLUSIVE);
    LockBuffer(rootbuf, BUFFER_LOCK_EXCLUSIVE);
    LockBuffer(currentbuf, BUFFER_LOCK_EXCLUSIVE);

    /*
     * Use GenericXLog so both writes are WAL-logged atomically.
     * If the server crashes mid-write, recovery replays the WAL record.
     */
    state = GenericXLogStart(index);

    metapage = GenericXLogRegisterBuffer(state, metabuf,
                                         GENERIC_XLOG_FULL_IMAGE);
    rootpage = GenericXLogRegisterBuffer(state, rootbuf,
                                         GENERIC_XLOG_FULL_IMAGE);
    currentpage = GenericXLogRegisterBuffer(state, currentbuf,
                                            GENERIC_XLOG_FULL_IMAGE);

    /* Initialize meta page */
    PageInit(metapage, BLCKSZ, 0);
    meta = TRTreePageGetMeta(metapage);
    meta->magic     = TRTREE_MAGIC;
    meta->version   = TRTREE_VERSION;
    meta->root      = TRTREE_ROOTPAGE;
    meta->height    = 0;            /* height 0 = root is a leaf */
    meta->num_tuples = 0.0;
    meta->current_root = TRTREE_CURRENT_ROOTPAGE;
    meta->current_height = 0;       /* height 0 = root is a leaf */
    meta->current_tuples = 0.0;

    /* Mark meta page specially */
    ((PageHeader) metapage)->pd_lower = sizeof(PageHeaderData)
                                      + sizeof(TRTreeMetaPageData);

    /* Initialize root as an empty leaf page */
    trtree_init_page(rootpage, TRTREE_PAGE_LEAF);
    trtree_init_page(currentpage, TRTREE_PAGE_LEAF | TRTREE_PAGE_CURRENT);

    GenericXLogFinish(state);

    UnlockReleaseBuffer(metabuf);
    UnlockReleaseBuffer(rootbuf);
    UnlockReleaseBuffer(currentbuf);
}

/* ----------------------------------------------------------------
 * trtree_get_meta
 *
 * Read the meta page and return a copy of the metadata.
 * Caller does NOT need to hold any lock — meta rarely changes.
 * ---------------------------------------------------------------- */
TRTreeMetaPageData
trtree_get_meta(Relation index)
{
    Buffer          buf;
    Page            page;
    TRTreeMetaPage  meta;
    TRTreeMetaPageData result;

    buf  = ReadBuffer(index, TRTREE_METAPAGE);
    LockBuffer(buf, BUFFER_LOCK_SHARE);
    page = BufferGetPage(buf);
    meta = TRTreePageGetMeta(page);

    if (meta->magic != TRTREE_MAGIC)
        elog(ERROR, "temporal_rtree: bad magic %08X on meta page",
             meta->magic);

    result = *meta;     /* struct copy */

    UnlockReleaseBuffer(buf);
    return result;
}

/* ----------------------------------------------------------------
 * trtree_update_meta
 *
 * Write updated root / height / num_tuples back to the meta page.
 * Caller must NOT hold the meta buffer lock.
 * ---------------------------------------------------------------- */
void
trtree_update_meta(Relation index, BlockNumber root,
                   uint32 height, double num_tuples)
{
    Buffer              buf;
    Page                page;
    TRTreeMetaPage      meta;
    GenericXLogState   *state;

    buf  = ReadBuffer(index, TRTREE_METAPAGE);
    LockBuffer(buf, BUFFER_LOCK_EXCLUSIVE);

    state = GenericXLogStart(index);
    page  = GenericXLogRegisterBuffer(state, buf, 0 /* not full image */);
    meta  = TRTreePageGetMeta(page);

    meta->root       = root;
    meta->height     = height;
    meta->num_tuples = num_tuples;

    GenericXLogFinish(state);
    UnlockReleaseBuffer(buf);
}

/* ----------------------------------------------------------------
 * trtree_page_add_entry
 *
 * Append one TRTreeEntry to a page.
 * Returns true on success, false if the page is full.
 *
 * IMPORTANT: caller must hold an exclusive lock on the buffer
 *            AND have started a GenericXLog record.
 * ---------------------------------------------------------------- */
bool
trtree_page_add_entry(Page page, TRTreeEntry *entry)
{
    TRTreePageOpaque opaque = TRTreePageGetOpaque(page);
    TRTreeEntry     *slot;

    if (opaque->num_entries >= TRTREE_MAX_ENTRIES)
        return false;   /* page full — caller must split */

    slot  = TRTreePageGetEntry(page, opaque->num_entries);
    *slot = *entry;

    opaque->num_entries++;

    /* Update pd_lower so PostgreSQL knows where free space starts */
    ((PageHeader) page)->pd_lower = SizeOfPageHeaderData
        + opaque->num_entries * TRTreeEntrySize;

    return true;
}

/* ----------------------------------------------------------------
 * trtree_page_delete_entry
 *
 * Remove entry at position 'offset' by shifting later entries left.
 * Used by VACUUM (ambulkdelete).
 *
 * Caller must hold exclusive buffer lock and have a GenericXLog started.
 * ---------------------------------------------------------------- */
void
trtree_page_delete_entry(Page page, int offset)
{
    TRTreePageOpaque opaque  = TRTreePageGetOpaque(page);
    TRTreeEntry     *entries = TRTreePageGetEntries(page);
    int              n       = opaque->num_entries;

    Assert(offset >= 0 && offset < n);

    /* Shift entries after 'offset' one position to the left */
    if (offset < n - 1)
        memmove(&entries[offset], &entries[offset + 1],
                (n - offset - 1) * TRTreeEntrySize);

    opaque->num_entries--;
    ((PageHeader) page)->pd_lower = SizeOfPageHeaderData
        + opaque->num_entries * TRTreeEntrySize;
}

/* ----------------------------------------------------------------
 * trtree_allocate_page
 *
 * Get a free block from the FSM (free-space map) or extend the
 * relation if no free pages are available.
 * Returns a pinned, exclusive-locked buffer.
 * ---------------------------------------------------------------- */
Buffer
trtree_allocate_page(Relation index, uint16 flags)
{
    BlockNumber blkno;
    Buffer      buf;
    Page        page;

    /* Try FSM first for a recycled page */
    blkno = GetFreeIndexPage(index);

    if (blkno == InvalidBlockNumber)
    {
        /* No recycled page — extend the relation */
        buf = ReadBufferExtended(index, MAIN_FORKNUM, P_NEW,
                                 RBM_NORMAL, NULL);
    }
    else
    {
        buf = ReadBufferExtended(index, MAIN_FORKNUM, blkno,
                                 RBM_NORMAL, NULL);
    }

    LockBuffer(buf, BUFFER_LOCK_EXCLUSIVE);
    page = BufferGetPage(buf);
    trtree_init_page(page, flags);

    return buf;
}
