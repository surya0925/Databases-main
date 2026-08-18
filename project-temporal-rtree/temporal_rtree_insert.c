/*
 * temporal_rtree_insert.c
 *
 * INSERT/UPDATE maintenance for the temporal_rtree access method.
 *
 * PostgreSQL invokes temporal_rtree_insert() whenever a tuple is added to, or
 * logically updated in, a table that owns a temporal_rtree index.  This file
 * contains the two write paths used by the access method:
 *
 *   1. Finite intervals:
 *        Intervals with a finite upper timestamp are inserted into a classic
 *        Guttman-style R-tree.  Internal entries store minimum bounding
 *        intervals; leaf entries store exact intervals and heap TIDs.
 *
 *   2. Current/open-ended intervals:
 *        Intervals whose upper timestamp is DT_NOEND/infinity are inserted
 *        into a separate B-tree-style structure ordered by start time.  This
 *        prevents open-ended tuples from stretching R-tree bounding intervals
 *        to infinity and making the R-tree ineffective for historical ranges.
 *
 * Finite R-tree insertion follows the standard Guttman algorithm:
 *
 *   I1. ChooseLeaf:  traverse root→leaf, at each level pick the child
 *                    whose MBR needs the least expansion to cover the
 *                    new entry.
 *
 *   I2. Insert:      add the new entry to the chosen leaf.
 *
 *   I3. SplitNode:   if the leaf overflows, split it into two nodes
 *                    using the quadratic split algorithm.
 *
 *   I4. AdjustTree:  propagate MBR changes (and possible splits) up
 *                    to the root.
 *
 *   I5. GrowTree:    if the root was split, create a new root.
 *
 * The current tuple B-tree uses the same page format as the R-tree, but its
 * keys represent start-time ranges in internal pages and exact intervals in
 * leaf pages.  It is intentionally local to this AM; it is not PostgreSQL's
 * built-in nbtree implementation.
 */

#include "postgres.h"
#include "access/generic_xlog.h"
#include "storage/bufmgr.h"
#include "utils/timestamp.h"

#include "temporal_rtree.h"

/* ----------------------------------------------------------------
 * Internal helpers
 * ---------------------------------------------------------------- */

/*
 * Read a page into a buffer (shared lock).
 * Caller is responsible for releasing.
 */
static Buffer
read_page(Relation index, BlockNumber blkno)
{
    Buffer buf = ReadBuffer(index, blkno);
    LockBuffer(buf, BUFFER_LOCK_SHARE);
    return buf;
}

/*
 * Read a page for modification (exclusive lock).
 */
static Buffer
read_page_exclusive(Relation index, BlockNumber blkno)
{
    Buffer buf = ReadBuffer(index, blkno);
    LockBuffer(buf, BUFFER_LOCK_EXCLUSIVE);
    return buf;
}

/*
 * The current/open-ended tuple index is a small B+tree stored inside the
 * same index relation.  Leaf entries are sorted by start time and point to
 * heap tuples.  Internal entries store the min/max start time covered by a
 * child page and point to that child.
 */
static TemporalKey
current_entry_range(TimestampTz start)
{
    TemporalKey range;

    range.lower = start;
    range.upper = start;
    return range;
}

static int
current_entry_cmp(const TRTreeEntry *a, const TRTreeEntry *b)
{
    if (a->key.lower < b->key.lower)
        return -1;
    if (a->key.lower > b->key.lower)
        return 1;

    /*
     * For equal lower bounds, keep internal child ranges ordered by their
     * upper bound.  Leaf entries may still tie; their heap TID order is not
     * important for correctness.
     */
    if (a->key.upper < b->key.upper)
        return -1;
    if (a->key.upper > b->key.upper)
        return 1;
    return 0;
}

static void
current_sort_entries(TRTreeEntry *entries, int n)
{
    int i;

    for (i = 1; i < n; i++)
    {
        TRTreeEntry cur = entries[i];
        int j = i - 1;

        while (j >= 0 && current_entry_cmp(&entries[j], &cur) > 0)
        {
            entries[j + 1] = entries[j];
            j--;
        }
        entries[j + 1] = cur;
    }
}

static TemporalKey
current_entries_range(TRTreeEntry *entries, int n)
{
    TemporalKey range;

    Assert(n > 0);
    range.lower = entries[0].key.lower;
    range.upper = entries[0].key.upper;

    for (int i = 1; i < n; i++)
    {
        if (entries[i].key.lower < range.lower)
            range.lower = entries[i].key.lower;
        if (entries[i].key.upper > range.upper)
            range.upper = entries[i].key.upper;
    }

    return range;
}

static TemporalKey
current_leaf_entries_range(TRTreeEntry *entries, int n)
{
    TemporalKey range;

    Assert(n > 0);
    range.lower = entries[0].key.lower;
    range.upper = entries[0].key.lower;

    for (int i = 1; i < n; i++)
    {
        if (entries[i].key.lower < range.lower)
            range.lower = entries[i].key.lower;
        if (entries[i].key.lower > range.upper)
            range.upper = entries[i].key.lower;
    }

    return range;
}

