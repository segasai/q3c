/*
       Copyright (C) 2004-2026 Sergey Koposov

    This file is part of Q3C.  See COPYING for the licence (GPL v2 or later).

    Planner integration for Q3C (3.x).

    In 2.x the region predicates (q3c_join, q3c_radial_query, ...) were SQL
    functions that the planner inlined into an OR of up to 100 btree range
    clauses, a distance filter and a dummy selectivity operator.  The planner
    then estimated every piece separately and multiplied the guesses, could
    only reach the index through a BitmapOr, and fell back to evaluating the
    SQL body per row whenever inlining was not possible.

    Here every predicate is a single opaque C function that

      * evaluates exactly the same condition as the 2.x SQL body
        (ipix of the data point inside the region's ipix ranges AND the exact
        geometric test), so results are unchanged;
      * carries a planner support function (q3c_support) that returns one
        density-aware selectivity for the whole predicate;
      * is reached through an extension-owned access path, the
        "Q3C Range Scan" custom scan, which drives the ordinary btree index on
        q3c_ang2ipix(ra, dec) with one range scan per merged ipix range.  The
        ranges are computed at execution time, so the node works with
        constants, query parameters and outer-row values alike; it is offered
        as a parameterized path for joins, on whichever side of q3c_join has
        an index.
 */

#include "postgres.h"

#include <math.h>

#include "access/genam.h"
#include "access/relscan.h"
#include "access/skey.h"
#include "access/stratnum.h"
#include "access/table.h"
#include "access/tableam.h"
#include "catalog/pg_am.h"
#include "catalog/pg_statistic.h"
#include "catalog/pg_type.h"
#include "commands/explain.h"
#if PG_VERSION_NUM >= 180000
#include "commands/explain_format.h"
#endif
#include "executor/executor.h"
#include "fmgr.h"
#include "miscadmin.h"
#include "nodes/extensible.h"
#include "nodes/makefuncs.h"
#include "nodes/nodeFuncs.h"
#include "nodes/pathnodes.h"
#include "nodes/supportnodes.h"
#include "optimizer/clauses.h"
#include "optimizer/cost.h"
#include "optimizer/optimizer.h"
#include "optimizer/pathnode.h"
#include "optimizer/paths.h"
#include "optimizer/restrictinfo.h"
#include "parser/parsetree.h"
#include "utils/acl.h"
#include "utils/array.h"
#include "utils/builtins.h"
#include "utils/fmgroids.h"
#include "utils/geo_decls.h"
#include "utils/guc.h"
#include "utils/lsyscache.h"
#include "utils/rel.h"
#include "utils/selfuncs.h"
#include "utils/spccache.h"
#include "utils/syscache.h"

#include "common.h"
#include "q3c_pg.h"

extern struct q3c_prm hprm;

#define Q3C_SKY_SR (4.0 * M_PI)
#define Q3C_SCAN_NAME "Q3C Range Scan"

void _PG_init(void);

/* ------------------------------------------------------------------------
 * GUCs
 * ------------------------------------------------------------------------ */
static bool q3c_enable_rangescan = true;
static double q3c_default_radius = 0.1;            /* degrees: region size unknown at plan time */
static double q3c_default_join_radius = 1.0 / 3600; /* degrees: join radius unknown at plan time */

/* ------------------------------------------------------------------------
 * Predicate catalogue
 * ------------------------------------------------------------------------ */
typedef enum
{
    Q3CK_NONE = 0,
    Q3CK_CONE,    /* q3c_radial_query: radial ranges, half-open        */
    Q3CK_ELLIPSE, /* q3c_ellipse_query: ellipse ranges, half-open      */
    Q3CK_POLY,    /* q3c_poly_query: polygon ranges, half-open         */
    Q3CK_JOIN,    /* q3c_join: nearby circle ranges, inclusive         */
    Q3CK_EJOIN,   /* q3c_ellipse_join: nearby ellipse ranges, inclusive */
    Q3CK_PMJOIN   /* q3c_join_pm: nearby pm-circle ranges, inclusive   */
} Q3CKind;

static const char *const q3c_kind_names[] = {"", "circle", "ellipse", "polygon", "circle (join)",
                                             "ellipse (join)", "circle with proper motion (join)"};

/* Number of region arguments per kind, in the order the range code wants */
static int q3c_region_nargs(int kind)
{
    switch (kind)
    {
    case Q3CK_CONE:
    case Q3CK_JOIN:
        return 3; /* ra, dec, radius */
    case Q3CK_ELLIPSE:
    case Q3CK_EJOIN:
        return 5; /* ra, dec, semi-major axis, axis ratio, PA */
    case Q3CK_POLY:
        return 1; /* polygon */
    case Q3CK_PMJOIN:
        return 7; /* ra, dec, pmra, pmdec, cosdec, max_epoch_delta, radius */
    default:
        return 0;
    }
}

typedef struct
{
    const char *name;
    int nargs;
    Q3CKind kind;
    int dra, ddec; /* data (indexed) coordinate arguments */
    int reg[7];    /* region arguments */
    /* q3c_join is symmetric: the other pair may be the indexed one */
    int alt_dra, alt_ddec;
    int alt_reg[3];
} Q3CFuncSpec;

static const Q3CFuncSpec q3c_specs[] = {
    {"q3c_radial_query", 5, Q3CK_CONE, 0, 1, {2, 3, 4}, -1, -1, {0}},
    {"q3c_ellipse_query", 7, Q3CK_ELLIPSE, 0, 1, {2, 3, 4, 5, 6}, -1, -1, {0}},
    {"q3c_poly_query", 3, Q3CK_POLY, 0, 1, {2}, -1, -1, {0}},
    {"q3c_join", 5, Q3CK_JOIN, 2, 3, {0, 1, 4}, 0, 1, {2, 3, 4}},
    {"q3c_ellipse_join", 7, Q3CK_EJOIN, 2, 3, {0, 1, 4, 5, 6}, -1, -1, {0}},
    {"q3c_join_pm", 11, Q3CK_PMJOIN, 6, 7, {0, 1, 2, 3, 4, 9, 10}, -1, -1, {0}},
};

static Oid q3c_support_oid = InvalidOid;
static Oid q3c_namespace = InvalidOid;

#define Q3C_CLASS_CACHE 32
static struct
{
    Oid fn;
    const Q3CFuncSpec *spec;
} q3c_class_cache[Q3C_CLASS_CACHE];
static int q3c_n_class_cache = 0;

static void q3c_note_support_oid(Oid self)
{
    if (self != q3c_support_oid)
    {
        q3c_support_oid = self;
        q3c_namespace = get_func_namespace(self);
        q3c_n_class_cache = 0;
    }
}

/* Is funcid one of our region predicates?  Recognised by carrying our support
 * function, so it works whatever schema the extension lives in. */
static const Q3CFuncSpec *q3c_classify(Oid funcid)
{
    int i;
    const Q3CFuncSpec *spec = NULL;
    char *name;
    int nargs;

    if (!OidIsValid(q3c_support_oid))
        return NULL;
    for (i = 0; i < q3c_n_class_cache; i++)
        if (q3c_class_cache[i].fn == funcid)
            return q3c_class_cache[i].spec;
    if (get_func_support(funcid) != q3c_support_oid)
        return NULL;
    name = get_func_name(funcid);
    nargs = get_func_nargs(funcid);
    for (i = 0; i < lengthof(q3c_specs); i++)
        if (strcmp(name, q3c_specs[i].name) == 0 && nargs == q3c_specs[i].nargs)
            spec = &q3c_specs[i];
    if (spec && q3c_n_class_cache < Q3C_CLASS_CACHE)
    {
        q3c_class_cache[q3c_n_class_cache].fn = funcid;
        q3c_class_cache[q3c_n_class_cache].spec = spec;
        q3c_n_class_cache++;
    }
    return spec;
}

static bool q3c_is_ang2ipix(Oid funcid)
{
    char *name;
    if (!OidIsValid(q3c_namespace) || get_func_namespace(funcid) != q3c_namespace)
        return false;
    name = get_func_name(funcid);
    return name != NULL && strcmp(name, "q3c_ang2ipix") == 0;
}

/* ------------------------------------------------------------------------
 * ipix range sets
 * ------------------------------------------------------------------------ */
typedef struct
{
    int64 lo, hi; /* inclusive */
    bool full;    /* pixel fully inside the region */
} Q3CRange;

typedef struct
{
    int n, cap;
    Q3CRange *r;
} Q3CRangeSet;

static void rs_init(Q3CRangeSet *rs, int cap)
{
    rs->n = 0;
    rs->cap = cap;
    rs->r = cap > 0 ? palloc(sizeof(Q3CRange) * cap) : NULL;
}

static void rs_add(Q3CRangeSet *rs, int64 lo, int64 hi, bool full)
{
    if (lo > hi)
        return;
    if (rs->n == rs->cap)
    {
        rs->cap = rs->cap ? rs->cap * 2 : 64;
        rs->r = rs->r ? repalloc(rs->r, sizeof(Q3CRange) * rs->cap) : palloc(sizeof(Q3CRange) * rs->cap);
    }
    rs->r[rs->n].lo = lo;
    rs->r[rs->n].hi = hi;
    rs->r[rs->n].full = full;
    rs->n++;
}

static int rs_cmp(const void *a, const void *b)
{
    int64 x = ((const Q3CRange *)a)->lo, y = ((const Q3CRange *)b)->lo;
    return (x < y) ? -1 : ((x > y) ? 1 : 0);
}

/* sort and merge overlapping or adjacent ranges */
static void rs_normalize(Q3CRangeSet *rs)
{
    int i, j = 0;
    if (rs->n <= 1)
        return;
    qsort(rs->r, rs->n, sizeof(Q3CRange), rs_cmp);
    for (i = 1; i < rs->n; i++)
    {
        if (rs->r[i].lo - 1 <= rs->r[j].hi)
        {
            if (rs->r[i].hi > rs->r[j].hi)
                rs->r[j].hi = rs->r[i].hi;
            rs->r[j].full = rs->r[j].full && rs->r[i].full;
        }
        else
            rs->r[++j] = rs->r[i];
    }
    rs->n = j + 1;
}

