/*
 * temporal_rtree.h
 *
 * Central definitions for the temporal_rtree PostgreSQL access method.
 *
 * This header is shared by every implementation unit in the extension.  It
 * defines the on-disk page format, the in-memory scan/build state, strategy
 * numbers used by the SQL operator class, and the small interval predicates
 * that both insertion and scanning depend on.
 *
 * Index organization:
 *
 *   block 0: metapage
 *       Stores versioning, tuple counts, and root pointers.
 *
 *   block 1+: finite-interval R-tree
 *       Stores intervals whose upper bound is finite.  Internal entries hold
 *       minimum bounding intervals; leaf entries hold exact intervals and heap
 *       TIDs.
 *
 *   current tuple tree:
 *       Stores intervals whose upper bound is PostgreSQL infinity
 *       (DT_NOEND).  These entries are placed in a separate B-tree-style
 *       structure ordered by start time so that open-ended/current tuples do
 *       not distort R-tree bounding boxes.
 *
 * PostgreSQL calls into this access method through the callbacks registered
 * in temporal_rtree.c.  The structures and predicates below are therefore the
 * contract between build, insert, scan, vacuum, and planner-cost code.
 */

#ifndef TEMPORAL_RTREE_H
#define TEMPORAL_RTREE_H

#include "postgres.h"
#include "access/amapi.h"
#include "access/generic_xlog.h"
#include "access/reloptions.h"
#include "catalog/index.h"
#include "nodes/execnodes.h"
#include "nodes/pathnodes.h"
#include "optimizer/cost.h"
#include "optimizer/pathnode.h"
#include "storage/bufmgr.h"
#include "storage/indexfsm.h"
#include "storage/lmgr.h"
#include "utils/timestamp.h"
#include "utils/rel.h"

/* ================================================================
 * CONSTANTS
 * ================================================================ */

#define TRTREE_MAGIC        0x54524545      /* "TREE" */
#define TRTREE_VERSION      1

/* Page numbers */
#define TRTREE_METAPAGE     0               /* page 0 is always meta */
#define TRTREE_ROOTPAGE     1               /* page 1 is always root */
#define TRTREE_CURRENT_ROOTPAGE 2           /* page 2 is root for open-ended tuples */

/* Maximum entries per page — tune based on your block_size (8192 default) */
#define TRTREE_MAX_ENTRIES  ((BLCKSZ - SizeOfPageHeaderData - sizeof(TRTreePageOpaqueData)) \
                             / sizeof(TRTreeEntry))

/* Minimum fill before split is triggered (Guttman: m = 40% of M) */
#define TRTREE_MIN_ENTRIES  (TRTREE_MAX_ENTRIES * 2 / 5)

/* Strategy numbers — must match SQL operator class */
#define TRTREE_STRAT_OVERLAPS   1   /* && : intervals overlap */
#define TRTREE_STRAT_CONTAINS   2   /* @> : index entry contains query */
#define TRTREE_STRAT_CONTAINED  3   /* <@ : index entry is contained by query */
#define TRTREE_STRAT_EQUAL      4   /* =  : exact match */

/* Page type flags stored in opaque area */
#define TRTREE_PAGE_LEAF        (1 << 0)
#define TRTREE_PAGE_META        (1 << 1)
#define TRTREE_PAGE_DELETED     (1 << 2)
#define TRTREE_PAGE_CURRENT     (1 << 3)    /* separate B-tree for upper = infinity */

/* ================================================================
 * ON-DISK STRUCTURES
 * ================================================================ */

/*
 * TemporalKey — the core bounding interval.
 * At leaf level: exact [start_time, end_time) of the row.
 * At internal level: MBR (minimum bounding interval) of all children.
 *
 * We use TimestampTz so infinity is naturally supported via
 * DT_NOEND (PostgreSQL's +infinity for timestamps).
 */
typedef struct TemporalKey
{
    TimestampTz lower;      /* start_time  (inclusive) */
    TimestampTz upper;      /* end_time    (exclusive) */
} TemporalKey;

#define TemporalKeySize     sizeof(TemporalKey)

/*
 * TRTreeEntry — one slot on a page.
 *
 * On LEAF pages:   key = exact interval,  ptr = heap TID of the row
 * On INTERNAL pages: key = MBR of subtree, ptr = block number of child page
 */
typedef struct TRTreeEntry
{
    TemporalKey     key;        /* bounding interval (or exact interval at leaf) */
    ItemPointerData ptr;        /* heap TID (leaf) or child block# packed in TID */
} TRTreeEntry;

#define TRTreeEntrySize     sizeof(TRTreeEntry)

/* Helpers to pack/unpack block numbers into ItemPointer for internal nodes */
#define BlockNumberToPtr(blk, iptr) \
    do { \
        ItemPointerSetBlockNumber((iptr), (blk)); \
        ItemPointerSetOffsetNumber((iptr), 1); \
    } while (0)