static TemporalKey
current_page_start_range(Page page)
{
    if (TRTreePageIsLeaf(page))
        return current_leaf_entries_range(TRTreePageGetEntries(page),
                                          TRTreePageNumEntries(page));
    return current_entries_range(TRTreePageGetEntries(page),
                                 TRTreePageNumEntries(page));
}

static bool
current_page_add_sorted(Page page, TRTreeEntry *entry)
{
    TRTreePageOpaque opaque = TRTreePageGetOpaque(page);
    TRTreeEntry     *entries = TRTreePageGetEntries(page);
    int              pos;

    if (opaque->num_entries >= TRTREE_MAX_ENTRIES)
        return false;

    pos = opaque->num_entries;
    while (pos > 0 && current_entry_cmp(&entries[pos - 1], entry) > 0)
    {
        entries[pos] = entries[pos - 1];
        pos--;
    }

    entries[pos] = *entry;
    opaque->num_entries++;
    ((PageHeader) page)->pd_lower = SizeOfPageHeaderData
        + opaque->num_entries * TRTreeEntrySize;

    return true;
}

static void
current_update_meta(Relation index,
                    BlockNumber rtree_root,
                    uint32 rtree_height,
                    double total_tuples,
                    BlockNumber current_root,
                    uint32 current_height,
                    double current_tuples)
{
    Buffer              buf;
    Page                page;
    TRTreeMetaPage      meta;
    GenericXLogState   *state;

    buf = ReadBuffer(index, TRTREE_METAPAGE);
    LockBuffer(buf, BUFFER_LOCK_EXCLUSIVE);

    state = GenericXLogStart(index);
    page = GenericXLogRegisterBuffer(state, buf, 0);
    meta = TRTreePageGetMeta(page);

    meta->root = rtree_root;
    meta->height = rtree_height;
    meta->num_tuples = total_tuples;
    meta->current_root = current_root;
    meta->current_height = current_height;
    meta->current_tuples = current_tuples;

    GenericXLogFinish(state);
    UnlockReleaseBuffer(buf);
}

static BlockNumber
current_choose_leaf(Relation index, const TemporalKey *newkey,
                    BlockNumber *path, int *path_len, uint32 tree_height)
{
    TRTreeMetaPageData meta = trtree_get_meta(index);
    BlockNumber current = meta.current_root;
    uint32 level = 0;

    *path_len = 0;

    while (level < tree_height)
    {
        Buffer buf = read_page(index, current);
        Page page = BufferGetPage(buf);
        TRTreeEntry *ents = TRTreePageGetEntries(page);
        int n = TRTreePageNumEntries(page);
        int best_i = n - 1;

        Assert(!TRTreePageIsLeaf(page));
        Assert(TRTreePageGetOpaque(page)->flags & TRTREE_PAGE_CURRENT);

        for (int i = 0; i < n; i++)
        {
            if (newkey->lower <= ents[i].key.upper)
            {
                best_i = i;
                break;
            }
        }

        path[(*path_len)++] = current;
        current = PtrToBlockNumber(&ents[best_i].ptr);

        UnlockReleaseBuffer(buf);
        level++;
    }

    return current;
}

static BlockNumber
current_split_page(Relation index,
                   Buffer left_buf,
                   TRTreeEntry *new_entry,
                   uint16 flags,
                   TemporalKey *left_range,
                   TemporalKey *right_range)
{
    Page left_page = BufferGetPage(left_buf);
    int n_orig = TRTreePageNumEntries(left_page);
    int n_total = n_orig + 1;
    int n_left = n_total / 2;
    int n_right = n_total - n_left;
    TRTreeEntry *all_entries;
    Buffer right_buf;
    BlockNumber right_blkno;
    GenericXLogState *state;
    Page new_left_page;
    Page right_page;

    all_entries = (TRTreeEntry *) palloc(n_total * TRTreeEntrySize);
    memcpy(all_entries, TRTreePageGetEntries(left_page),
           n_orig * TRTreeEntrySize);
    all_entries[n_orig] = *new_entry;
    current_sort_entries(all_entries, n_total);

    right_buf = trtree_allocate_page(index, flags | TRTREE_PAGE_CURRENT);
    right_blkno = BufferGetBlockNumber(right_buf);

    state = GenericXLogStart(index);
    new_left_page = GenericXLogRegisterBuffer(state, left_buf, 0);
    right_page = GenericXLogRegisterBuffer(state, right_buf,
                                           GENERIC_XLOG_FULL_IMAGE);

    trtree_init_page(new_left_page, flags | TRTREE_PAGE_CURRENT);
    for (int i = 0; i < n_left; i++)
        trtree_page_add_entry(new_left_page, &all_entries[i]);

    trtree_init_page(right_page, flags | TRTREE_PAGE_CURRENT);
    for (int i = 0; i < n_right; i++)
        trtree_page_add_entry(right_page, &all_entries[n_left + i]);

    GenericXLogFinish(state);
    UnlockReleaseBuffer(right_buf);

    if (flags & TRTREE_PAGE_LEAF)
    {
        *left_range = current_leaf_entries_range(all_entries, n_left);
        *right_range = current_leaf_entries_range(&all_entries[n_left], n_right);
    }
    else
    {
        *left_range = current_entries_range(all_entries, n_left);
        *right_range = current_entries_range(&all_entries[n_left], n_right);
    }

    pfree(all_entries);
    return right_blkno;
}