static bool rs_contains(const Q3CRangeSet *rs, int64 x)
{
    int lo = 0, hi = rs->n - 1;
    while (lo <= hi)
    {
        int mid = (lo + hi) / 2;
        if (x < rs->r[mid].lo)
            hi = mid - 1;
        else if (x > rs->r[mid].hi)
            lo = mid + 1;
        else
            return true;
    }
    return false;
}

/* [lo,hi) pairs as produced by the radial/ellipse/polygon range code */
static void rs_add_halfopen(Q3CRangeSet *rs, const q3c_ipix_t *arr, int npairs, bool full)
{
    int i;
    for (i = 0; i < npairs; i++)
        if (arr[2 * i] < arr[2 * i + 1])
            rs_add(rs, arr[2 * i], arr[2 * i + 1] - 1, full);
}

/* [lo,hi] pairs as produced by q3c_get_nearby */
static void rs_add_inclusive(Q3CRangeSet *rs, const q3c_ipix_t *arr, int npairs)
{
    int i;
    for (i = 0; i < npairs; i++)
        rs_add(rs, arr[2 * i], arr[2 * i + 1], false);
}

static double q3c_pm_search_radius(double dec, double pmra, double pmdec, bool cosdec, double max_epoch_delta,
                                   double radius)
{
    double pmra1 = cosdec ? pmra : pmra * cos(Q3C_DEGRA * dec);
    return sqrt(pmra1 * pmra1 + pmdec * pmdec) / 3600000 * max_epoch_delta + radius;
}

static void q3c_poly_ranges(const q3c_poly *poly, Q3CRangeSet *rs)
{
    q3c_ipix_t fulls[2 * Q3C_NFULLS], partials[2 * Q3C_NPARTIALS];
    q3c_prepared_poly *prepared = palloc(sizeof(q3c_prepared_poly));

    prepare_poly_or_error(poly, prepared);
    if (q3c_poly_query(&hprm, prepared, fulls, partials))
        elog(ERROR, "q3c_poly_query: too many ipix ranges. This is a bug in q3c, please report it");
    pfree(prepared);
    rs_add_halfopen(rs, fulls, Q3C_NFULLS, true);
    rs_add_halfopen(rs, partials, Q3C_NPARTIALS, false);
}

static void q3c_poly_from_datum(Datum d, int polyflag, q3c_poly *poly)
{
    if (polyflag)
        convert_pgpoly2poly(DatumGetPolygonP(d), poly);
    else
        convert_pgarray2poly(DatumGetArrayTypeP(d), poly);
}

/*
 * Append the ipix ranges of one region to rs (not normalized).  The input
 * handling replicates the 2.x *_it functions exactly: non-finite centres or
 * sizes give no ranges, the same errors are raised for the same inputs.
 */
static void q3c_region_ranges(int kind, int flag, const Datum *v, const bool *isnull, Q3CRangeSet *rs)
{
    q3c_ipix_t fulls[2 * Q3C_NFULLS], partials[2 * Q3C_NPARTIALS], nb[Q3C_NNEARBY];
    int i;
    int nargs = q3c_region_nargs(kind);

    switch (kind)
    {
    case Q3CK_CONE:
    case Q3CK_ELLIPSE: {
        double ra, dec, rad;
        for (i = 0; i < nargs; i++)
            if (isnull[i])
                return;
        ra = DatumGetFloat8(v[0]);
        dec = DatumGetFloat8(v[1]);
        rad = DatumGetFloat8(v[2]);
        if (!isfinite(ra) || !isfinite(dec) || !isfinite(rad))
            return;
        if (kind == Q3CK_ELLIPSE && (!isfinite(DatumGetFloat8(v[3])) || !isfinite(DatumGetFloat8(v[4]))))
            return;
        ra = UNWRAP_RA(ra);
        if (fabs(dec) > 90)
            elog(ERROR, "The absolute value of declination > 90!");
        if (kind == Q3CK_CONE)
        {
            if (q3c_radial_query(&hprm, ra, dec, rad, fulls, partials))
                elog(ERROR, "q3c_radial_query: too many ipix ranges. This is a bug in q3c, please report it");
        }
        else
        {
            double ar = DatumGetFloat8(v[3]);
            if (q3c_ellipse_query(&hprm, ra, dec, rad, sqrt(1 - ar * ar), DatumGetFloat8(v[4]), fulls, partials))
                elog(ERROR, "q3c_ellipse_query: too many ipix ranges. This is a bug in q3c, please report it");
        }
        rs_add_halfopen(rs, fulls, Q3C_NFULLS, true);
        rs_add_halfopen(rs, partials, Q3C_NPARTIALS, false);
        break;
    }
    case Q3CK_POLY: {
        q3c_poly poly;
        if (isnull[0])
            return;
        q3c_poly_from_datum(v[0], flag, &poly);
        q3c_poly_ranges(&poly, rs);
        break;
    }
    case Q3CK_JOIN: {
        q3c_circle_region c;
        for (i = 0; i < nargs; i++)
            if (isnull[i])
                return;
        c.ra = DatumGetFloat8(v[0]);
        c.dec = DatumGetFloat8(v[1]);
        c.rad = DatumGetFloat8(v[2]);
        if (!isfinite(c.ra) || !isfinite(c.dec) || !isfinite(c.rad))
            return;
        c.ra = UNWRAP_RA(c.ra);
        if (fabs(c.dec) > 90)
            c.dec = fmod(c.dec, 90);
        if (q3c_get_nearby(&hprm, Q3C_CIRCLE, &c, nb))
            elog(ERROR, "q3c_nearby_it: too many neighbouring faces. This is a bug in q3c, please report it");
        rs_add_inclusive(rs, nb, Q3C_NNEARBY / 2);
        break;
    }
    case Q3CK_EJOIN: {
        q3c_ellipse_region e;
        for (i = 0; i < nargs; i++)
            if (isnull[i])
                return;
        e.ra = DatumGetFloat8(v[0]);
        e.dec = DatumGetFloat8(v[1]);
        e.rad = DatumGetFloat8(v[2]);
        if (!isfinite(e.ra) || !isfinite(e.dec) || !isfinite(e.rad))
            return;
        e.ra = UNWRAP_RA(e.ra);
        if (fabs(e.dec) > 90)
            e.dec = fmod(e.dec, 90);
        e.e = sqrt(1 - DatumGetFloat8(v[3]) * DatumGetFloat8(v[3]));
        e.PA = DatumGetFloat8(v[4]);
        if (q3c_get_nearby(&hprm, Q3C_ELLIPSE, &e, nb))
            elog(ERROR,
                 "q3c_ellipse_nearby_it: too many neighbouring faces. This is a bug in q3c, please report it");
        rs_add_inclusive(rs, nb, Q3C_NNEARBY / 2);
        break;
    }
    case Q3CK_PMJOIN: {
        q3c_circle_region c;
        double pmra = 0, pmdec = 0, maxdelta = 0, rad;
        bool pm_enabled = true;
        /* v: ra, dec, pmra, pmdec, cosdec(int4), max_epoch_delta, radius */
        if (isnull[0] || isnull[1] || isnull[4] || isnull[6])
            elog(ERROR, "Right Ascension, Declination, cosdec_flag, radius, and iteration must not be null");
        c.ra = DatumGetFloat8(v[0]);
        c.dec = DatumGetFloat8(v[1]);
        rad = DatumGetFloat8(v[6]);
        if (!isnull[2] && !isnull[3] && !isnull[5])
        {
            pmra = DatumGetFloat8(v[2]);
            pmdec = DatumGetFloat8(v[3]);
            maxdelta = DatumGetFloat8(v[5]);
        }
        else
            pm_enabled = false;
        if (!isfinite(c.ra) || !isfinite(c.dec) || !isfinite(rad))
            return;
        if (!isfinite(pmra) || !isfinite(pmdec) || !isfinite(maxdelta))
            pmra = pmdec = maxdelta = 0;
        if (maxdelta < 0)
            elog(ERROR, "The maximum epoch difference must be >=0 ");
        c.rad = pm_enabled ? q3c_pm_search_radius(c.dec, pmra, pmdec, DatumGetInt32(v[4]) != 0, maxdelta, rad) : rad;
        c.ra = UNWRAP_RA(c.ra);
        if (fabs(c.dec) > 90)
            c.dec = fmod(c.dec, 90);
        if (q3c_get_nearby(&hprm, Q3C_CIRCLE, &c, nb))
            elog(ERROR, "q3c_nearby_pm_it: too many neighbouring faces. This is a bug in q3c, please report it");
        rs_add_inclusive(rs, nb, Q3C_NNEARBY / 2);
        break;
    }
    default:
        elog(ERROR, "q3c: unknown region kind %d", kind);
    }
}

/* ------------------------------------------------------------------------
 * The predicates.  Each evaluates the 2.x SQL body:
 *     q3c_ang2ipix(data) IN ranges(region) AND exact_test
 * The exact test runs first (it is cheap); ranges are computed once per
 * distinct region and cached in fn_extra.
 * ------------------------------------------------------------------------ */
typedef struct
{
    bool valid;
    int kind, flag;
    double key[7];
    bool knull[7];
    q3c_poly *poly; /* key for polygons */
    q3c_prepared_poly *prepared;
    Q3CRangeSet rs;
} Q3CPredCache;

static bool q3c_same_poly(const q3c_poly *a, const q3c_poly *b)
{
    int i;
    if (a->n != b->n)
        return false;
    for (i = 0; i < a->n; i++)
        if (a->ra[i] != b->ra[i] || a->dec[i] != b->dec[i])
            return false;
    return true;
}

static double q3c_key_value(int kind, int i, Datum d)
{
    if (kind == Q3CK_PMJOIN && i == 4)
        return (double)DatumGetInt32(d);
    return DatumGetFloat8(d);
}