#define PtrToBlockNumber(iptr) \
    ItemPointerGetBlockNumber(iptr)

/*
 * TRTreePageOpaqueData — stored in the "special" area at the end of each page.
 * PostgreSQL reserves this area for the AM's own bookkeeping.
 */
typedef struct TRTreePageOpaqueData
{
    BlockNumber     right_sibling;  /* for leaf-level linked list (future use) */
    uint16          flags;          /* TRTREE_PAGE_LEAF etc. */
    uint16          num_entries;    /* number of live entries on this page */
    uint16          free_end;       /* offset to end of free space */
} TRTreePageOpaqueData;

typedef TRTreePageOpaqueData *TRTreePageOpaque;

#define TRTreePageGetOpaque(page) \
    ((TRTreePageOpaque) PageGetSpecialPointer(page))

#define TRTreePageIsLeaf(page) \
    (TRTreePageGetOpaque(page)->flags & TRTREE_PAGE_LEAF)

#define TRTreePageNumEntries(page) \
    (TRTreePageGetOpaque(page)->num_entries)

/* Access the entry array starting right after the page header */
#define TRTreePageGetEntries(page) \
    ((TRTreeEntry *) (((char *)(page)) + SizeOfPageHeaderData))

#define TRTreePageGetEntry(page, i) \
    (&TRTreePageGetEntries(page)[i])

/*
 * TRTreeMetaPageData — lives on TRTREE_METAPAGE (block 0).
 */
typedef struct TRTreeMetaPageData
{
    uint32          magic;          /* TRTREE_MAGIC */
    uint32          version;        /* TRTREE_VERSION */
    BlockNumber     root;           /* current root block (may change on height++) */
    uint32          height;         /* tree height: 0 = root is leaf */
    double          num_tuples;     /* approximate tuple count */
    BlockNumber     current_root;   /* B-tree root for tuples with upper = infinity */
    uint32          current_height; /* B-tree height: 0 = root is leaf */
    double          current_tuples; /* approximate current/open-ended tuple count */
} TRTreeMetaPageData;

typedef TRTreeMetaPageData *TRTreeMetaPage;

#define TRTreePageGetMeta(page) \
    ((TRTreeMetaPage) PageGetContents(page))

/* ================================================================
 * IN-MEMORY SCAN STATE
 * ================================================================ */

/*
 * One entry in the DFS stack used by amgettuple.
 * We traverse the R-tree depth-first, pushing promising children.
 */
typedef struct TRTreeStackEntry
{
    BlockNumber     blkno;          /* page to visit */
    int             offset;         /* next entry index to examine on that page */
} TRTreeStackEntry;

#define TRTREE_STACK_INIT_SIZE  32

/*
 * TRTreeScanState — hung off IndexScanDesc->opaque during a scan.
 */
typedef struct TRTreeScanState
{
    TemporalKey     query;          /* the search interval */
    StrategyNumber  strategy;       /* which operator is being used */

    /* DFS stack */
    TRTreeStackEntry   *stack;
    int                 stack_top;      /* index of next free slot */
    int                 stack_size;     /* allocated size */

    /* Current leaf page being iterated */
    Buffer              current_buf;
    int                 current_offset; /* next entry to check on current leaf */

    bool                first_call;
} TRTreeScanState;

/* ================================================================
 * IN-MEMORY BUILD STATE
 * ================================================================ */

typedef struct TRTreeBuildState
{
    double          heap_tuples;
    double          index_tuples;
    Relation        index;
} TRTreeBuildState;

/* ================================================================
 * KEY PREDICATES
 * ================================================================ */

static inline bool
tkey_overlaps(const TemporalKey *a, const TemporalKey *b)
{
    /* [a.lo, a.hi) overlaps [b.lo, b.hi) iff a.lo < b.hi && b.lo < a.hi */
    return (a->lower < b->upper && b->lower < a->upper);
}

static inline bool
tkey_contains(const TemporalKey *outer, const TemporalKey *inner)
{
    /* outer contains inner */
    return (outer->lower <= inner->lower && outer->upper >= inner->upper);
}

static inline bool
tkey_equal(const TemporalKey *a, const TemporalKey *b)
{
    return (a->lower == b->lower && a->upper == b->upper);
}

/* Length of interval in microseconds (TimestampTz is microseconds since epoch) */
static inline double
tkey_length(const TemporalKey *k)
{
    if (k->upper == DT_NOEND)
        return (double) INT64_MAX;   /* infinity — treat as very large */
    return (double)(k->upper - k->lower);
}

/* Expand key 'a' to also cover 'b' (in-place union) */
static inline void
tkey_expand(TemporalKey *a, const TemporalKey *b)
{
    if (b->lower < a->lower) a->lower = b->lower;
    if (b->upper > a->upper) a->upper = b->upper;
}