static bool
current_insert(Relation index, const TemporalKey *newkey,
               ItemPointer heap_tid, const TRTreeMetaPageData *meta)
{
    TRTreeEntry new_entry;
    BlockNumber *path;
    int path_len;
    BlockNumber leaf_blkno;
    Buffer leaf_buf;
    Page leaf_page;

    new_entry.key = *newkey;
    new_entry.ptr = *heap_tid;

    path = (BlockNumber *) palloc((meta->current_height + 2)
                                  * sizeof(BlockNumber));
    leaf_blkno = current_choose_leaf(index, newkey, path, &path_len,
                                     meta->current_height);

    leaf_buf = read_page_exclusive(index, leaf_blkno);
    leaf_page = BufferGetPage(leaf_buf);

    if (TRTreePageNumEntries(leaf_page) < TRTREE_MAX_ENTRIES)
    {
        TemporalKey child_range = current_entry_range(newkey->lower);
        BlockNumber child_blkno = leaf_blkno;
        GenericXLogState *state = GenericXLogStart(index);
        Page p = GenericXLogRegisterBuffer(state, leaf_buf, 0);

        current_page_add_sorted(p, &new_entry);
        child_range = current_page_start_range(p);
        GenericXLogFinish(state);
        UnlockReleaseBuffer(leaf_buf);

        for (int level = path_len - 1; level >= 0; level--)
        {
            Buffer parent_buf = read_page_exclusive(index, path[level]);
            Page parent_page = BufferGetPage(parent_buf);
            TRTreeEntry *ents = TRTreePageGetEntries(parent_page);
            int n = TRTreePageNumEntries(parent_page);
            bool changed = false;

            for (int i = 0; i < n; i++)
            {
                if (PtrToBlockNumber(&ents[i].ptr) == child_blkno)
                {
                    TemporalKey expanded = ents[i].key;
                    tkey_expand(&expanded, &child_range);

                    if (!tkey_equal(&expanded, &ents[i].key))
                    {
                        GenericXLogState *st = GenericXLogStart(index);
                        Page pp = GenericXLogRegisterBuffer(st, parent_buf, 0);
                        TRTreePageGetEntry(pp, i)->key = expanded;
                        GenericXLogFinish(st);
                        changed = true;
                        child_range = expanded;
                        child_blkno = path[level];
                    }
                    break;
                }
            }

            UnlockReleaseBuffer(parent_buf);
            if (!changed)
                break;
        }
    }
    else
    {
        TemporalKey left_range, right_range;
        BlockNumber left_blkno = leaf_blkno;
        BlockNumber right_blkno;
        int level = path_len - 1;

        right_blkno = current_split_page(index, leaf_buf, &new_entry,
                                         TRTREE_PAGE_LEAF,
                                         &left_range, &right_range);
        UnlockReleaseBuffer(leaf_buf);

        while (true)
        {
            Buffer parent_buf;
            Page parent_page;
            TRTreeEntry *ents;
            int n;
            TRTreeEntry right_entry;

            if (level < 0)
            {
                Buffer new_root_buf = trtree_allocate_page(index,
                                                           TRTREE_PAGE_CURRENT);
                BlockNumber new_root_blkno = BufferGetBlockNumber(new_root_buf);
                TRTreeEntry left_e, right_e;
                GenericXLogState *st;
                Page new_root;

                left_e.key = left_range;
                BlockNumberToPtr(left_blkno, &left_e.ptr);
                right_e.key = right_range;
                BlockNumberToPtr(right_blkno, &right_e.ptr);

                st = GenericXLogStart(index);
                new_root = GenericXLogRegisterBuffer(st, new_root_buf,
                                                     GENERIC_XLOG_FULL_IMAGE);
                trtree_init_page(new_root, TRTREE_PAGE_CURRENT);
                current_page_add_sorted(new_root, &left_e);
                current_page_add_sorted(new_root, &right_e);
                GenericXLogFinish(st);
                UnlockReleaseBuffer(new_root_buf);

                current_update_meta(index, meta->root, meta->height,
                                    meta->num_tuples + 1.0,
                                    new_root_blkno,
                                    meta->current_height + 1,
                                    meta->current_tuples + 1.0);
                pfree(path);
                return false;
            }

            parent_buf = read_page_exclusive(index, path[level]);
            parent_page = BufferGetPage(parent_buf);
            ents = TRTreePageGetEntries(parent_page);
            n = TRTreePageNumEntries(parent_page);

            for (int i = 0; i < n; i++)
            {
                if (PtrToBlockNumber(&ents[i].ptr) == left_blkno)
                {
                    GenericXLogState *st = GenericXLogStart(index);
                    Page pp = GenericXLogRegisterBuffer(st, parent_buf, 0);
                    TRTreePageGetEntry(pp, i)->key = left_range;
                    GenericXLogFinish(st);
                    break;
                }
            }

            right_entry.key = right_range;
            BlockNumberToPtr(right_blkno, &right_entry.ptr);

            if (TRTreePageNumEntries(parent_page) < TRTREE_MAX_ENTRIES)
            {
                TemporalKey combined = left_range;
                BlockNumber child = path[level];
                GenericXLogState *st = GenericXLogStart(index);
                Page pp = GenericXLogRegisterBuffer(st, parent_buf, 0);

                current_page_add_sorted(pp, &right_entry);
                tkey_expand(&combined, &right_range);
                GenericXLogFinish(st);
                UnlockReleaseBuffer(parent_buf);

                for (int l2 = level - 1; l2 >= 0; l2--)
                {
                    Buffer b = read_page_exclusive(index, path[l2]);
                    Page p = BufferGetPage(b);
                    TRTreeEntry *e = TRTreePageGetEntries(p);
                    int m = TRTreePageNumEntries(p);
                    bool upd = false;

                    for (int i = 0; i < m; i++)
                    {
                        if (PtrToBlockNumber(&e[i].ptr) == child)
                        {
                            TemporalKey expanded = e[i].key;
                            tkey_expand(&expanded, &combined);
                            if (!tkey_equal(&expanded, &e[i].key))
                            {
                                GenericXLogState *st2 = GenericXLogStart(index);
                                Page p2 = GenericXLogRegisterBuffer(st2, b, 0);
                                TRTreePageGetEntry(p2, i)->key = expanded;
                                GenericXLogFinish(st2);
                                combined = expanded;
                                child = path[l2];
                                upd = true;
                            }
                            break;
                        }
                    }

                    UnlockReleaseBuffer(b);
                    if (!upd)
                        break;
                }
                break;
            }
            else
            {
                TemporalKey new_left_range, new_right_range;
                BlockNumber new_right_blkno;

                new_right_blkno = current_split_page(index, parent_buf,
                                                     &right_entry, 0,
                                                     &new_left_range,
                                                     &new_right_range);
                UnlockReleaseBuffer(parent_buf);

                left_blkno = path[level];
                right_blkno = new_right_blkno;
                left_range = new_left_range;
                right_range = new_right_range;
                level--;
            }
        }
    }

    current_update_meta(index, meta->root, meta->height,
                        meta->num_tuples + 1.0,
                        meta->current_root, meta->current_height,
                        meta->current_tuples + 1.0);
    pfree(path);
    return false;
}