static Q3CPredCache *q3c_pred_cache(FunctionCallInfo fcinfo, int kind, int flag, const Datum *v, const bool *isnull,
                                    const q3c_poly *poly)
{
    Q3CPredCache *c = (Q3CPredCache *)fcinfo->flinfo->fn_extra;
    int i, nargs = q3c_region_nargs(kind);
    bool same;

    if (c == NULL)
    {
        c = MemoryContextAllocZero(fcinfo->flinfo->fn_mcxt, sizeof(Q3CPredCache));
        fcinfo->flinfo->fn_extra = c;
    }
    same = c->valid && c->kind == kind && c->flag == flag;
    if (same && kind == Q3CK_POLY)
        same = q3c_same_poly(poly, c->poly);
    else if (same)
        for (i = 0; i < nargs && same; i++)
            if (isnull[i] != c->knull[i] || (!isnull[i] && q3c_key_value(kind, i, v[i]) != c->key[i]))
                same = false;
    if (!same)
    {
        MemoryContext old = MemoryContextSwitchTo(fcinfo->flinfo->fn_mcxt);
        c->valid = false;
        c->rs.n = 0;
        if (kind == Q3CK_POLY)
        {
            if (c->poly == NULL)
                c->poly = palloc(sizeof(q3c_poly));
            if (c->prepared == NULL)
                c->prepared = palloc(sizeof(q3c_prepared_poly));
            prepare_poly_or_error(poly, c->prepared);
            q3c_poly_ranges(poly, &c->rs);
            *c->poly = *poly;
        }
        else
        {
            q3c_region_ranges(kind, flag, v, isnull, &c->rs);
            for (i = 0; i < nargs; i++)
            {
                c->knull[i] = isnull[i];
                c->key[i] = isnull[i] ? 0 : q3c_key_value(kind, i, v[i]);
            }
        }
        rs_normalize(&c->rs);
        c->kind = kind;
        c->flag = flag;
        c->valid = true;
        MemoryContextSwitchTo(old);
    }
    return c;
}

static bool q3c_in_ranges(Q3CPredCache *c, double ra, double dec)
{
    q3c_ipix_t ipix;
    q3c_ang2ipix(&hprm, ra, dec, &ipix);
    return rs_contains(&c->rs, ipix);
}

/* PostgreSQL float8 '<' semantics (NaN sorts above everything) */
static inline bool q3c_flt_lt(double a, double b)
{
    if (isnan(a))
        return false;
    if (isnan(b))
        return true;
    return a < b;
}

static double q3c_sin2_half(double rad_deg)
{
    /* POW(SIN(RADIANS(r)/2),2) exactly as the SQL expression computed it */
    return pow(sin((rad_deg * 0.0174532925199432957692) / 2), 2);
}

static Datum q3c_radial_common(FunctionCallInfo fcinfo, double ra, double dec)
{
    Datum v[3] = {PG_GETARG_DATUM(2), PG_GETARG_DATUM(3), PG_GETARG_DATUM(4)};
    bool n[3] = {false, false, false};
    double ra0 = PG_GETARG_FLOAT8(2), dec0 = PG_GETARG_FLOAT8(3), rad = PG_GETARG_FLOAT8(4);
    Q3CPredCache *c;

    if (!isfinite(ra0) || !isfinite(dec0) || !isfinite(rad))
        PG_RETURN_BOOL(false);
    c = q3c_pred_cache(fcinfo, Q3CK_CONE, 0, v, n, NULL); /* may raise the |dec|>90 error */
    if (!q3c_flt_lt(q3c_sindist(ra, dec, ra0, dec0), q3c_sin2_half(rad)))
        PG_RETURN_BOOL(false);
    if (!isfinite(ra) || !isfinite(dec))
        PG_RETURN_BOOL(false);
    PG_RETURN_BOOL(q3c_in_ranges(c, ra, dec));
}

PG_FUNCTION_INFO_V1(pgq3c_radial_query_pred);
Datum pgq3c_radial_query_pred(PG_FUNCTION_ARGS)
{
    return q3c_radial_common(fcinfo, PG_GETARG_FLOAT8(0), PG_GETARG_FLOAT8(1));
}

PG_FUNCTION_INFO_V1(pgq3c_radial_query_pred_real);
Datum pgq3c_radial_query_pred_real(PG_FUNCTION_ARGS)
{
    return q3c_radial_common(fcinfo, PG_GETARG_FLOAT4(0), PG_GETARG_FLOAT4(1));
}

PG_FUNCTION_INFO_V1(pgq3c_ellipse_query_pred);
Datum pgq3c_ellipse_query_pred(PG_FUNCTION_ARGS)
{
    double ra = PG_GETARG_FLOAT8(0), dec = PG_GETARG_FLOAT8(1);
    double ra0 = PG_GETARG_FLOAT8(2), dec0 = PG_GETARG_FLOAT8(3), maj = PG_GETARG_FLOAT8(4);
    double ar = PG_GETARG_FLOAT8(5), pa = PG_GETARG_FLOAT8(6);
    Datum v[5] = {PG_GETARG_DATUM(2), PG_GETARG_DATUM(3), PG_GETARG_DATUM(4), PG_GETARG_DATUM(5),
                  PG_GETARG_DATUM(6)};
    bool n[5] = {false, false, false, false, false};
    Q3CPredCache *c;
    bool inside;

    if (!isfinite(ra0) || !isfinite(dec0) || !isfinite(maj) || !isfinite(ar) || !isfinite(pa))
        PG_RETURN_BOOL(false);
    c = q3c_pred_cache(fcinfo, Q3CK_ELLIPSE, 0, v, n, NULL);
    inside = q3c_in_ellipse(ra0, dec0, ra, dec, maj, sqrt(1 - ar * ar), pa);
    if (!isfinite(ra) || !isfinite(dec))
    {
        if (inside)
            PG_RETURN_NULL();
        PG_RETURN_BOOL(false);
    }
    PG_RETURN_BOOL(inside && q3c_in_ranges(c, ra, dec));
}

static Datum q3c_poly_common(FunctionCallInfo fcinfo, double ra, double dec, int polyflag)
{
    q3c_poly poly;
    Q3CPredCache *c;

    q3c_poly_from_datum(PG_GETARG_DATUM(2), polyflag, &poly);
    c = q3c_pred_cache(fcinfo, Q3CK_POLY, polyflag, NULL, NULL, &poly);
    if (!isfinite(ra) || !isfinite(dec))
        PG_RETURN_NULL(); /* q3c_in_poly returns NULL for those */
    if (q3c_check_sphere_point_in_poly(&hprm, c->prepared, ra, dec) == Q3C_DISJUNCT)
        PG_RETURN_BOOL(false);
    PG_RETURN_BOOL(q3c_in_ranges(c, ra, dec));
}

PG_FUNCTION_INFO_V1(pgq3c_poly_query_pred);
Datum pgq3c_poly_query_pred(PG_FUNCTION_ARGS)
{
    return q3c_poly_common(fcinfo, PG_GETARG_FLOAT8(0), PG_GETARG_FLOAT8(1), 0);
}

PG_FUNCTION_INFO_V1(pgq3c_poly_query_pred_real);
Datum pgq3c_poly_query_pred_real(PG_FUNCTION_ARGS)
{
    return q3c_poly_common(fcinfo, PG_GETARG_FLOAT4(0), PG_GETARG_FLOAT4(1), 0);
}

PG_FUNCTION_INFO_V1(pgq3c_poly_query1_pred);
Datum pgq3c_poly_query1_pred(PG_FUNCTION_ARGS)
{
    return q3c_poly_common(fcinfo, PG_GETARG_FLOAT8(0), PG_GETARG_FLOAT8(1), 1);
}

PG_FUNCTION_INFO_V1(pgq3c_poly_query1_pred_real);
Datum pgq3c_poly_query1_pred_real(PG_FUNCTION_ARGS)
{
    return q3c_poly_common(fcinfo, PG_GETARG_FLOAT4(0), PG_GETARG_FLOAT4(1), 1);
}

static Datum q3c_join_common(FunctionCallInfo fcinfo, double ra2, double dec2)
{
    double ra1 = PG_GETARG_FLOAT8(0), dec1 = PG_GETARG_FLOAT8(1), rad = PG_GETARG_FLOAT8(4);
    Datum v[3] = {PG_GETARG_DATUM(0), PG_GETARG_DATUM(1), PG_GETARG_DATUM(4)};
    bool n[3] = {false, false, false};
    Q3CPredCache *c;

    if (!isfinite(ra1) || !isfinite(dec1) || !isfinite(rad))
        PG_RETURN_BOOL(false);
    if (!q3c_flt_lt(q3c_sindist(ra1, dec1, ra2, dec2), q3c_sin2_half(rad)))
        PG_RETURN_BOOL(false);
    if (!isfinite(ra2) || !isfinite(dec2))
        PG_RETURN_BOOL(false);
    c = q3c_pred_cache(fcinfo, Q3CK_JOIN, 0, v, n, NULL);
    PG_RETURN_BOOL(q3c_in_ranges(c, ra2, dec2));
}

PG_FUNCTION_INFO_V1(pgq3c_join_pred);
Datum pgq3c_join_pred(PG_FUNCTION_ARGS)
{
    return q3c_join_common(fcinfo, PG_GETARG_FLOAT8(2), PG_GETARG_FLOAT8(3));
}

PG_FUNCTION_INFO_V1(pgq3c_join_pred_real);
Datum pgq3c_join_pred_real(PG_FUNCTION_ARGS)
{
    return q3c_join_common(fcinfo, PG_GETARG_FLOAT4(2), PG_GETARG_FLOAT4(3));
}