/* Penalty: extra length needed to expand 'orig' to cover 'newkey' */
static inline double
tkey_penalty(const TemporalKey *orig, const TemporalKey *newkey)
{
    TimestampTz new_lower = Min(orig->lower, newkey->lower);
    TimestampTz new_upper = (orig->upper == DT_NOEND || newkey->upper == DT_NOEND)
                            ? DT_NOEND
                            : Max(orig->upper, newkey->upper);

    double orig_len = tkey_length(orig);
    double new_len;

    if (new_upper == DT_NOEND)
        new_len = (double) INT64_MAX;
    else
        new_len = (double)(new_upper - new_lower);

    return (new_len > orig_len) ? (new_len - orig_len) : 0.0;
}

/* Does query key match indexed key given strategy? */
static inline bool
tkey_matches(const TemporalKey *indexed, const TemporalKey *query,
             StrategyNumber strategy)
{
    if (strategy == 0)
        return true;
    switch (strategy)
    {
        case TRTREE_STRAT_OVERLAPS:
            return tkey_overlaps(indexed, query);
        case TRTREE_STRAT_CONTAINS:
            return tkey_contains(indexed, query);
        case TRTREE_STRAT_CONTAINED:
            return tkey_contains(query, indexed);
        case TRTREE_STRAT_EQUAL:
            return tkey_equal(indexed, query);
        default:
            elog(ERROR, "temporal_rtree: unknown strategy %d", strategy);
            return false;
    }
}

/*
 * For internal (non-leaf) nodes we use the MBR conservatively:
 * if the MBR could possibly contain a match, we descend into the child.
 */
static inline bool
tkey_mbr_might_match(const TemporalKey *mbr, const TemporalKey *query,
                     StrategyNumber strategy)
{

    if (strategy == 0)
        return true;
    switch (strategy)
    {
        case TRTREE_STRAT_OVERLAPS:
            /* If MBR overlaps query, children might overlap query */
            return tkey_overlaps(mbr, query);
        case TRTREE_STRAT_CONTAINS:
            /* Children can contain query only if MBR contains query */
            return tkey_contains(mbr, query);
        case TRTREE_STRAT_CONTAINED:
            /* Children might be contained by query if MBR overlaps query */
            return tkey_overlaps(mbr, query);
        case TRTREE_STRAT_EQUAL:
            /* Descend if MBR overlaps query */
            return tkey_overlaps(mbr, query);
        default:
            return true;    /* conservative: always descend */
    }
}

/* ================================================================
 * FUNCTION DECLARATIONS
 * ================================================================ */

/* temporal_rtree.c — AM handler */
extern Datum temporal_rtree_handler(PG_FUNCTION_ARGS);

/* temporal_rtree_page.c — page management */
extern void trtree_init_metapage(Relation index);
extern void trtree_init_page(Page page, uint16 flags);
extern TRTreeMetaPageData trtree_get_meta(Relation index);
extern void trtree_update_meta(Relation index, BlockNumber root,
                               uint32 height, double num_tuples);
extern bool trtree_page_add_entry(Page page, TRTreeEntry *entry);
extern void trtree_page_delete_entry(Page page, int offset);
extern Buffer trtree_allocate_page(Relation index, uint16 flags);

/* temporal_rtree_build.c */
extern IndexBuildResult *temporal_rtree_build(Relation heap, Relation index,
                                              IndexInfo *indexInfo);
extern void temporal_rtree_buildempty(Relation index);

/* temporal_rtree_insert.c */
extern bool temporal_rtree_insert(Relation index, Datum *values, bool *isnull,
                                  ItemPointer heap_tid, Relation heap,
                                  IndexUniqueCheck checkUnique,
                                  bool indexUnchanged,
                                  IndexInfo *indexInfo);

/* temporal_rtree_scan.c */
extern IndexScanDesc temporal_rtree_beginscan(Relation index, int nkeys,
                                              int norderbys);
extern void temporal_rtree_rescan(IndexScanDesc scan, ScanKey keys,
                                  int nkeys, ScanKey orderbys, int norderbys);
extern bool temporal_rtree_gettuple(IndexScanDesc scan, ScanDirection dir);
extern void temporal_rtree_endscan(IndexScanDesc scan);

/* temporal_rtree_vacuum.c */
extern IndexBulkDeleteResult *temporal_rtree_bulkdelete(
    IndexVacuumInfo *info, IndexBulkDeleteResult *stats,
    IndexBulkDeleteCallback callback, void *callback_state);
extern IndexBulkDeleteResult *temporal_rtree_vacuumcleanup(
    IndexVacuumInfo *info, IndexBulkDeleteResult *stats);

/* temporal_rtree_cost.c */
extern void temporal_rtree_costestimate(PlannerInfo *root,
                                        IndexPath *path,
                                        double loop_count,
                                        Cost *indexStartupCost,
                                        Cost *indexTotalCost,
                                        Selectivity *indexSelectivity,
                                        double *indexCorrelation,
                                        double *indexPages);

extern bool temporal_rtree_validate(Oid opclassoid);

#endif /* TEMPORAL_RTREE_H */