/* ----------------------------------------------------------------
 * choose_leaf
 *
 * Guttman I1: Starting from the root, descend the R-tree picking
 * at each level the child whose bounding interval requires the
 * LEAST EXPANSION to cover the new key.
 *
 * Returns the block number of the leaf page to insert into.
 * Also fills path[] with the block numbers traversed (for AdjustTree).
 *
 * path must be large enough for the tree height + 1.
 * ---------------------------------------------------------------- */
static BlockNumber
choose_leaf(Relation index, const TemporalKey *newkey,
            BlockNumber *path, int *path_len, uint32 tree_height)
{
    TRTreeMetaPageData meta = trtree_get_meta(index);
    BlockNumber     current  = meta.root;
    uint32          level    = 0;

    *path_len = 0;

    while (level < tree_height)
    {
        Buffer      buf  = read_page(index, current);
        Page        page = BufferGetPage(buf);
        TRTreeEntry *ents = TRTreePageGetEntries(page);
        int         n    = TRTreePageNumEntries(page);
        int         best_i = 0;
        double      best_penalty = 1e300;
        int         i;

        Assert(!TRTreePageIsLeaf(page));

        for (i = 0; i < n; i++)
        {
            double pen = tkey_penalty(&ents[i].key, newkey);
            if (pen < best_penalty ||
                (pen == best_penalty &&
                 tkey_length(&ents[i].key) < tkey_length(&ents[best_i].key)))
            {
                best_penalty = pen;
                best_i = i;
            }
        }

        path[(*path_len)++] = current;
        current = PtrToBlockNumber(&ents[best_i].ptr);

        UnlockReleaseBuffer(buf);
        level++;
    }

    return current;    /* leaf block */
}