PG_FUNCTION_INFO_V1(pgq3c_ellipse_join_pred);
Datum pgq3c_ellipse_join_pred(PG_FUNCTION_ARGS)
{
    double ra1 = PG_GETARG_FLOAT8(0), dec1 = PG_GETARG_FLOAT8(1);
    double ra2 = PG_GETARG_FLOAT8(2), dec2 = PG_GETARG_FLOAT8(3);
    double maj = PG_GETARG_FLOAT8(4), ar = PG_GETARG_FLOAT8(5), pa = PG_GETARG_FLOAT8(6);
    Datum v[5] = {PG_GETARG_DATUM(0), PG_GETARG_DATUM(1), PG_GETARG_DATUM(4), PG_GETARG_DATUM(5),
                  PG_GETARG_DATUM(6)};
    bool n[5] = {false, false, false, false, false};
    bool inside;
    Q3CPredCache *c;

    if (!isfinite(ra1) || !isfinite(dec1) || !isfinite(maj))
        PG_RETURN_BOOL(false);
    inside = q3c_in_ellipse(ra1, dec1, ra2, dec2, maj, sqrt(1 - ar * ar), pa);
    if (!isfinite(ra2) || !isfinite(dec2))
    {
        if (inside)
            PG_RETURN_NULL();
        PG_RETURN_BOOL(false);
    }
    if (!inside)
        PG_RETURN_BOOL(false);
    c = q3c_pred_cache(fcinfo, Q3CK_EJOIN, 0, v, n, NULL);
    PG_RETURN_BOOL(q3c_in_ranges(c, ra2, dec2));
}

/* Not strict: NULL proper motions and epochs disable the propagation. */
PG_FUNCTION_INFO_V1(pgq3c_join_pm_pred);
Datum pgq3c_join_pm_pred(PG_FUNCTION_ARGS)
{
    Datum v[7];
    bool n[7];
    static const int pos[7] = {0, 1, 2, 3, 4, 9, 10};
    int i;
    double ra1, dec1, ra2, dec2, rad, ra1s, dec1s;
    Q3CPredCache *c;

    for (i = 0; i < 7; i++)
    {
        n[i] = PG_ARGISNULL(pos[i]);
        v[i] = n[i] ? (Datum)0 : PG_GETARG_DATUM(pos[i]);
    }
    /* ranges first: they raise the established errors for NULL inputs */
    c = q3c_pred_cache(fcinfo, Q3CK_PMJOIN, 0, v, n, NULL);
    if (PG_ARGISNULL(6) || PG_ARGISNULL(7))
        PG_RETURN_NULL();
    ra1 = PG_GETARG_FLOAT8(0);
    dec1 = PG_GETARG_FLOAT8(1);
    ra2 = PG_GETARG_FLOAT8(6);
    dec2 = PG_GETARG_FLOAT8(7);
    rad = PG_GETARG_FLOAT8(10);
    ra1s = ra1;
    dec1s = dec1;
    if (!PG_ARGISNULL(2) && !PG_ARGISNULL(3) && !PG_ARGISNULL(5) && !PG_ARGISNULL(8))
    {
        double pmra = PG_GETARG_FLOAT8(2), pmdec = PG_GETARG_FLOAT8(3);
        double ep1 = PG_GETARG_FLOAT8(5), ep2 = PG_GETARG_FLOAT8(8);
        double cdec = (PG_GETARG_INT32(4) != 0) ? cos(dec1 * Q3C_DEGRA) : 1;
        ra1s = ra1 + pmra * (ep2 - ep1) / cdec / 3600000;
        dec1s = dec1 + pmdec * (ep2 - ep1) / 3600000;
    }
    if (!q3c_flt_lt(q3c_sindist(ra1s, dec1s, ra2, dec2), q3c_sin2_half(rad)))
        PG_RETURN_BOOL(false);
    if (!isfinite(ra2) || !isfinite(dec2))
        PG_RETURN_BOOL(false);
    PG_RETURN_BOOL(q3c_in_ranges(c, ra2, dec2));
}

/* ------------------------------------------------------------------------
 * Statistics helpers
 * ------------------------------------------------------------------------ */
static Node *q3c_strip(Node *n)
{
    for (;;)
    {
        if (n == NULL)
            return NULL;
        if (IsA(n, RelabelType))
            n = (Node *)((RelabelType *)n)->arg;
        else if (IsA(n, FuncExpr) && ((FuncExpr *)n)->funcformat == COERCE_IMPLICIT_CAST &&
                 list_length(((FuncExpr *)n)->args) == 1 && ((FuncExpr *)n)->funcresulttype == FLOAT8OID &&
                 exprType(linitial(((FuncExpr *)n)->args)) == FLOAT4OID)
            n = (Node *)linitial(((FuncExpr *)n)->args);
        else
            return n;
    }
}

static bool q3c_same_var(Node *a, Node *b)
{
    a = q3c_strip(a);
    b = q3c_strip(b);
    if (a && b && IsA(a, Var) && IsA(b, Var))
        return ((Var *)a)->varno == ((Var *)b)->varno && ((Var *)a)->varattno == ((Var *)b)->varattno &&
               ((Var *)a)->varlevelsup == 0 && ((Var *)b)->varlevelsup == 0;
    return false;
}

/* If index is a btree on q3c_ang2ipix(ra, dec) of plain columns, return them */
static bool q3c_index_coords(IndexOptInfo *index, Node **ra, Node **dec)
{
    Node *e;
    FuncExpr *f;

    if (index->relam != BTREE_AM_OID || !index->amhasgettuple || index->hypothetical)
        return false;
    if (index->indpred != NIL && !index->predOK)
        return false;
    if (index->ncolumns < 1 || index->indexkeys[0] != 0 || index->indexprs == NIL)
        return false;
    e = q3c_strip((Node *)linitial(index->indexprs));
    if (!IsA(e, FuncExpr))
        return false;
    f = (FuncExpr *)e;
    if (list_length(f->args) != 2 || !q3c_is_ang2ipix(f->funcid))
        return false;
    *ra = q3c_strip((Node *)linitial(f->args));
    *dec = q3c_strip((Node *)lsecond(f->args));
    return IsA(*ra, Var) && IsA(*dec, Var);
}

typedef struct
{
    int n;
    int64 *b;
    double nullfrac;
    double corr;
} Q3CHist;

/* Histogram of q3c_ang2ipix(ra,dec) for the relation the Vars belong to,
 * taken from the statistics of its q3c index. */
static bool q3c_get_hist(PlannerInfo *root, Node *ra, Node *dec, Q3CHist *h, Oid *indexoid_out)
{
    Var *vra, *vdec;
    RelOptInfo *rel;
    RangeTblEntry *rte;
    ListCell *lc;
    Oid indexoid = InvalidOid;
    HeapTuple tup;
    AttStatsSlot sslot;
    int i;

    ra = q3c_strip(ra);
    dec = q3c_strip(dec);
    if (!ra || !dec || !IsA(ra, Var) || !IsA(dec, Var))
        return false;
    vra = (Var *)ra;
    vdec = (Var *)dec;
    if (vra->varlevelsup != 0 || vra->varno != vdec->varno || vra->varno >= root->simple_rel_array_size)
        return false;
    rel = root->simple_rel_array[vra->varno];
    if (rel == NULL)
        return false;
    rte = planner_rt_fetch(vra->varno, root);
    if (rte->rtekind != RTE_RELATION)
        return false;
    foreach (lc, rel->indexlist)
    {
        IndexOptInfo *index = (IndexOptInfo *)lfirst(lc);
        Node *ira, *idec;
        if (q3c_index_coords(index, &ira, &idec) && q3c_same_var(ira, ra) && q3c_same_var(idec, dec))
        {
            indexoid = index->indexoid;
            break;
        }
    }
    if (!OidIsValid(indexoid))
        return false;
    if (pg_class_aclcheck(rte->relid, GetUserId(), ACL_SELECT) != ACLCHECK_OK)
        return false;
    tup = SearchSysCache3(STATRELATTINH, ObjectIdGetDatum(indexoid), Int16GetDatum(1), BoolGetDatum(false));
    if (!HeapTupleIsValid(tup))
        return false;
    h->nullfrac = ((Form_pg_statistic)GETSTRUCT(tup))->stanullfrac;
    h->n = 0;
    h->corr = 0;
    if (get_attstatsslot(&sslot, tup, STATISTIC_KIND_HISTOGRAM, InvalidOid, ATTSTATSSLOT_VALUES))
    {
        if (sslot.nvalues >= 2)
        {
            h->n = sslot.nvalues;
            h->b = palloc(sizeof(int64) * h->n);
            for (i = 0; i < h->n; i++)
                h->b[i] = DatumGetInt64(sslot.values[i]);
        }
        free_attstatsslot(&sslot);
    }
    if (get_attstatsslot(&sslot, tup, STATISTIC_KIND_CORRELATION, InvalidOid, ATTSTATSSLOT_NUMBERS))
    {
        if (sslot.nnumbers == 1)
            h->corr = sslot.numbers[0];
        free_attstatsslot(&sslot);
    }
    ReleaseSysCache(tup);
    if (indexoid_out)
        *indexoid_out = indexoid;
    return h->n >= 2;
}

/* fraction of non-null values below x, piecewise-linear in the histogram */
static double q3c_hist_cdf(const Q3CHist *h, int64 x)
{
    int lo = 0, hi = h->n - 1;
    if (x <= h->b[0])
        return 0;
    if (x > h->b[h->n - 1])
        return 1;
    while (hi - lo > 1)
    {
        int mid = (lo + hi) / 2;
        if (h->b[mid] < x)
            lo = mid;
        else
            hi = mid;
    }
    return (lo + (double)(x - h->b[lo]) / (double)(h->b[hi] - h->b[lo])) / (h->n - 1);
}

static double q3c_hist_frac(const Q3CHist *h, int64 lo, int64 hi)
{
    return (q3c_hist_cdf(h, hi + 1) - q3c_hist_cdf(h, lo)) * (1 - h->nullfrac);
}

static int q3c_nside_bits(void)
{
    int nbits = 0;
    while (((q3c_ipix_t)1 << nbits) < hprm.nside)
        nbits++;
    return nbits;
}

/* ipix ranges -> steradians, ignoring the projection's area distortion */
static double q3c_naive_area(int64 lo, int64 hi)
{
    double total = 6.0 * (double)hprm.nside * (double)hprm.nside;
    return (double)(hi - lo + 1) / total * Q3C_SKY_SR;
}

