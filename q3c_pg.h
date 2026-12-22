/*
       Copyright (C) 2004-2026 Sergey Koposov

    This file is part of Q3C.  See COPYING for the licence (GPL v2 or later).

    Declarations shared between the PostgreSQL-facing translation units
    (q3c.c and q3c_planner.c).
 */
#ifndef Q3C_PG_H
#define Q3C_PG_H

#include "postgres.h"
#include "utils/array.h"
#include "utils/geo_decls.h"
#include "common.h"

/* Polygon argument conversion; both raise the established q3c errors. */
void convert_pgarray2poly(ArrayType *poly_arr, q3c_poly *poly);
void convert_pgpoly2poly(POLYGON *input, q3c_poly *poly);
void prepare_poly_or_error(const q3c_poly *poly, q3c_prepared_poly *prepared);

#endif /* Q3C_PG_H */
