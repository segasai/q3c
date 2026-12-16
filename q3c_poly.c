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

/* For each projected vertex i, store dX[i] = X[i+1] - X[i] and
 * dY[i] = Y[i+1] - Y[i]. The last edge goes back to vertex zero. */
static void prepare_poly_edges(q3c_face_poly *qp)
{
    int n = qp->n - 1;
    int i;
    q3c_coord_t *dX = qp->ax;
    q3c_coord_t *dY = qp->ay;
    q3c_coord_t *X = qp->x;
    q3c_coord_t *Y = qp->y;

    for (i = 0; i < n; i++)
    {
        dX[i] = X[i + 1] - X[i];
        dY[i] = Y[i + 1] - Y[i];
    }
    dX[i] = X[0] - X[i];
    dY[i] = Y[0] - Y[i];
}

/* A ray from (X0,Y0) towards increasing X crosses an odd number of edges
 * for an interior point. Count only one endpoint of each edge in Y so
 * that a crossing at a shared vertex is counted once. */
static int q3c_check_point_in_poly(const q3c_face_poly *qp, q3c_coord_t X0, q3c_coord_t Y0)
{
    int i, n = qp->n;
    const q3c_coord_t *Y = qp->y;
    const q3c_coord_t *X = qp->x;
    const q3c_coord_t *dX = qp->ax;
    const q3c_coord_t *dY = qp->ay;
    int result = !Q3C_DISJUNCT;
    for (i = 0; i < n; i++)
    {
        int j = (i + 1) % n;

        /* Skip edges that do not cross Y0, including horizontal edges. */
        if ((Y[i] >= Y0) == (Y[j] >= Y0))
            continue;

        if (X0 - X[i] < (Y0 - Y[i]) / dY[i] * dX[i])
            result = !result;
    }
    return !result;
}

void q3c_get_minmax_poly(const q3c_face_poly *qp, q3c_coord_t *Xmin, q3c_coord_t *Xmax,
                         q3c_coord_t *Ymin, q3c_coord_t *Ymax)
{
    /* Compute the bounding box of the polygon in the current face */
    int i;
    const int n = qp->n;
    const q3c_coord_t *X = qp->x, *Y = qp->y;
    q3c_coord_t t;
    q3c_coord_t minX, maxX, minY, maxY;

    minX = X[0];
    maxX = X[0];
    minY = Y[0];
    maxY = Y[0];

    for (i = 1; i < n; i++)
    {
        t = X[i];
        if (t > maxX)
        {
            maxX = t;
        }
        else if (t < minX)
        {
            minX = t;
        }

        t = Y[i];

        if (t > maxY)
        {
            maxY = t;
        }
        else if (t < minY)
        {
            minY = t;
        }
    }

    *Xmin = minX;
    *Xmax = maxX;
    *Ymin = minY;
    *Ymax = maxY;
}

/* The array in[] holds n ordered 3D vertices. Use Sutherland-Hodgman
 * clipping against one plane, keeping the side where
 *     d(p) = dot(normal, p) + offset >= 0.
 * Here normal is perpendicular to the cutting plane. For example, with
 * zero offset, (1,-1,0) keeps x >= y. This is just one of the four
 * conditions for the +x face. Its face normal is (1,0,0).
 *
 * Visit every edge a -> b, including the last vertex back to the first.
 * Keep a if it is inside or on the plane. If the endpoints are strictly
 * on opposite sides, also insert the crossing. Along a + u*(b-a), d
 * varies linearly from da to db, so the crossing is at u = da/(da-db).
 * A vertex on the plane is already kept and needs no extra crossing.
 *
 * Write vertices in order to out[] and return their count (zero if empty).
 * A cut can add vertices, so writing into in[] could overwrite unread
 * input. For successive cuts the caller swaps the roles of two arrays,
 * using the output of each cut as the next input. */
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
 * The input vertices v[] stay fixed. We clip a second polygon whose
 * interior and boundary represent all possible hemisphere centres still
 * under consideration on one cube face. Initially it is the whole square
 * -1 <= X,Y <= 1, since every direction on that face can be written as
 * h = (1,X,Y) up to a positive scale factor.
 *
 * Each input vertex (a,b,c) in this frame requires a + b*X + c*Y >= eps.
 * For example, (0,1,0) keeps X >= eps, then (0,0,1) keeps Y >= eps
 * within that remaining region. After the last cut every point left
 * satisfies all vertices. If the polygon becomes empty, try the next
 * face. The six faces cover all possible directions of h.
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
        /* Dividing the Cartesian vector by cos(dec) gives the same
         * direction with z = tan(dec). This matches q3c_ang2XY on
         * equatorial faces. Near the 45 degree face boundary the rounding
         * difference between tan(dec) and sin(dec)/cos(dec) can change
         * which side of a polygon edge a point falls on. Near the poles
         * keep the original vector to avoid large tangents. */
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

        /* Cut k reads buf[k % 2] and writes the remaining vertices to
         * the other array. The four cuts go 0 -> 1 -> 0 -> 1 -> 0,
         * so any vertices left to project are in buf[0]. */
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
        prepare_poly_edges(face);
    }
    return 0;
}

/* Test the square centred at (Xc,Yc) with side length size in face
 * coordinates. Return Q3C_PARTIAL if a polygon edge touches, crosses or
 * lies inside the square. Otherwise the centre tells us whether the
 * whole square is inside (Q3C_COVER) or outside (Q3C_DISJUNCT). */
int q3c_poly_cover_check(const q3c_face_poly *qp, q3c_coord_t Xc, q3c_coord_t Yc, q3c_coord_t size)
{
    /* Expand the square by 1e-14 on each side so roundoff near a
     * boundary favours further testing over dropping a possible match. */
    const q3c_coord_t h = size / 2 + 1e-14;
    int i;

    for (i = 0; i < qp->n; i++)
    {
        const q3c_coord_t X = qp->x[i] - Xc, Y = qp->y[i] - Yc;
        const q3c_coord_t dX = qp->ax[i], dY = qp->ay[i];

        /* After subtracting the centre, the square spans [-h,h] on
         * each axis. If both vertices are left of -h, the entire edge
         * is left of the square. The same test applies to the other sides. */
        if ((X < -h && X + dX < -h) || (X > h && X + dX > h) ||
            (Y < -h && Y + dY < -h) || (Y > h && Y + dY > h))
            continue;
        /* The edge now overlaps the square in both X and Y. It can still
         * miss a corner. Project onto the perpendicular (dY,-dX) to check.
         * The edge projects to X*dY-Y*dX and the square spans the interval
         * from -h*(|dX|+|dY|) to h*(|dX|+|dY|). */
        if (q3c_fabs(X * dY - Y * dX) <= h * (q3c_fabs(dX) + q3c_fabs(dY)))
            return Q3C_PARTIAL;
    }
    return q3c_check_point_in_poly(qp, Xc, Yc) ? Q3C_COVER : Q3C_DISJUNCT;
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