/* ratio of true to naive pixel area around (ra, dec) */
static double q3c_distortion(double ra, double dec)
{
    q3c_ipix_t ipix;
    int depth = q3c_nside_bits() - 10;
    double naive;
    if (!isfinite(ra) || !isfinite(dec) || fabs(dec) > 90)
        return 1;
    q3c_ang2ipix(&hprm, UNWRAP_RA(ra), dec, &ipix);
    naive = (double)((q3c_ipix_t)1 << (2 * depth)) / (6.0 * (double)hprm.nside * (double)hprm.nside) * Q3C_SKY_SR;
    return q3c_pixarea(&hprm, ipix, depth) / naive;
}

static double q3c_cap_area(double rad_deg)
{
    double r = Min(fabs(rad_deg), 180.0) * Q3C_DEGRA;
    return 2 * M_PI * (1 - cos(r));
}

/* A radius-like argument: constant if it folds, else RMS from column stats,
 * else the GUC default.  Returns -1 for a constant NULL. */
static double q3c_estimate_size(PlannerInfo *root, Node *n, bool *is_const, double dflt)
{
    Node *e = estimate_expression_value(root, n);
    VariableStatData vd;
    double res = dflt;

    *is_const = false;
    if (IsA(e, Const))
    {
        *is_const = true;
        if (((Const *)e)->constisnull)
            return -1;
        return DatumGetFloat8(((Const *)e)->constvalue);
    }
    examine_variable(root, n, 0, &vd);
    if (HeapTupleIsValid(vd.statsTuple) && vd.acl_ok && vd.atttype == FLOAT8OID)
    {
        AttStatsSlot sl;
        if (get_attstatsslot(&sl, vd.statsTuple, STATISTIC_KIND_HISTOGRAM, InvalidOid, ATTSTATSSLOT_VALUES))
        {
            double s = 0;
            int i;
            for (i = 0; i < sl.nvalues; i++)
                s += DatumGetFloat8(sl.values[i]) * DatumGetFloat8(sl.values[i]);
            if (sl.nvalues > 0 && isfinite(s))
                res = sqrt(s / sl.nvalues);
            free_attstatsslot(&sl);
        }
    }
    ReleaseVariableStats(vd);
    return res;
}

static double q3c_const_double(PlannerInfo *root, Node *n, double dflt)
{
    Node *e = estimate_expression_value(root, n);
    if (IsA(e, Const) && !((Const *)e)->constisnull)
        return DatumGetFloat8(((Const *)e)->constvalue);
    return dflt;
}

static bool q3c_match_clause(PlannerInfo *root, RelOptInfo *rel, Node *ira, Node *idec, Node *clause,
                             List **regions, Relids *outer);
static bool q3c_regions_const(PlannerInfo *root, List *regions);
static void q3c_regions_plan_ranges(PlannerInfo *root, List *regions, Q3CRangeSet *rs);

/*
 * If rel is restricted by q3c predicates with constant regions on the same
 * coordinates (e.g. targets inside a field), return the union of their
 * ranges.  Used to condition a join estimate on where the rows can be.
 */
static bool q3c_rel_const_region(PlannerInfo *root, Node *ra, Node *dec, Q3CRangeSet *rs)
{
    Var *v;
    RelOptInfo *rel;
    ListCell *lc;
    bool found = false;

    ra = q3c_strip(ra);
    if (!ra || !IsA(ra, Var) || ((Var *)ra)->varlevelsup != 0)
        return false;
    v = (Var *)ra;
    if (v->varno >= root->simple_rel_array_size || (rel = root->simple_rel_array[v->varno]) == NULL)
        return false;
    foreach (lc, rel->baserestrictinfo)
    {
        RestrictInfo *ri = (RestrictInfo *)lfirst(lc);
        List *regions = NIL;
        Relids outer = NULL;
        if (!q3c_match_clause(root, rel, ra, dec, (Node *)ri->clause, &regions, &outer) || !bms_is_empty(outer) ||
            !q3c_regions_const(root, regions))
            continue;
        if (found)
        {
            /* several such restrictions: keep the first (an intersection
             * would be better but is rarely needed) */
            continue;
        }
        rs_init(rs, 0);
        q3c_regions_plan_ranges(root, regions, rs);
        found = true;
    }
    return found;
}

/* Distribution of one point set over the coarse cells (sums to the
 * fraction of rows that can match) */
static void q3c_fill_cells(PlannerInfo *root, Node *ra, Node *dec, double *f, int ncell, int64 span, int depth)
{
    Q3CHist h;
    bool have_hist = q3c_get_hist(root, ra, dec, &h, NULL);
    Q3CRangeSet rs;
    int c, i;

    if (q3c_rel_const_region(root, ra, dec, &rs))
    {
        double tot = 0;
        int64 maxipix = (int64)ncell * span - 1;
        memset(f, 0, sizeof(double) * ncell);
        for (i = 0; i < rs.n; i++)
        {
            int64 lo = Max(rs.r[i].lo, 0), hi = Min(rs.r[i].hi, maxipix);
            int64 cc;
            for (cc = lo / span; cc <= hi / span && cc < ncell; cc++)
            {
                int64 a = Max(lo, cc * span), b = Min(hi, (cc + 1) * span - 1);
                f[cc] += have_hist ? q3c_hist_frac(&h, a, b)
                                   : (double)(b - a + 1) / span * q3c_pixarea(&hprm, cc * span, depth);
            }
        }
        for (c = 0; c < ncell; c++)
            tot += f[c];
        if (tot > 0)
            for (c = 0; c < ncell; c++)
                f[c] /= tot; /* rows passing the region filter */
        return;
    }
    if (have_hist)
    {
        double prev = 0;
        for (c = 0; c < ncell; c++)
        {
            double cur = q3c_hist_cdf(&h, (int64)(c + 1) * span);
            f[c] = (cur - prev) * (1 - h.nullfrac);
            prev = cur;
        }
    }
    else
        for (c = 0; c < ncell; c++)
            f[c] = q3c_pixarea(&hprm, (int64)c * span, depth) / Q3C_SKY_SR;
}

/*
 * Expected fraction of pairs within area_sr of each other, for two point sets
 * whose sky densities come from their ipix histograms (conditioned on any
 * constant q3c region restricting them):
 *     sel = sum_cells f1(c) f2(c) area / A(c)
 * at a cell size well above the search radius.  A side without statistics
 * is taken as uniform.
 */
static Selectivity q3c_pair_selectivity(PlannerInfo *root, Node *ra1, Node *dec1, Node *ra2, Node *dec2,
                                        double area_sr)
{
    double r, sum = 0, *f1, *f2;
    int L = 0, depth, c, ncell;
    int64 span;

    if (area_sr <= 0)
        return 0;
    r = sqrt(area_sr / M_PI);
    while (L < 5 && (M_PI / 2) / (double)(1 << (L + 1)) >= 10 * r)
        L++;
    depth = q3c_nside_bits() - L;
    span = (int64)1 << (2 * depth);
    ncell = 6 << (2 * L);
    f1 = palloc(sizeof(double) * ncell);
    f2 = palloc(sizeof(double) * ncell);
    q3c_fill_cells(root, ra1, dec1, f1, ncell, span, depth);
    q3c_fill_cells(root, ra2, dec2, f2, ncell, span, depth);
    for (c = 0; c < ncell; c++)
        if (f1[c] > 0 && f2[c] > 0)
            sum += f1[c] * f2[c] / q3c_pixarea(&hprm, (int64)c * span, depth);
    pfree(f1);
    pfree(f2);
    return Min(sum * area_sr, 1.0);
}

/* selectivity from explicit ranges of a constant region against the data
 * histogram; area_sr < 0 means "unknown" (polygons) */
static Selectivity q3c_ranges_selectivity(const Q3CRangeSet *rs, const Q3CHist *h, bool have_hist, double area_sr,
                                          double distortion)
{
    double ffull = 0, fpart = 0, afull = 0, apart = 0;
    int i;

    for (i = 0; i < rs->n; i++)
    {
        double a = q3c_naive_area(rs->r[i].lo, rs->r[i].hi);
        double f = have_hist ? q3c_hist_frac(h, rs->r[i].lo, rs->r[i].hi) : a * distortion / Q3C_SKY_SR;
        if (rs->r[i].full)
        {
            ffull += f;
            afull += a;
        }
        else
        {
            fpart += f;
            apart += a;
        }
    }
    if (area_sr < 0 || apart <= 0)
        return Min(ffull + 0.5 * fpart, 1.0);
    /* fill the region area not covered by full pixels at the mean density
     * of the partial pixels */
    return Min(ffull + fpart / apart * Max(area_sr / distortion - afull, 0), ffull + fpart);
}

static bool q3c_has_vars(Node *n)
{
    return contain_var_clause(n);
}

/*
 * Selectivity of one predicate call.  Used for restriction clauses, for the
 * per-outer-row fraction of parameterized scans and for join clauses: in all
 * cases it is the probability that a (data row, region) pair satisfies it.
 */
