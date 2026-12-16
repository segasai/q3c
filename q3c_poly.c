/*
       Copyright (C) 2004-2026 Sergey Koposov

    Email:  skoposov AT ed DOT ac DOT uk

    This file is part of Q3C.

    Q3C is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    Q3C is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Q3C; if not, write to the Free Software
    Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "common.h"

static void prepare_edges(q3c_face_poly *qp)
{
    /* Compute the sides of the polygon for a given projection */
    int n = qp->n - 1;
    int i;
    q3c_coord_t *ax = qp->ax;
    q3c_coord_t *ay = qp->ay;
    q3c_coord_t *x = qp->x;
    q3c_coord_t *y = qp->y;

    for (i = 0; i < n; i++)
    {
        ax[i] = x[i + 1] - x[i];
        ay[i] = y[i + 1] - y[i];
    }
    ax[i] = x[0] - x[i];
    ay[i] = y[0] - y[i];
}

/* A ray from (x0,y0) towards increasing X crosses an odd number of edges
 * for an interior point. Count only one endpoint of each edge in Y so
 * that a crossing at a shared vertex is counted once. */
static int q3c_check_point_in_poly(const q3c_face_poly *qp, q3c_coord_t x0, q3c_coord_t y0)
{
    int i, n = qp->n;
    const q3c_coord_t *y = qp->y;
    const q3c_coord_t *x = qp->x;
    const q3c_coord_t *ax = qp->ax;
    const q3c_coord_t *ay = qp->ay;
    int result = !Q3C_DISJUNCT;
    for (i = 0; i < n; i++)
    {
        if (((y0 <= y[i]) == (y0 > y[(i + 1) % n])) && ((x0 - x[i]) < (y0 - y[i]) * ax[i] / ay[i]))
        {
            result = !result;
        }
    }
    return !result;
}

void q3c_get_minmax_poly(const q3c_face_poly *qp, q3c_coord_t *xmin, q3c_coord_t *xmax,
                         q3c_coord_t *ymin, q3c_coord_t *ymax)
{
    /* Compute the bounding box of the polygon in the current face */
    int i;
    const int n = qp->n;
    const q3c_coord_t *x = qp->x, *y = qp->y;
    q3c_coord_t t;
    q3c_coord_t xmi, xma, ymi, yma;

    xmi = x[0];
    xma = x[0];
    ymi = y[0];
    yma = y[0];

    for (i = 1; i < n; i++)
    {
        t = x[i];
        if (t > xma)
        {
            xma = t;
        }
        else if (t < xmi)
        {
            xmi = t;
        }

        t = y[i];

        if (t > yma)
        {
            yma = t;
        }
        else if (t < ymi)
        {
            ymi = t;
        }
    }

    *xmin = xmi;
    *xmax = xma;
    *ymin = ymi;
    *ymax = yma;
}

/* The input in[] holds n ordered 3D vertices. Clip the polygon to the
 * side of the plane where d(p) = dot(normal, p) + offset >= 0
 * (Sutherland-Hodgman). Write the vertices in order to a separate buffer
 * out[] and return their count, or zero if nothing remains.
 *
 * Visit every edge a -> b, including the last vertex back to the first.
 * Keep a if it is inside or on the plane. If the endpoints are strictly
 * on opposite sides, also insert the crossing. Along a + u*(b-a), d
 * varies linearly from da to db, so the crossing is at u = da/(da-db).
 * A vertex on the plane is already kept and needs no extra crossing. */
static int clip_plane(int n, const q3c_coord_t in[][3], q3c_coord_t out[][3], const q3c_coord_t normal[3],
                      q3c_coord_t offset)
{
    int i, j, count = 0;

    for (i = 0; i < n; i++)
    {
        const q3c_coord_t *a = in[i], *b = in[(i + 1) % n];
        const q3c_coord_t da = normal[0] * a[0] + normal[1] * a[1] + normal[2] * a[2] + offset;
        const q3c_coord_t db = normal[0] * b[0] + normal[1] * b[1] + normal[2] * b[2] + offset;

        if (da >= 0)
        {
            for (j = 0; j < 3; j++)
                out[count][j] = a[j];
            count++;
        }
        if ((da > 0 && db < 0) || (da < 0 && db > 0))
        {
            for (j = 0; j < 3; j++)
                out[count][j] = (da * b[j] - db * a[j]) / (da - db);
            count++;
        }
    }
    return count;
}