/* ----------------------------------------------------------------
 * quadratic_picksplit
 *
 * Guttman quadratic split algorithm.
 *
 * Given n+1 entries (the original page entries + the one new entry
 * that caused overflow), partition them into two groups L and R such
 * that the total area of L's MBR + R's MBR is minimized (approximately).
 *
 * Algorithm:
 *   1. Pick seeds: the pair (i,j) with the most "wasted" space.
 *   2. Put seed i in L, seed j in R.
 *   3. For each remaining entry, assign it to whichever group needs
 *      less area expansion. Ties go to the smaller group.
 *
 * entries[0..n-1] are the entries to split.
 * left_out / right_out receive the two groups.
 * n_left / n_right receive the group sizes.
 * ---------------------------------------------------------------- */
static void
quadratic_picksplit(TRTreeEntry *entries, int n,
                    TRTreeEntry *left_out,  int *n_left,
                    TRTreeEntry *right_out, int *n_right)
{
    bool   *assigned = (bool *) palloc0(n * sizeof(bool));
    int     seed_l = 0, seed_r = 1;
    /* FIX: Initialize to a very low number so negative waste still updates seeds */
    double  max_waste = -1e99;
    TemporalKey mbr_l, mbr_r;
    int     i, j;

    /* Step 1: pick the two seeds with maximum wasted space */
    for (i = 0; i < n - 1; i++)
    {
        for (j = i + 1; j < n; j++)
        {
            TemporalKey combined = entries[i].key;
            double combined_len = tkey_length(&combined);
            double waste;

            tkey_expand(&combined, &entries[j].key);
            combined_len = tkey_length(&combined);
            waste = combined_len
                  - tkey_length(&entries[i].key)
                  - tkey_length(&entries[j].key);

            if (waste > max_waste)
            {
                max_waste = waste;
                seed_l = i;
                seed_r = j;
            }
        }
    }

    /* Assign seeds */
    *n_left  = 0;
    *n_right = 0;

    left_out[(*n_left)++]   = entries[seed_l];
    right_out[(*n_right)++] = entries[seed_r];
    assigned[seed_l] = true;
    assigned[seed_r] = true;

    mbr_l = entries[seed_l].key;
    mbr_r = entries[seed_r].key;

    /* Step 3: assign remaining entries */
    for (i = 0; i < n; i++)
    {
        int remaining;
        double pen_l;
        double pen_r;

        if (assigned[i])
            continue;

        /* Check if one group needs to be filled to meet minimum occupancy */
        remaining = n - i;   /* including this one */

        if (*n_left + remaining == TRTREE_MIN_ENTRIES)
        {
            /* Must put all remaining in left */
            left_out[(*n_left)++] = entries[i];
            tkey_expand(&mbr_l, &entries[i].key);
            assigned[i] = true;
            continue;
        }
        if (*n_right + remaining == TRTREE_MIN_ENTRIES)
        {
            /* Must put all remaining in right */
            right_out[(*n_right)++] = entries[i];
            tkey_expand(&mbr_r, &entries[i].key);
            assigned[i] = true;
            continue;
        }

        /* Normal case: assign to group needing least expansion */
        pen_l = tkey_penalty(&mbr_l, &entries[i].key);
        pen_r = tkey_penalty(&mbr_r, &entries[i].key);

        if (pen_l < pen_r ||
            (pen_l == pen_r && tkey_length(&mbr_l) < tkey_length(&mbr_r)) ||
            (pen_l == pen_r && tkey_length(&mbr_l) == tkey_length(&mbr_r)
             && *n_left <= *n_right))
        {
            left_out[(*n_left)++] = entries[i];
            tkey_expand(&mbr_l, &entries[i].key);
        }
        else
        {
            right_out[(*n_right)++] = entries[i];
            tkey_expand(&mbr_r, &entries[i].key);
        }

        assigned[i] = true;
    }

    pfree(assigned);
}

/* ----------------------------------------------------------------
 * split_leaf
 *
 * Split an overfull leaf page into two leaf pages.
 * Returns the block number of the newly-allocated right sibling.
 *
 * After the call:
 *   - The original page (left) has the left half of the split.
 *   - The new page (right) has the right half.
 *   - *right_mbr is the MBR of the new right page.
 *   - *left_mbr  is the MBR of the modified left page.
 * ---------------------------------------------------------------- */
