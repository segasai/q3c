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

void q3c_prepare_poly(q3c_poly *qp)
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

int q3c_check_point_in_poly(q3c_poly *qp, q3c_coord_t x0, q3c_coord_t y0)
/* Implementation of the crossing algorithm */
{
    int i, n = qp->n;
    q3c_coord_t *y = qp->y;
    q3c_coord_t *x = qp->x;
    q3c_coord_t *ax = qp->ax;
    q3c_coord_t *ay = qp->ay;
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

void q3c_get_minmax_poly(q3c_poly *qp, q3c_coord_t *xmin, q3c_coord_t *xmax, q3c_coord_t *ymin, q3c_coord_t *ymax)
{
    /* Compute the bounding box of the polygon in the current face */
    int i;
    const int n = qp->n;
    q3c_coord_t *x = qp->x, *y = qp->y, t;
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

/* Sutherland-Hodgman clipping against normal . p + offset >= 0. Keep vertices
 * on the plane once, interpolating only for strict sign changes. */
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

/* A separating direction h must satisfy h . v[i] > 0 for every vertex.
 * Try the first vertex first. Otherwise search the six cube faces for h:
 * on each h = (1,X,Y), so each constraint clips a convex square by a line
 * (at most n+4 vertices). Leave a small margin to reject antipodal pairs
 * even when their Cartesian coordinates have rounded asymmetrically. */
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

/* Clip the spherical polygon (n vertices ra, dec in degrees, joined by great
 * circle arcs) to each of the six face pyramids and project the pieces onto
 * their faces (COORDINATES.md section 3).
 * The polygon must lie within an open hemisphere: then its inside is the side
 * which does not contain the opposite hemisphere, and the piece on face f is
 * the polygon clipped by the four planes |t1| <= t0, |t2| <= t0, where
 * t = (v.n_f, v.u_f, v.w_f). The clipping is done in 3D (Sutherland-Hodgman,
 * interpolating linearly along the chords, which project onto the great
 * circle arcs), so it is exact and needs no projection of the vertices far
 * from the face. Keep the cuts just outside the face to protect seams.
 * Near a hemisphere the relative margin shrinks with t0, but interpolation
 * of unit-scale coordinates still incurs absolute roundoff. Add a small
 * absolute margin before projection. Keep 2*pad below the hemisphere
 * margin since any survivor with t0 <= 0 would have |t0|+|t1|+|t2| <= 2*pad.
 * Returns 1 if the polygon does not lie within an open hemisphere.
 */
char q3c_poly_to_faces(int n, const q3c_coord_t *ra, const q3c_coord_t *dec, q3c_poly_faces *pf)
{
    const q3c_coord_t lim = 1 + 1e-12;
    const q3c_coord_t pad = 2e-15;
    q3c_coord_t v[Q3C_MAX_N_POLY_VERTEX][3], buf[2][Q3C_MAX_N_FACE_VERTEX][3], sa, ca, sd, cd;
    int i, k, f, nin;
    q3c_poly qp;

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
        for (i = 0; i < n; i++)
        {
            q3c_to_face_frame(f, v[i], buf[0][i]);
        }
        /* Clip to |t1|, |t2| <= lim * t0 + pad. */
        nin = n;
        for (k = 0; k < 4 && nin; k++)
        {
            q3c_coord_t normal[3] = {lim, 0, 0};
            normal[1 + k / 2] = (k % 2) ? -1 : 1;
            nin = clip_plane(nin, buf[k % 2], buf[1 - k % 2], normal, pad);
        }
        /* fewer than 3 vertices means the polygon only touches the face */
        pf->n[f] = (nin >= 3) ? nin : 0;
        for (i = 0; i < pf->n[f]; i++)
        {
            pf->x[f][i] = buf[0][i][1] / buf[0][i][0];
            pf->y[f][i] = buf[0][i][2] / buf[0][i][0];
        }
        q3c_face_poly(pf, f, &qp);
        if (qp.n > 0)
        {
            q3c_prepare_poly(&qp);
        }
    }
    return 0;
}

/* The piece of the polygon on face face_num */
void q3c_face_poly(q3c_poly_faces *pf, char face_num, q3c_poly *qp)
{
    qp->n = pf->n[(int)face_num];
    qp->x = pf->x[(int)face_num];
    qp->y = pf->y[(int)face_num];
    qp->ax = pf->ax[(int)face_num];
    qp->ay = pf->ay[(int)face_num];
}

/* If no edge intersects the square, the centre classifies the whole
 * square. Test the separating axes of the square and of each segment.
 * This also catches a polygon contained in one cell and concave notches
 * between interior corners, without dividing by horizontal/vertical slopes. */
int q3c_poly_cover_check(q3c_poly *qp, q3c_coord_t xc, q3c_coord_t yc, q3c_coord_t size)
{
    const q3c_coord_t h = size / 2 + 1e-14;
    int i;

    for (i = 0; i < qp->n; i++)
    {
        const q3c_coord_t x = qp->x[i] - xc, y = qp->y[i] - yc;
        const q3c_coord_t dx = qp->ax[i], dy = qp->ay[i];

        if ((x < -h && x + dx < -h) || (x > h && x + dx > h) ||
            (y < -h && y + dy < -h) || (y > h && y + dy > h))
            continue;
        if (q3c_fabs(x * dy - y * dx) <= h * (q3c_fabs(dx) + q3c_fabs(dy)))
            return Q3C_PARTIAL;
    }
    return q3c_check_point_in_poly(qp, xc, yc) ? Q3C_COVER : Q3C_DISJUNCT;
}

/* Check whether the point (ra0, dec0) is inside the polygon (n vertices ra,
 * dec). With invocation == 0 the polygon is clipped to the faces and stored
 * in pf, otherwise pf from a previous call with the same polygon is used.
 * *too_large is set if the polygon does not lie within a hemisphere.
 */
int q3c_check_sphere_point_in_poly(struct q3c_prm *hprm, int n, const q3c_coord_t *ra, const q3c_coord_t *dec,
                                   q3c_coord_t ra0, q3c_coord_t dec0, char *too_large, int invocation,
                                   q3c_poly_faces *pf)
{
    q3c_coord_t X, Y;
    q3c_ipix_t ipix;
    char face_num;
    q3c_poly qp;

    if (invocation == 0 && q3c_poly_to_faces(n, ra, dec, pf))
    {
        *too_large = 1;
        return Q3C_DISJUNCT;
    }
    q3c_ang2ipix_xy(hprm, ra0, dec0, &face_num, &ipix, &X, &Y);
    q3c_face_poly(pf, face_num, &qp);
    if (qp.n == 0)
    {
        return Q3C_DISJUNCT;
    }
    return q3c_check_point_in_poly(&qp, X, Y);
}