/* Return 1 if some direction h is less than 90 degrees from every vertex,
 * i.e. h . v[i] > 0 for all i. Try the first vertex as h for a quick
 * success on small polygons. A failed guess, even the average direction,
 * cannot rule out other centres.
 *
 * Search all possible centres by considering each cube face in turn.
 * In that face's coordinates any candidate h can be scaled to (1,X,Y)
 * with X,Y in [-1,1]. A vertex (a,b,c) requires a + b*X + c*Y > 0.
 * This cuts the square of candidate centres along a straight line.
 * After each cut the remaining points satisfy every vertex seen so far.
 * Any nonempty result after the last cut gives a valid centre.
 *
 * The small positive margin rejects antipodal pairs despite roundoff.
 * Each cut adds at most one vertex to the convex region of candidates. */
static int in_hemisphere(int n, const q3c_coord_t v[][3])
{
    const q3c_coord_t eps = 1e-14;
    int i, f;
    for (i = 0; i < n; i++)
        if (v[0][0] * v[i][0] + v[0][1] * v[i][1] + v[0][2] * v[i][2] <= eps)
            break;
    if (i == n)
        return 1;

    for (f = 0; f < 6; f++)
    {
        q3c_coord_t buf[2][2 * (Q3C_MAX_N_POLY_VERTEX + 4)][3] = {{{1, -1, -1}, {1, 1, -1}, {1, 1, 1}, {1, -1, 1}}};
        int count = 4;

        for (i = 0; i < n && count; i++)
        {
            q3c_coord_t normal[3];
            q3c_to_face_frame(f, v[i], normal);
            count = clip_plane(count, buf[i % 2], buf[1 - i % 2], normal, -eps);
            /* Guard the next cut even if rounding destroys convexity. */
            if (count > Q3C_MAX_N_POLY_VERTEX + 4)
                return 0;
        }
        if (count)
            return 1;
    }
    return 0;
}

/* Convert the input RA/Dec vertices to 3D directions and check that they
 * fit in an open hemisphere. Return 1 if this fails. Otherwise clip the
 * polygon to each face, project the resulting vertices and store them
 * with their edge vectors in prepared. Return 0 on success.
 *
 * On the +x face, x is the largest component in magnitude and is positive.
 * Thus x >= |y| and x >= |z|. We apply four cuts, keeping points where
 * x+y, x-y, x+z and x-z are each nonnegative. Only then do we divide by x
 * to get the face coordinates (y/x, z/x). For the other faces,
 * q3c_to_face_frame permutes and flips axes so the same four cuts work.
 *
 * The straight segment joining two 3D vertices lies in the plane through
 * those vertices and the origin. Seen from the origin it traces the
 * shorter great circle arc, so linear interpolation gives the direction
 * where that arc crosses a face edge. */