static Selectivity q3c_predicate_selectivity(PlannerInfo *root, const Q3CFuncSpec *spec, List *args)
{
    Node *a[11];
    int i = 0, dra = spec->dra, ddec = spec->ddec;
    const int *reg = spec->reg;
    ListCell *lc;
    int kind = spec->kind, nreg = q3c_region_nargs(kind);
    double area = -1, size;
    bool is_const;

    foreach (lc, args)
    {
        if (i >= 11)
            break;
        a[i++] = (Node *)lfirst(lc);
    }
    if (i != spec->nargs)
        return 0.005;
    /* q3c_join(const, const, ra, dec, r): the second pair is the region */
    if (kind == Q3CK_JOIN && !q3c_has_vars(a[dra]) && q3c_has_vars(a[spec->alt_dra]))
    {
        dra = spec->alt_dra;
        ddec = spec->alt_ddec;
        reg = spec->alt_reg;
    }

    /* geometric area of the region, steradians */
    switch (kind)
    {
    case Q3CK_CONE:
    case Q3CK_JOIN:
        size = q3c_estimate_size(root, a[reg[2]], &is_const,
                                 kind == Q3CK_JOIN ? q3c_default_join_radius : q3c_default_radius);
        if (is_const && size < 0)
            return 0; /* NULL radius */
        area = size < 0 ? 0 : q3c_cap_area(size);
        break;
    case Q3CK_PMJOIN:
        /* matches are counted after propagation: the radius, not the
         * epoch-difference-widened search circle (2.x used the epoch
         * difference here by mistake) */
        size = q3c_estimate_size(root, a[reg[6]], &is_const, q3c_default_join_radius);
        area = size < 0 ? 0 : q3c_cap_area(size);
        break;
    case Q3CK_ELLIPSE:
    case Q3CK_EJOIN: {
        double ar;
        size = q3c_estimate_size(root, a[reg[2]], &is_const,
                                 kind == Q3CK_EJOIN ? q3c_default_join_radius : q3c_default_radius);
        ar = q3c_const_double(root, a[reg[3]], 1.0);
        if (size < 0 || !isfinite(ar))
            area = 0;
        else
            area = M_PI * pow(size * Q3C_DEGRA, 2) * Min(Max(fabs(ar), 0), 1);
        break;
    }
    case Q3CK_POLY:
        area = -1;
        break;
    }

    /* Region attached to other relations' rows: density cross-correlation */
    if (kind != Q3CK_POLY && (q3c_has_vars(a[reg[0]]) || q3c_has_vars(a[reg[1]])))
        return q3c_pair_selectivity(root, a[dra], a[ddec], a[reg[0]], a[reg[1]], area);

    /* Region known at plan time: integrate the data histogram over its ranges */
    {
        Datum v[7];
        bool nulls[7], all_const = true;
        int rkind = kind;
        for (i = 0; i < nreg; i++)
        {
            Node *e = estimate_expression_value(root, a[reg[i]]);
            if (IsA(e, Const))
            {
                nulls[i] = ((Const *)e)->constisnull;
                v[i] = ((Const *)e)->constvalue;
            }
            else
                all_const = false;
        }
        if (all_const)
        {
            Q3CHist h;
            bool have_hist = q3c_get_hist(root, a[dra], a[ddec], &h, NULL);
            Q3CRangeSet rs;
            double dist = 1;
            for (i = 0; i < nreg; i++)
                if (nulls[i] && !(kind == Q3CK_PMJOIN && (i == 2 || i == 3 || i == 5)))
                    return 0;
            if (kind != Q3CK_POLY)
            {
                double ra = DatumGetFloat8(v[0]), dec = DatumGetFloat8(v[1]);
                if (!isfinite(ra) || !isfinite(dec))
                    return 0;
                /* join kinds with a constant centre: use the finer cone /
                 * ellipse ranges for the estimate */
                if (fabs(dec) > 90)
                    return Min(Max(area, 0) / Q3C_SKY_SR, 1.0);
                dist = q3c_distortion(ra, dec);
                if (kind == Q3CK_JOIN)
                    rkind = Q3CK_CONE;
                else if (kind == Q3CK_EJOIN)
                    rkind = Q3CK_ELLIPSE;
                else if (kind == Q3CK_PMJOIN)
                {
                    v[2] = v[6];
                    nulls[2] = false;
                    rkind = Q3CK_CONE;
                }
            }
            rs_init(&rs, 0);
            q3c_region_ranges(rkind, (kind == Q3CK_POLY) ? (exprType(a[reg[0]]) == POLYGONOID) : 0, v, nulls,
                              &rs);
            return q3c_ranges_selectivity(&rs, &h, have_hist, area, dist);
        }
    }
    /* Region unknown until execution (parameters): uniform sky */
    if (area < 0)
        area = q3c_cap_area(q3c_default_radius);
    return Min(area / Q3C_SKY_SR, 1.0);
}

/* rows of the relations in relids that are base relations */
static double q3c_relids_rows(PlannerInfo *root, Relids relids)
{
    double rows = 1;
    int i = -1;
    while ((i = bms_next_member(relids, i)) >= 0)
    {
        RelOptInfo *r = (i < root->simple_rel_array_size) ? root->simple_rel_array[i] : NULL;
        if (r && (r->reloptkind == RELOPT_BASEREL || r->reloptkind == RELOPT_OTHER_MEMBER_REL))
            rows *= Max(r->rows, 1);
    }
    return rows;
}

PG_FUNCTION_INFO_V1(pgq3c_support);
Datum pgq3c_support(PG_FUNCTION_ARGS)
{
    Node *rawreq = (Node *)PG_GETARG_POINTER(0);

    q3c_note_support_oid(fcinfo->flinfo->fn_oid);

    if (IsA(rawreq, SupportRequestSelectivity))
    {
        SupportRequestSelectivity *req = (SupportRequestSelectivity *)rawreq;
        const Q3CFuncSpec *spec = q3c_classify(req->funcid);
        Selectivity s;

        if (spec == NULL)
            PG_RETURN_POINTER(NULL);
        s = q3c_predicate_selectivity(req->root, spec, req->args);
        if (req->is_join && req->sjinfo != NULL && (req->jointype == JOIN_SEMI || req->jointype == JOIN_ANTI))
        {
            /* fraction of outer rows with at least one match */
            double n_in = q3c_relids_rows(req->root, req->sjinfo->syn_righthand);
            s = 1 - exp(-n_in * s);
        }
        CLAMP_PROBABILITY(s);
        req->selectivity = s;
        PG_RETURN_POINTER(req);
    }
    PG_RETURN_POINTER(NULL);
}

/* ------------------------------------------------------------------------
 * Path generation
 * ------------------------------------------------------------------------ */
static set_rel_pathlist_hook_type prev_set_rel_pathlist_hook = NULL;

static CustomPathMethods q3c_path_methods;
static CustomScanMethods q3c_scan_methods;
static CustomExecMethods q3c_exec_methods;

/* relids of plain Vars in n (PlaceHolderVars are rejected by the caller) */
static bool q3c_varnos_walker(Node *n, Relids *relids)
{
    if (n == NULL)
        return false;
    if (IsA(n, Var))
    {
        if (((Var *)n)->varlevelsup == 0)
            *relids = bms_add_member(*relids, ((Var *)n)->varno);
        return false;
    }
    return expression_tree_walker(n, q3c_varnos_walker, (void *)relids);
}

static bool q3c_has_phv_walker(Node *n, void *ctx)
{
    if (n == NULL)
        return false;
    if (IsA(n, PlaceHolderVar))
        return true;
    return expression_tree_walker(n, q3c_has_phv_walker, ctx);
}

/*
 * Can clause be driven by the index on (ira, idec) of rel?  Accepts a single
 * predicate or an OR of predicates on the same coordinates.  Appends one
 * region (List: kind, flag, args) per predicate and the relids the regions
 * depend on.
 */
static bool q3c_match_clause(PlannerInfo *root, RelOptInfo *rel, Node *ira, Node *idec, Node *clause,
                             List **regions, Relids *outer)
{
    if (IsA(clause, BoolExpr) && ((BoolExpr *)clause)->boolop == OR_EXPR)
    {
        ListCell *lc;
        foreach (lc, ((BoolExpr *)clause)->args)
            if (!q3c_match_clause(root, rel, ira, idec, (Node *)lfirst(lc), regions, outer))
                return false;
        return true;
    }
    if (IsA(clause, FuncExpr))
    {
        FuncExpr *f = (FuncExpr *)clause;
        const Q3CFuncSpec *spec = q3c_classify(f->funcid);
        int attempt;

        if (spec == NULL || list_length(f->args) != spec->nargs)
            return false;
        for (attempt = 0; attempt < 2; attempt++)
        {
            int dra = attempt ? spec->alt_dra : spec->dra;
            int ddec = attempt ? spec->alt_ddec : spec->ddec;
            const int *reg = attempt ? spec->alt_reg : spec->reg;
            int i, nreg = q3c_region_nargs(spec->kind);
            List *rargs = NIL;
            Relids rel_varnos = NULL;
            int flag = 0;

            if (dra < 0)
                break;
            if (!q3c_same_var((Node *)list_nth(f->args, dra), ira) ||
                !q3c_same_var((Node *)list_nth(f->args, ddec), idec))
                continue;
            for (i = 0; i < nreg; i++)
                rargs = lappend(rargs, list_nth(f->args, reg[i]));
            if (contain_volatile_functions((Node *)rargs) || contain_subplans((Node *)rargs) ||
                q3c_has_phv_walker((Node *)rargs, NULL))
                return false;
            q3c_varnos_walker((Node *)rargs, &rel_varnos);
            if (bms_is_member(rel->relid, rel_varnos))
                continue;
            if (spec->kind == Q3CK_POLY)
                flag = exprType((Node *)linitial(rargs)) == POLYGONOID;
            *regions = lappend(*regions, list_make3(makeInteger(spec->kind), makeInteger(flag), rargs));
            *outer = bms_union(*outer, rel_varnos);
            return true;
        }
    }
    return false;
}

static bool q3c_regions_const(PlannerInfo *root, List *regions)
{
    ListCell *lc, *lc2;
    foreach (lc, regions)
        foreach (lc2, (List *)lthird((List *)lfirst(lc)))
            if (!IsA(estimate_expression_value(root, (Node *)lfirst(lc2)), Const))
                return false;
    return true;
}

/* plan-time range set for regions whose arguments fold to constants */
static void q3c_regions_plan_ranges(PlannerInfo *root, List *regions, Q3CRangeSet *rs)
{
    ListCell *lc, *lc2;
    foreach (lc, regions)
    {
        List *r = (List *)lfirst(lc);
        Datum v[7];
        bool nulls[7];
        int i = 0;
        foreach (lc2, (List *)lthird(r))
        {
            Const *c = (Const *)estimate_expression_value(root, (Node *)lfirst(lc2));
            v[i] = c->constvalue;
            nulls[i] = c->constisnull;
            i++;
        }
        q3c_region_ranges(intVal(linitial(r)), intVal(lsecond(r)), v, nulls, rs);
    }
    rs_normalize(rs);
}