static BlockNumber
split_leaf(Relation index,
           Buffer leaf_buf,
           TRTreeEntry *new_entry,
           TemporalKey *left_mbr,
           TemporalKey *right_mbr)
{
    Page            leaf_page  = BufferGetPage(leaf_buf);
    int             n_orig     = TRTreePageNumEntries(leaf_page);
    int             n_total    = n_orig + 1;
    TRTreeEntry    *all_entries = (TRTreeEntry *) palloc(
                                      n_total * TRTreeEntrySize);
    TRTreeEntry    *left_entries  = (TRTreeEntry *) palloc(
                                        n_total * TRTreeEntrySize);
    TRTreeEntry    *right_entries = (TRTreeEntry *) palloc(
                                        n_total * TRTreeEntrySize);
    int             n_left  = 0,
                    n_right = 0;
    Buffer          right_buf;
    BlockNumber     right_blkno;
    GenericXLogState *state;
    Page            new_leaf_page;
    Page            right_page;

    memcpy(all_entries,
           TRTreePageGetEntries(leaf_page),
           n_orig * TRTreeEntrySize);
    all_entries[n_orig] = *new_entry;

    /* Split */
    quadratic_picksplit(all_entries, n_total,
                        left_entries,  &n_left,
                        right_entries, &n_right);

    right_buf = trtree_allocate_page(index, TRTREE_PAGE_LEAF);
    right_blkno = BufferGetBlockNumber(right_buf);

    /* Write both pages under GenericXLog */
    state = GenericXLogStart(index);
    new_leaf_page = GenericXLogRegisterBuffer(state, leaf_buf, 0);
    right_page = GenericXLogRegisterBuffer(state, right_buf,
                                           GENERIC_XLOG_FULL_IMAGE);

    /* Rewrite the left (original) page */
    trtree_init_page(new_leaf_page, TRTREE_PAGE_LEAF);
    for (int i = 0; i < n_left; i++)
        trtree_page_add_entry(new_leaf_page, &left_entries[i]);

    /* Write right page */
    trtree_init_page(right_page, TRTREE_PAGE_LEAF);
    for (int i = 0; i < n_right; i++)
        trtree_page_add_entry(right_page, &right_entries[i]);

    GenericXLogFinish(state);
    UnlockReleaseBuffer(right_buf);

    /* Compute output MBRs */
    *left_mbr  = left_entries[0].key;
    for (int i = 1; i < n_left; i++)
        tkey_expand(left_mbr, &left_entries[i].key);

    *right_mbr = right_entries[0].key;
    for (int i = 1; i < n_right; i++)
        tkey_expand(right_mbr, &right_entries[i].key);

    pfree(all_entries);
    pfree(left_entries);
    pfree(right_entries);

    return right_blkno;
}

/* ----------------------------------------------------------------
 * split_internal
 *
 * Same as split_leaf but for an internal (non-leaf) page.
 * ---------------------------------------------------------------- */
static BlockNumber
split_internal(Relation index,
               Buffer node_buf,
               TRTreeEntry *new_entry,
               TemporalKey *left_mbr,
               TemporalKey *right_mbr)
{
    Page        node_page  = BufferGetPage(node_buf);
    int         n_orig     = TRTreePageNumEntries(node_page);
    int         n_total    = n_orig + 1;
    TRTreeEntry *all_entries = (TRTreeEntry *) palloc(
                                   n_total * TRTreeEntrySize);
    TRTreeEntry *left_entries  = (TRTreeEntry *) palloc(
                                     n_total * TRTreeEntrySize);
    TRTreeEntry *right_entries = (TRTreeEntry *) palloc(
                                     n_total * TRTreeEntrySize);
    int          n_left = 0, n_right = 0;
    Buffer       right_buf;
    BlockNumber  right_blkno;
    GenericXLogState *state;
    Page         new_node_page;
    Page         right_page;

    memcpy(all_entries,
           TRTreePageGetEntries(node_page),
           n_orig * TRTreeEntrySize);
    all_entries[n_orig] = *new_entry;

    quadratic_picksplit(all_entries, n_total,
                        left_entries,  &n_left,
                        right_entries, &n_right);

    right_buf = trtree_allocate_page(index, 0 /* internal page */);
    right_blkno = BufferGetBlockNumber(right_buf);

    state = GenericXLogStart(index);
    new_node_page = GenericXLogRegisterBuffer(state, node_buf, 0);
    right_page = GenericXLogRegisterBuffer(state, right_buf,
                                           GENERIC_XLOG_FULL_IMAGE);

    trtree_init_page(new_node_page, 0);
    for (int i = 0; i < n_left; i++)
        trtree_page_add_entry(new_node_page, &left_entries[i]);

    trtree_init_page(right_page, 0);
    for (int i = 0; i < n_right; i++)
        trtree_page_add_entry(right_page, &right_entries[i]);

    GenericXLogFinish(state);
    UnlockReleaseBuffer(right_buf);

    *left_mbr = left_entries[0].key;
    for (int i = 1; i < n_left; i++)
        tkey_expand(left_mbr, &left_entries[i].key);

    *right_mbr = right_entries[0].key;
    for (int i = 1; i < n_right; i++)
        tkey_expand(right_mbr, &right_entries[i].key);

    pfree(all_entries);
    pfree(left_entries);
    pfree(right_entries);

    return right_blkno;
}

/* ----------------------------------------------------------------
 * temporal_rtree_insert
 *
 * aminsert — top-level insert function called by the executor for
 * every INSERT / UPDATE on the indexed table.
 *
 * values[0] points to the temporal_interval key.  Finite intervals go to
 * the R-tree; intervals with upper = DT_NOEND go to the current tuple B-tree.
 * ---------------------------------------------------------------- */