int q3c_prepare_poly(const q3c_poly *poly, q3c_prepared_poly *prepared)
{
    /* Move the cuts just outside the face to protect points on seams.
     * Near a hemisphere x can be tiny, so the relative margin alone can
     * fall below the absolute error of interpolating unit-scale inputs.
     * Keep 2*pad below the hemisphere margin since any survivor with
     * x <= 0 would have |x|+|y|+|z| <= 2*pad. */
    const q3c_coord_t lim = 1 + 1e-12;
    const q3c_coord_t pad = 2e-15;
    const q3c_coord_t normals[4][3] = {{lim, 1, 0}, {lim, -1, 0}, {lim, 0, 1}, {lim, 0, -1}};
    const int n = poly->n;
    const q3c_coord_t *ra = poly->ra, *dec = poly->dec;
    q3c_coord_t v[Q3C_MAX_N_POLY_VERTEX][3], buf[2][Q3C_MAX_N_FACE_VERTEX][3], sa, ca, sd, cd;
    int i, k, f, nin;

    for (i = 0; i < n; i++)
    {
        q3c_sincos(ra[i] * Q3C_DEGRA, sa, ca);
        /* Positive rescaling of each ray leaves the great-circle arcs
         * unchanged. Near the equator use tan(dec) directly, as in
         * q3c_ang2XY, to avoid losing a bit at the 45 degree face edge.
         * Keep the components bounded near the poles. */
        if (q3c_fabs(dec[i]) <= 45)
        {
            cd = 1;
            sd = q3c_tan(dec[i] * Q3C_DEGRA);
        }
        else
        {
            q3c_sincos(dec[i] * Q3C_DEGRA, sd, cd);
        }
        v[i][0] = cd * ca;
        v[i][1] = cd * sa;
        v[i][2] = sd;
    }
    if (!in_hemisphere(n, v))
        return 1;

    for (f = 0; f < 6; f++)
    {
        q3c_face_poly *face = &prepared->faces[f];
        for (i = 0; i < n; i++)
            q3c_to_face_frame(f, v[i], buf[0][i]);

        /* Alternate the buffers. After four cuts the result is in buf[0]. */
        nin = n;
        for (k = 0; k < 4 && nin; k++)
            nin = clip_plane(nin, buf[k % 2], buf[1 - k % 2], normals[k], pad);

        face->n = nin >= 3 ? nin : 0;
        if (!face->n)
            continue;
        for (i = 0; i < face->n; i++)
        {
            face->x[i] = buf[0][i][1] / buf[0][i][0];
            face->y[i] = buf[0][i][2] / buf[0][i][0];
        }
        prepare_edges(face);
    }
    return 0;
}

/* Classify a square cell on one face. Any edge meeting the cell makes it
 * partial, including an edge entirely inside the cell. If no edge meets
 * the cell, every point has the same membership as the centre. */
int q3c_poly_cover_check(const q3c_face_poly *qp, q3c_coord_t xc, q3c_coord_t yc, q3c_coord_t size)
{
    /* Expand each side by 1e-14 in face coordinates so roundoff near a
     * touch favours a partial cell over incorrectly dropping a match. */
    const q3c_coord_t h = size / 2 + 1e-14;
    int i;

    for (i = 0; i < qp->n; i++)
    {
        const q3c_coord_t x = qp->x[i] - xc, y = qp->y[i] - yc;
        const q3c_coord_t dx = qp->ax[i], dy = qp->ay[i];

        /* With the cell centred at (0,0), each axis spans [-h,h]. If
         * both endpoints lie beyond the same side, the segment misses. */
        if ((x < -h && x + dx < -h) || (x > h && x + dx > h) ||
            (y < -h && y + dy < -h) || (y > h && y + dy > h))
            continue;
        /* The segment now overlaps the cell on both coordinate axes.
         * The last possible separating axis is perpendicular to the edge.
         * On (dy,-dx) the whole edge projects to x*dy-y*dx and the cell
         * spans [-h*(|dx|+|dy|), h*(|dx|+|dy|)]. */
        if (q3c_fabs(x * dy - y * dx) <= h * (q3c_fabs(dx) + q3c_fabs(dy)))
            return Q3C_PARTIAL;
    }
    return q3c_check_point_in_poly(qp, xc, yc) ? Q3C_COVER : Q3C_DISJUNCT;
}

/* Only the piece on the point's own face can contain it. */
int q3c_check_sphere_point_in_poly(struct q3c_prm *hprm, const q3c_prepared_poly *prepared,
                                   q3c_coord_t ra, q3c_coord_t dec)
{
    q3c_coord_t X, Y;
    q3c_ipix_t ipix;
    char face_num;
    const q3c_face_poly *face;

    q3c_ang2ipix_xy(hprm, ra, dec, &face_num, &ipix, &X, &Y);
    face = &prepared->faces[(int)face_num];
    if (!face->n)
        return Q3C_DISJUNCT;
    return q3c_check_point_in_poly(face, X, Y);
}
