/*
 * temporal_rtree_cost.c
 *
 * Planner cost estimation for the temporal_rtree access method.
 *
 * PostgreSQL calls amcostestimate while planning a query to decide whether a
 * temporal_rtree scan is likely to be cheaper than alternatives such as a
 * sequential scan.  This estimator is intentionally conservative: it assumes a
 * fixed selectivity for temporal predicates, estimates startup cost from the
 * expected tree height, and estimates total cost from the fraction of index
 * pages likely to be visited.
 *
 * The estimate is not a replacement for real temporal statistics.  It is a
 * practical first-pass model that allows the planner to consider the index for
 * point and range predicates while avoiding overly optimistic plans.
 */

#include "postgres.h"
#include "fmgr.h"
#include "access/amapi.h"
#include "nodes/pathnodes.h"
#include "optimizer/cost.h"
#include "optimizer/pathnode.h"
#include "utils/selfuncs.h"
#include <math.h>

#include "temporal_rtree.h"

/* Default cost of a random page read (mirrors PG default for random_page_cost) */
#define TRTREE_PAGE_COST  4.0

void
temporal_rtree_costestimate(PlannerInfo *root,
                             IndexPath *path,
                             double loop_count,
                             Cost *indexStartupCost,
                             Cost *indexTotalCost,
                             Selectivity *indexSelectivity,
                             double *indexCorrelation,
                             double *indexPages)
{
    IndexOptInfo *index = path->indexinfo;
    GenericCosts  costs;
    double        num_tuples;
    double        tree_height;
    double        num_index_pages;

    MemSet(&costs, 0, sizeof(costs));

    /* Conservative 10% selectivity for temporal range queries */
    costs.indexSelectivity = 0.10;

    /* R-tree height ~ log_M(N) */
    num_tuples      = Max(index->rel->tuples, 1.0);
    tree_height     = ceil(log(num_tuples) /
                           log(Max(TRTREE_MAX_ENTRIES, 2)));
    num_index_pages = Max(index->pages, 1.0);

    costs.indexStartupCost = tree_height * TRTREE_PAGE_COST;
    costs.indexTotalCost   = costs.indexStartupCost
                           + costs.indexSelectivity
                           * num_index_pages * TRTREE_PAGE_COST;
    costs.indexCorrelation = 0.0;
    costs.numIndexPages    = costs.indexSelectivity * num_index_pages;

    /* PG 16: exactly 4 arguments */
    genericcostestimate(root, path, loop_count, &costs);

    *indexStartupCost = costs.indexStartupCost;
    *indexTotalCost   = costs.indexTotalCost;
    *indexSelectivity = costs.indexSelectivity;
    *indexCorrelation = costs.indexCorrelation;
    *indexPages       = costs.numIndexPages;
}

bool
temporal_rtree_validate(Oid opclassoid)
{
    return true;
}