static void q3c_cost_path(PlannerInfo *root, RelOptInfo *rel, IndexOptInfo *index, CustomPath *cpath,
                          double nranges, double fetched, double corr, Relids required_outer, double setup_ops)
{
    ParamPathInfo *ppi = cpath->path.param_info;
    double loop_count = 1;
    double heap_pages = Max(rel->pages, 1), idx_pages = Max(index->pages, 1);
    double tuples_per_page = Max(rel->tuples / heap_pages, 1);
    double idx_tuples_per_page = Max(index->tuples / idx_pages, 1);
    double descent, leaf_pages, idx_io, idx_cpu, max_io, min_io, heap_io, cpu, setup;
    QualCost qc;
    List *quals;
    int i = -1;
    double spc_random_page_cost, spc_seq_page_cost;

    get_tablespace_page_costs(rel->reltablespace, &spc_random_page_cost, &spc_seq_page_cost);
    while ((i = bms_next_member(required_outer, i)) >= 0)
    {
        RelOptInfo *o = (i < root->simple_rel_array_size) ? root->simple_rel_array[i] : NULL;
        if (o && o->rows > loop_count)
            loop_count = o->rows;
    }
    quals = ppi ? list_concat_copy(ppi->ppi_clauses, rel->baserestrictinfo) : rel->baserestrictinfo;
    cost_qual_eval(&qc, quals, root);

    /* index: one descent per range (as btcostestimate charges), leaf pages */
    descent = nranges * (ceil(log(Max(index->tuples, 2)) / log(2)) + 50) * cpu_operator_cost;
    leaf_pages = nranges + fetched / idx_tuples_per_page;
    if (loop_count > 1)
        idx_io = index_pages_fetched(leaf_pages * loop_count, (BlockNumber)idx_pages, idx_pages, root) / loop_count *
                 spc_random_page_cost;
    else
        idx_io = leaf_pages * spc_random_page_cost;
    idx_cpu = fetched * (cpu_index_tuple_cost + 2 * cpu_operator_cost);

    /* heap: interpolate between uncorrelated and fully clustered order using
     * the index correlation, as cost_index() does for plain index scans */
    if (loop_count > 1)
    {
        double minpages = Min(fetched, nranges + ceil(fetched / tuples_per_page));
        max_io = index_pages_fetched(fetched * loop_count, (BlockNumber)heap_pages, idx_pages, root) / loop_count *
                 spc_random_page_cost;
        min_io = index_pages_fetched(minpages * loop_count, (BlockNumber)heap_pages, idx_pages, root) / loop_count *
                 spc_random_page_cost;
    }
    else
    {
        double minpages = Min(Min(fetched, nranges + ceil(fetched / tuples_per_page)), heap_pages);
        double nseeks = Min(nranges, minpages);
        max_io = index_pages_fetched(fetched, (BlockNumber)heap_pages, idx_pages, root) * spc_random_page_cost;
        min_io = nseeks * spc_random_page_cost + Max(minpages - nseeks, 0) * spc_seq_page_cost;
    }
    heap_io = max_io + corr * corr * (min_io - max_io);
    cpu = fetched * (cpu_tuple_cost + qc.per_tuple);
    setup = setup_ops * cpu_operator_cost; /* computing the ranges */

    cpath->path.startup_cost = setup + qc.startup + cpath->path.pathtarget->cost.startup;
    cpath->path.total_cost = cpath->path.startup_cost + descent + idx_io + idx_cpu + heap_io + cpu +
                             cpath->path.pathtarget->cost.per_tuple * cpath->path.rows;
}

static void q3c_try_clause(PlannerInfo *root, RelOptInfo *rel, IndexOptInfo *index, Node *ira, Node *idec,
                           RestrictInfo *rinfo, bool is_restriction)
{
    List *regions = NIL;
    Relids outer = NULL, required_outer;
    ParamPathInfo *ppi = NULL;
    CustomPath *cpath;
    Selectivity sel;
    double nranges = 0, fetched, cover = 0, corr = 0;
    ListCell *lc;
    Q3CHist h;
    bool have_hist;

    if (rinfo->pseudoconstant)
        return;
    if (!q3c_match_clause(root, rel, ira, idec, (Node *)rinfo->clause, &regions, &outer))
        return;
    outer = bms_intersect(outer, root->all_baserels);
    required_outer = bms_union(outer, rel->lateral_relids);
    if (bms_overlap(required_outer, rel->relids))
        return;
    if (!bms_is_empty(required_outer))
    {
        ppi = get_baserel_parampathinfo(root, rel, required_outer);
        /* the clause must be enforceable at this scan */
        if (!is_restriction && !list_member_ptr(ppi->ppi_clauses, rinfo))
            return;
    }

    have_hist = q3c_get_hist(root, ira, idec, &h, NULL);
    if (have_hist)
        corr = h.corr;

    /* rows fetched through the ranges, and number of ranges per scan */
    sel = clause_selectivity(root, (Node *)rinfo->clause, rel->relid, JOIN_INNER, NULL);
    if (bms_is_empty(outer) && q3c_regions_const(root, regions))
    {
        Q3CRangeSet rs;
        int i;
        rs_init(&rs, 0);
        q3c_regions_plan_ranges(root, regions, &rs);
        nranges = rs.n;
        fetched = 0;
        for (i = 0; i < rs.n; i++)
            fetched += have_hist ? q3c_hist_frac(&h, rs.r[i].lo, rs.r[i].hi)
                                 : q3c_naive_area(rs.r[i].lo, rs.r[i].hi) / Q3C_SKY_SR;
        fetched = clamp_row_est(Max(fetched * rel->tuples, sel * rel->tuples));
    }
    else
    {
        foreach (lc, regions)
        {
            int kind = intVal(linitial((List *)lfirst(lc)));
            bool joinkind = (kind == Q3CK_JOIN || kind == Q3CK_EJOIN || kind == Q3CK_PMJOIN);
            nranges += joinkind ? 2.5 : 30; /* nearby ranges merge to ~2 */
            cover = Max(cover, joinkind ? 5.0 : 1.5);
        }
        fetched = clamp_row_est(sel * rel->tuples * cover);
    }

    cpath = makeNode(CustomPath);
    cpath->path.pathtype = T_CustomScan;
    cpath->path.parent = rel;
    cpath->path.pathtarget = rel->reltarget;
    cpath->path.param_info = ppi;
    cpath->path.parallel_aware = false;
    cpath->path.parallel_safe = rel->consider_parallel && is_parallel_safe(root, (Node *)rinfo->clause);
    cpath->path.parallel_workers = 0;
    cpath->path.rows = ppi ? ppi->ppi_rows : rel->rows;
    cpath->path.pathkeys = NIL;
#if PG_VERSION_NUM >= 150000
    cpath->flags = CUSTOMPATH_SUPPORT_PROJECTION;
#else
    cpath->flags = 0;
#endif
    cpath->custom_paths = NIL;
    cpath->custom_private = list_make2(makeInteger((int)index->indexoid), regions);
    cpath->methods = &q3c_path_methods;
    {
        double setup_ops = 0;
        foreach (lc, regions)
        {
            int kind = intVal(linitial((List *)lfirst(lc)));
            setup_ops += (kind == Q3CK_JOIN || kind == Q3CK_EJOIN || kind == Q3CK_PMJOIN) ? 50 : 200;
        }
        q3c_cost_path(root, rel, index, cpath, Max(nranges, 1), fetched, corr, required_outer, setup_ops);
    }
    add_path(rel, &cpath->path);
}

static void q3c_set_rel_pathlist(PlannerInfo *root, RelOptInfo *rel, Index rti, RangeTblEntry *rte)
{
    ListCell *li, *lc;

    if (prev_set_rel_pathlist_hook)
        prev_set_rel_pathlist_hook(root, rel, rti, rte);

    if (!q3c_enable_rangescan || !OidIsValid(q3c_support_oid))
        return;
    if (rel->reloptkind != RELOPT_BASEREL && rel->reloptkind != RELOPT_OTHER_MEMBER_REL)
        return;
    if (rte->rtekind != RTE_RELATION || rel->indexlist == NIL || IS_DUMMY_REL(rel))
        return;
    if (rel->baserestrictinfo == NIL && rel->joininfo == NIL)
        return;

    foreach (li, rel->indexlist)
    {
        IndexOptInfo *index = (IndexOptInfo *)lfirst(li);
        Node *ira, *idec;

        if (!q3c_index_coords(index, &ira, &idec))
            continue;
        if (((Var *)ira)->varno != rel->relid)
            continue;
        foreach (lc, rel->baserestrictinfo)
            q3c_try_clause(root, rel, index, ira, idec, (RestrictInfo *)lfirst(lc), true);
        foreach (lc, rel->joininfo)
            q3c_try_clause(root, rel, index, ira, idec, (RestrictInfo *)lfirst(lc), false);
    }
}

/* ------------------------------------------------------------------------
 * Plan creation
 * ------------------------------------------------------------------------ */
static Plan *q3c_plan_path(PlannerInfo *root, RelOptInfo *rel, CustomPath *best_path, List *tlist, List *clauses,
                           List *custom_plans)
{
    CustomScan *cs = makeNode(CustomScan);
    Oid indexoid = (Oid)intVal(linitial(best_path->custom_private));
    List *regions = (List *)lsecond(best_path->custom_private);
    List *exprs = NIL, *priv;
    ListCell *lc;

    priv = list_make3(makeInteger((int)indexoid), makeInteger((int)planner_rt_fetch(rel->relid, root)->relid),
                      makeInteger(list_length(regions)));
    foreach (lc, regions)
    {
        List *r = (List *)lfirst(lc);
        priv = lappend(priv, makeInteger(intVal(linitial(r))));
        priv = lappend(priv, makeInteger(intVal(lsecond(r))));
        exprs = list_concat(exprs, copyObject((List *)lthird(r)));
    }
    cs->scan.plan.targetlist = tlist;
    /* the predicate itself stays in the qual: it is the exact recheck */
    cs->scan.plan.qual = extract_actual_clauses(clauses, false);
    cs->scan.scanrelid = rel->relid;
    cs->flags = best_path->flags;
    cs->custom_plans = NIL;
    cs->custom_exprs = exprs;
    cs->custom_private = priv;
    cs->custom_scan_tlist = NIL;
    cs->methods = &q3c_scan_methods;
    return &cs->scan.plan;
}