bool
temporal_rtree_insert(Relation index,
                      Datum *values,
                      bool *isnull,
                      ItemPointer heap_tid,
                      Relation heap,
                      IndexUniqueCheck checkUnique,
                      bool indexUnchanged,
    IndexInfo *indexInfo)
{
    /* values[0] is a pointer to our 16-byte TemporalKey struct */
    TemporalKey *extracted_key = (TemporalKey *) DatumGetPointer(values[0]);
    TemporalKey          newkey;
    TRTreeMetaPageData  meta;
    TRTreeEntry         new_entry;
    BlockNumber        *path;
    int                 path_len;
    BlockNumber         leaf_blkno;
    Buffer              leaf_buf;
    Page                leaf_page;

    /* Skip NULL values */
    if (isnull[0])
        PG_RETURN_BOOL(false);

    newkey = *extracted_key;

    if (newkey.lower > newkey.upper)
        elog(ERROR, "temporal_rtree: start_time > end_time");

    /* Build the full entry */
    new_entry.key = newkey;
    new_entry.ptr = *heap_tid;

    meta = trtree_get_meta(index);

    if (newkey.upper == DT_NOEND)
        return current_insert(index, &newkey, heap_tid, &meta);

    /* Allocate path array — tree height + 2 is sufficient */
    path = (BlockNumber *) palloc((meta.height + 2) * sizeof(BlockNumber));

    /* ---- I1: Choose Leaf ---- */
    leaf_blkno = choose_leaf(index, &newkey, path, &path_len, meta.height);

    /* ---- I2: Insert into leaf ---- */
    leaf_buf  = read_page_exclusive(index, leaf_blkno);
    leaf_page = BufferGetPage(leaf_buf);

    if (TRTreePageNumEntries(leaf_page) < TRTREE_MAX_ENTRIES)
    {
        GenericXLogState *state = GenericXLogStart(index);
        Page p = GenericXLogRegisterBuffer(state, leaf_buf, 0);
        TemporalKey child_mbr;
        BlockNumber child_blkno;

        /* Page has room — simple insert */
        trtree_page_add_entry(p, &new_entry);
        GenericXLogFinish(state);
        UnlockReleaseBuffer(leaf_buf);

        /* ---- I4: AdjustTree — propagate MBR changes up ---- */
        /*
         * Walk back up the path.  For each ancestor, update the child
         * pointer's bounding interval to cover the (possibly expanded) leaf.
         * If no expansion needed, we can stop early.
         */
        child_mbr = newkey;
        child_blkno = leaf_blkno;

        /* FIX: Start at path_len - 2 (the actual parent) */
        for (int level = path_len - 1; level >= 0; level--)
        {
            Buffer      parent_buf  = read_page_exclusive(index, path[level]);
            Page        parent_page = BufferGetPage(parent_buf);
            TRTreeEntry *ents       = TRTreePageGetEntries(parent_page);
            int         n           = TRTreePageNumEntries(parent_page);
            bool        changed     = false;

            /* Find the entry pointing to child_blkno */
            for (int i = 0; i < n; i++)
            {
                if (PtrToBlockNumber(&ents[i].ptr) == child_blkno)
                {
                    TemporalKey old_mbr = ents[i].key;
                    TemporalKey expanded_mbr = old_mbr;
                    tkey_expand(&expanded_mbr, &child_mbr);

                    if (!tkey_equal(&expanded_mbr, &old_mbr))
                    {
                        /* REGISTER BEFORE MODIFYING */
                        GenericXLogState *st = GenericXLogStart(index);
                        Page pp = GenericXLogRegisterBuffer(st, parent_buf, 0);
                        
                        /* Modify the registered page pointer */
                        TRTreePageGetEntry(pp, i)->key = expanded_mbr;
                        
                        GenericXLogFinish(st);
                        
                        /* Explicitly mark dirty to ensure persistence */
                        MarkBufferDirty(parent_buf); 

                        changed = true;
                        child_mbr   = expanded_mbr;
                        child_blkno = path[level];
                    }
                    break;
                }
            }

            UnlockReleaseBuffer(parent_buf);

            if (!changed)
                break;  /* MBR did not grow — ancestors are fine */
        }
    }
    else
    {
        TemporalKey left_mbr, right_mbr;
        BlockNumber right_blkno;
        BlockNumber left_blkno;
        int level;

        /* ---- I3: Leaf is full — split it ---- */
        right_blkno = split_leaf(index, leaf_buf, &new_entry,
                                 &left_mbr, &right_mbr);
        UnlockReleaseBuffer(leaf_buf);

        /*
         * I4: Propagate the split upward.
         */
        left_blkno = leaf_blkno;
        /* FIX: Start at path_len - 2 (the actual parent) */
        level = path_len - 1;

        while (true)
        {
            Buffer parent_buf;
            Page parent_page;
            TRTreeEntry *ents;
            int n;
            TRTreeEntry right_entry;

            if (level < 0)
            {
                Buffer new_root_buf;
                BlockNumber new_root_blkno;
                TRTreeEntry left_e, right_e;
                GenericXLogState *st;
                Page new_root;

                /* We have reached the top (or the leaf itself was the root).
                 * I5: GrowTree — create a new root with two children.
                 */
                new_root_buf = trtree_allocate_page(index, 0); /* 0 = internal */
                new_root_blkno = BufferGetBlockNumber(new_root_buf);

                left_e.key = left_mbr;
                BlockNumberToPtr(left_blkno, &left_e.ptr);
                right_e.key = right_mbr;
                BlockNumberToPtr(right_blkno, &right_e.ptr);

                st = GenericXLogStart(index);
                new_root = GenericXLogRegisterBuffer(st, new_root_buf,
                                                     GENERIC_XLOG_FULL_IMAGE);
                trtree_init_page(new_root, 0);
                trtree_page_add_entry(new_root, &left_e);
                trtree_page_add_entry(new_root, &right_e);
                GenericXLogFinish(st);
                UnlockReleaseBuffer(new_root_buf);

                /* Update tuple count and height in meta */
                trtree_update_meta(index, new_root_blkno,
                                   meta.height + 1,
                                   meta.num_tuples + 1.0);
                pfree(path);
                PG_RETURN_BOOL(false);
            }

            parent_buf  = read_page_exclusive(index, path[level]);
            parent_page = BufferGetPage(parent_buf);
            ents = TRTreePageGetEntries(parent_page);
            n = TRTreePageNumEntries(parent_page);

            /* Update the existing entry for left child */
            for (int i = 0; i < n; i++)
            {
                if (PtrToBlockNumber(&ents[i].ptr) == left_blkno)
                {
                    GenericXLogState *st = GenericXLogStart(index);
                    Page pp = GenericXLogRegisterBuffer(st, parent_buf, 0);
                    TRTreePageGetEntry(pp, i)->key = left_mbr;
                    GenericXLogFinish(st);
                    MarkBufferDirty(parent_buf);
                    break;
                }
            }

            /* Build entry for right child */
            right_entry.key = right_mbr;
            BlockNumberToPtr(right_blkno, &right_entry.ptr);

            if (TRTreePageNumEntries(parent_page) < TRTREE_MAX_ENTRIES)
            {
                GenericXLogState *st = GenericXLogStart(index);
                Page pp = GenericXLogRegisterBuffer(st, parent_buf, 0);
                TemporalKey combined;
                BlockNumber child;

                /* Parent has room — insert right entry */
                trtree_page_add_entry(pp, &right_entry);
                GenericXLogFinish(st);
                UnlockReleaseBuffer(parent_buf);

                /* Update ancestor MBRs without split */
                combined = left_mbr;
                tkey_expand(&combined, &right_mbr);
                child = path[level];

                for (int l2 = level - 1; l2 >= 0; l2--)
                {
                    Buffer      b  = read_page_exclusive(index, path[l2]);
                    Page        p  = BufferGetPage(b);
                    TRTreeEntry *e = TRTreePageGetEntries(p);
                    int         m  = TRTreePageNumEntries(p);
                    bool        upd = false;

                    for (int i = 0; i < m; i++)
                    {
                        if (PtrToBlockNumber(&e[i].ptr) == child)
                        {
                            TemporalKey old = e[i].key;
                            TemporalKey expanded = old;
                            tkey_expand(&expanded, &combined);

                            if (!tkey_equal(&expanded, &old))
                            {
                                /* REGISTER BEFORE MODIFYING */
                                GenericXLogState *st2 = GenericXLogStart(index);
                                Page pp = GenericXLogRegisterBuffer(st2, b, 0);
                                
                                TRTreePageGetEntry(pp, i)->key = expanded;
                                
                                GenericXLogFinish(st2);
                                MarkBufferDirty(b);

                                combined = expanded;
                                child = path[l2];
                                upd = true;
                            }
                            break;
                        }
                    }
                    UnlockReleaseBuffer(b);
                    if (!upd) break;
                }
                break; /* done propagating */
            }
            else
            {
                /* Parent overflows too — split the parent */
                TemporalKey new_left_mbr, new_right_mbr;
                BlockNumber new_right_blkno;

                new_right_blkno = split_internal(index, parent_buf,
                                                 &right_entry,
                                                 &new_left_mbr,
                                                 &new_right_mbr);
                UnlockReleaseBuffer(parent_buf);

                left_blkno  = path[level];
                right_blkno = new_right_blkno;
                left_mbr    = new_left_mbr;
                right_mbr   = new_right_mbr;

                level--; /* Move up to the next ancestor */
            }
        }
    }

    /* Update tuple count in meta */
    trtree_update_meta(index, meta.root, meta.height,
                       meta.num_tuples + 1.0);

    pfree(path);
    PG_RETURN_BOOL(false);
}