/* ------------------------------------------------------------------------
 * Execution
 * ------------------------------------------------------------------------ */
typedef struct
{
    CustomScanState css;
    Oid indexoid;
    Relation indexrel;
    IndexScanDesc iscan;
    int nregions;
    int *kinds, *flags, *argstart;
    int nargs;
    ExprState **args;
    Q3CRangeSet rs;
    int cur;
    bool open, need;
    ScanKeyData keys[2];
    double nranges_total, nscans;
} Q3CScanState;

static Node *q3c_create_scan_state(CustomScan *cs)
{
    Q3CScanState *st = (Q3CScanState *)newNode(sizeof(Q3CScanState), T_CustomScanState);
    ListCell *lc = list_head(cs->custom_private);
    int i, pos = 0;

    st->css.methods = &q3c_exec_methods;
    st->indexoid = (Oid)intVal(lfirst(lc));
    lc = lnext(cs->custom_private, lc);
#if PG_VERSION_NUM >= 160000
    {
        /* scan tuples come straight from the table AM; the relation is
         * already locked by the time the executor starts */
        Relation heap = table_open((Oid)intVal(lfirst(lc)), NoLock);
        st->css.slotOps = table_slot_callbacks(heap);
        table_close(heap, NoLock);
    }
#endif
    lc = lnext(cs->custom_private, lc);
    st->nregions = intVal(lfirst(lc));
    st->kinds = palloc(sizeof(int) * st->nregions);
    st->flags = palloc(sizeof(int) * st->nregions);
    st->argstart = palloc(sizeof(int) * st->nregions);
    for (i = 0; i < st->nregions; i++)
    {
        lc = lnext(cs->custom_private, lc);
        st->kinds[i] = intVal(lfirst(lc));
        lc = lnext(cs->custom_private, lc);
        st->flags[i] = intVal(lfirst(lc));
        st->argstart[i] = pos;
        pos += q3c_region_nargs(st->kinds[i]);
    }
    st->nargs = pos;
    return (Node *)st;
}

static void q3c_begin(CustomScanState *node, EState *estate, int eflags)
{
    Q3CScanState *st = (Q3CScanState *)node;
    CustomScan *cs = (CustomScan *)node->ss.ps.plan;
    LOCKMODE lockmode = exec_rt_fetch(cs->scan.scanrelid, estate)->rellockmode;
    ListCell *lc;
    int i = 0;

#if PG_VERSION_NUM < 160000
    {
        /* Before PG16 CustomScanState has no slotOps: the core has made a
         * virtual scan slot, which index_getnext_slot cannot fill. Replace it
         * with a slot of the table AM's type and rebuild what ExecInitCustomScan
         * compiled for the virtual slot (projection and qual, whose tuple
         * deforming steps depend on the scan slot type). */
        Relation heap = node->ss.ss_currentRelation;
        ExecInitScanTupleSlot(estate, &node->ss, RelationGetDescr(heap), table_slot_callbacks(heap));
        ExecAssignScanProjectionInfoWithVarno(&node->ss, cs->scan.scanrelid);
        node->ss.ps.qual = ExecInitQual(cs->scan.plan.qual, (PlanState *)node);
    }
#endif
    st->indexrel = index_open(st->indexoid, lockmode);
    st->args = palloc(sizeof(ExprState *) * Max(st->nargs, 1));
    foreach (lc, cs->custom_exprs)
        st->args[i++] = ExecInitExpr((Expr *)lfirst(lc), &node->ss.ps);
    Assert(i == st->nargs);
    ScanKeyInit(&st->keys[0], 1, BTGreaterEqualStrategyNumber, F_INT8GE, Int64GetDatum(0));
    ScanKeyInit(&st->keys[1], 1, BTLessEqualStrategyNumber, F_INT8LE, Int64GetDatum(0));
    rs_init(&st->rs, 256);
    st->need = true;
    st->open = false;
}

static void q3c_compute_ranges(Q3CScanState *st)
{
    ExprContext *econtext = st->css.ss.ps.ps_ExprContext;
    MemoryContext oldcxt;
    int r, j;

    st->rs.n = 0;
    for (r = 0; r < st->nregions; r++)
    {
        Datum v[7];
        bool nulls[7];
        int n = q3c_region_nargs(st->kinds[r]);
        for (j = 0; j < n; j++)
            v[j] = ExecEvalExprSwitchContext(st->args[st->argstart[r] + j], econtext, &nulls[j]);
        oldcxt = MemoryContextSwitchTo(econtext->ecxt_per_tuple_memory);
        q3c_region_ranges(st->kinds[r], st->flags[r], v, nulls, &st->rs);
        MemoryContextSwitchTo(oldcxt);
    }
    rs_normalize(&st->rs);
    st->cur = 0;
    st->open = false;
    st->need = false;
    st->nranges_total += st->rs.n;
    st->nscans += 1;
}

static TupleTableSlot *q3c_next(ScanState *ss)
{
    Q3CScanState *st = (Q3CScanState *)ss;
    TupleTableSlot *slot = ss->ss_ScanTupleSlot;

    if (st->need)
        q3c_compute_ranges(st);
    for (;;)
    {
        if (!st->open)
        {
            if (st->cur >= st->rs.n)
                return ExecClearTuple(slot);
            st->keys[0].sk_argument = Int64GetDatum(st->rs.r[st->cur].lo);
            st->keys[1].sk_argument = Int64GetDatum(st->rs.r[st->cur].hi);
            if (st->iscan == NULL)
#if PG_VERSION_NUM >= 190000
                st->iscan = index_beginscan(ss->ss_currentRelation, st->indexrel, ss->ps.state->es_snapshot, NULL,
                                            2, 0, ScanRelIsReadOnly(ss) ? SO_HINT_REL_READ_ONLY : SO_NONE);
#elif PG_VERSION_NUM >= 180000
                st->iscan = index_beginscan(ss->ss_currentRelation, st->indexrel, ss->ps.state->es_snapshot, NULL,
                                            2, 0);
#else
                st->iscan = index_beginscan(ss->ss_currentRelation, st->indexrel, ss->ps.state->es_snapshot, 2, 0);
#endif
            index_rescan(st->iscan, st->keys, 2, NULL, 0);
            st->open = true;
        }
        if (index_getnext_slot(st->iscan, ForwardScanDirection, slot))
            return slot;
        st->open = false;
        st->cur++;
    }
}

static bool q3c_recheck(ScanState *ss, TupleTableSlot *slot)
{
    return true; /* btree range conditions are exact; the qual rechecks */
}

static TupleTableSlot *q3c_exec(CustomScanState *node)
{
    return ExecScan(&node->ss, (ExecScanAccessMtd)q3c_next, (ExecScanRecheckMtd)q3c_recheck);
}

static void q3c_rescan(CustomScanState *node)
{
    Q3CScanState *st = (Q3CScanState *)node;
    st->need = true;
    st->open = false;
    ExecScanReScan(&node->ss);
}

static void q3c_end(CustomScanState *node)
{
    Q3CScanState *st = (Q3CScanState *)node;
    if (st->iscan)
        index_endscan(st->iscan);
    if (st->indexrel)
        index_close(st->indexrel, NoLock);
}

static void q3c_explain(CustomScanState *node, List *ancestors, ExplainState *es)
{
    Q3CScanState *st = (Q3CScanState *)node;
    StringInfoData buf;
    int i;

    ExplainPropertyText("Q3C Index", get_rel_name(st->indexoid), es);
    initStringInfo(&buf);
    for (i = 0; i < st->nregions; i++)
        appendStringInfo(&buf, "%s%s", i ? " OR " : "", q3c_kind_names[st->kinds[i]]);
    ExplainPropertyText("Q3C Region", buf.data, es);
    if (es->analyze && st->nscans > 0)
        ExplainPropertyFloat("Q3C Ranges per Scan", NULL, st->nranges_total / st->nscans, 1, es);
}

/* ------------------------------------------------------------------------ */
void _PG_init(void)
{
    DefineCustomBoolVariable("q3c.enable_rangescan", "Enables the Q3C Range Scan access path.", NULL,
                             &q3c_enable_rangescan, true, PGC_USERSET, 0, NULL, NULL, NULL);
    DefineCustomRealVariable("q3c.default_radius",
                             "Region radius (degrees) assumed in estimates when it is not known at plan time.",
                             NULL, &q3c_default_radius, 0.1, 0, 180, PGC_USERSET, 0, NULL, NULL, NULL);
    DefineCustomRealVariable("q3c.default_join_radius",
                             "Join radius (degrees) assumed in estimates when it is not known at plan time.", NULL,
                             &q3c_default_join_radius, 1.0 / 3600, 0, 180, PGC_USERSET, 0, NULL, NULL, NULL);
#if PG_VERSION_NUM >= 150000
    MarkGUCPrefixReserved("q3c");
#endif

    memset(&q3c_path_methods, 0, sizeof(q3c_path_methods));
    q3c_path_methods.CustomName = Q3C_SCAN_NAME;
    q3c_path_methods.PlanCustomPath = q3c_plan_path;

    memset(&q3c_scan_methods, 0, sizeof(q3c_scan_methods));
    q3c_scan_methods.CustomName = Q3C_SCAN_NAME;
    q3c_scan_methods.CreateCustomScanState = q3c_create_scan_state;
    RegisterCustomScanMethods(&q3c_scan_methods);

    memset(&q3c_exec_methods, 0, sizeof(q3c_exec_methods));
    q3c_exec_methods.CustomName = Q3C_SCAN_NAME;
    q3c_exec_methods.BeginCustomScan = q3c_begin;
    q3c_exec_methods.ExecCustomScan = q3c_exec;
    q3c_exec_methods.EndCustomScan = q3c_end;
    q3c_exec_methods.ReScanCustomScan = q3c_rescan;
    q3c_exec_methods.ExplainCustomScan = q3c_explain;

    prev_set_rel_pathlist_hook = set_rel_pathlist_hook;
    set_rel_pathlist_hook = q3c_set_rel_pathlist;
}
