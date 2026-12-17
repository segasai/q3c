/*
       Copyright (C) 2004-2026 Sergey Koposov

    Email: skoposov AT ed DOT ac DOT uk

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

#include <math.h>
#include <stdlib.h>

/* This is for compiling q3c stuff without postresql */
#ifdef Q3C_STANDALONE
#include <inttypes.h>
#include <stdint.h>
typedef int64_t int64;
#define INT64_FORMAT "%" PRId64
#define INT64CONST(x) INT64_C(x)
#else
#include "postgres.h"
#endif

#ifndef __STDC_FORMAT_MACROS
#define __STDC_FORMAT_MACROS
#endif
#include <inttypes.h>
#include <stdint.h>

#ifndef Q3C_COMMON_H
#define Q3C_COMMON_H

#ifndef q3c_ipix_t
/*#define q3c_ipix_t long long
   typedef long long q3c_ipix_t ;*/
typedef int64 q3c_ipix_t;
#endif /* q3c_ipix_t */

#ifndef Q3C_IPIX_FMT
#define Q3C_IPIX_FMT INT64_FORMAT
#define Q3C_CONST(c) INT64CONST(c)
#endif /* Q3C_IPIX_FMT */

#ifndef Q3C_MAX_IPIX
#define Q3C_MAX_IPIX ((((q3c_ipix_t)1 << 60) - 1) + ((q3c_ipix_t)1 << 60) + ((q3c_ipix_t)1 << 62))
/* This is maximum allowed ipix value
   101 + 1111111111111....111
         60 ones
 */
#endif /* Q3C_MAX_IPIX */

/* If You have not specified the Q3C_LONG_DOUBLE macro then we will use simple
   double functions */
#ifndef Q3C_LONG_DOUBLE
typedef double q3c_coord_t;
#define q3c_pow(a, b) pow(a, b)
#define q3c_fabs(a) fabs(a)
#define q3c_fmod(a, b) fmod(a, b)
#define q3c_cos(a) cos(a)
#define q3c_sin(a) sin(a)
#define q3c_asin(a) asin(a)
#define q3c_acos(a) acos(a)
#define q3c_sincos0(a, b, c) sincos(a, b, c)
#define q3c_tan(a) tan(a)
#define q3c_atan(a) atan(a)
#define q3c_atan2(a, b) atan2(a, b)
#define q3c_sqrt(a) sqrt(a)
#define q3c_log(a) log(a)
#define q3c_ilogb(a) ilogb(a)
#define q3c_ceil(a) ceil(a)
#define Q3C_COORD_FMT "%f"
#define Q3C_PI 3.1415926535897932384626433832795028841968
#define Q3C_2PI 6.2831853071795864769252867665590057683936
#define Q3C_PI_2 1.5707963267948966192313216916397514420984
#define Q3C_DEGRA 0.0174532925199432957692369076848861271344
#define Q3C_RADEG 57.2957795130823208767981548141051703324122
#define Q3C_LG2 0.6931471805599453094172321214581765680755
/*
   I really do not see the reason to set them as const ...
   const q3c_coord_t Q3C_PI=3.1415926535897932384626433832795028841968;
   const q3c_coord_t Q3C_2PI=6.2831853071795864769252867665590057683936;
   const q3c_coord_t Q3C_PI_2=1.5707963267948966192313216916397514420984;
   const q3c_coord_t Q3C_DEGRA=0.0174532925199432957692369076848861271344;
   const q3c_coord_t Q3C_RADEG=57.2957795130823208767981548141051703324122;
   const q3c_coord_t Q3C_LG2=0.6931471805599453094172321214581765680755;
 */
#else /* Q3C_LONG_DOUBLE */
typedef long double q3c_coord_t;
#define q3c_pow(a, b) powl(a, b)
#define q3c_fabs(a) fabsl(a)
#define q3c_fmod(a, b) fmodl(a, b)
#define q3c_cos(a) cosl(a)
#define q3c_sin(a) sinl(a)
#define q3c_asin(a) asinl(a)
#define q3c_acos(a) acosl(a)
#define q3c_sincos0(a, b, c) sincosl(a, b, c)
#define q3c_tan(a) tanl(a)
#define q3c_atan(a) atanl(a)
#define q3c_atan2(a, b) atan2l(a, b)
#define q3c_sqrt(a) sqrtl(a)
#define q3c_log(a) logl(a)
#define q3c_ilogb(a) ilogbl(a)
#define q3c_ceil(a) ceill(a)
#define Q3C_COORD_FMT "%.15Lf"
#define Q3C_PI 3.1415926535897932384626433832795028841968L
#define Q3C_2PI 6.2831853071795864769252867665590057683936L
#define Q3C_PI_2 1.5707963267948966192313216916397514420984L
#define Q3C_DEGRA 0.0174532925199432957692369076848861271344L
#define Q3C_RADEG 57.2957795130823208767981548141051703324122L
#define Q3C_LG2 0.6931471805599453094172321214581765680755L
#endif /* Q3C_LONG_DOUBLE */

#ifndef Q3C_CBITS
#define Q3C_CBITS sizeof(q3c_coord_t)
#endif /* Q3C_CBITS */

#ifndef Q3C_IBITS
#define Q3C_IBITS sizeof(q3c_ipix_t)
#endif /* Q3C_IBITS */

#ifndef Q3C_INTERLEAVED_NBITS
#define Q3C_INTERLEAVED_NBITS 16
#endif /* Q3C_INTERLEAVED_NBITS */

#ifndef Q3C_I1
#define Q3C_I1 (1 << (Q3C_INTERLEAVED_NBITS))
#endif /* Q3C_INTERLEAVED_NBITS */

/* this probably will work only in the case of long double variables ?? */

/*#define Q3C_PI    3.1415926535897932384626433832795029L
 #define q3c_2_PI  3.1415926535897932384626433832795029L
 #define Q3C_2PI 6.2831853071795864769252867665590058L
 #define Q3C_PI_2  1.5707963267948966192313216916397514L
 #define Q3C_DEGRA 0.01745329251994329576923690768488612L
 #define Q3C_RADEG 57.295779513082320876798154814105170L
 #define Q3C_LG2   0.301029995663981195213738894724493026768L
 #define Q3C_LG2   0.6931471805599453094172321214581765680755L*/
#define Q3C_INTERSECT(a, b, x, y) (((a <= y) && (a >= x)) || ((a < x) && (b >= x)))

#define Q3C_DISJUNCT 0 /* disjunct areas */
#define Q3C_PARTIAL 1  /* partial coverage */
#define Q3C_EDGE 1     /* point lie on the edge of the region */
#define Q3C_COVER 2    /* the point or the region is completely inside other */

#define Q3C_MAX_N_POLY_VERTEX 100
/* Maximal number of vertices in the polygon */

#define Q3C_NPARTIALS 50
/*length of the list of the partially covered ipix ranges*/

#define Q3C_NFULLS 50
/*length of the list of the fully covered ipix ranges*/

#define Q3C_NNEARBY 8
/*length of the list of nearby ipix range bounds*/

#define Q3C_MAX_DEPTH 4
/*the maximum depth of going down the quadtree when doing spatial searches */

#define Q3C_STACK_SIZE 11000
/* the size of the stacks for quadtrees when doing spatial searches */
/* !!!!!!!!!!!!! IMPORTANT !!!!!!!!!!!!!!!
 * Consider that the size of the stacks should directly depend on the
 * value of res_depth variable !
 * It seems that each of stacks should have the size 4*(2^(depth-1))
 */

#define Q3C_MAXRAD 35
/* maximum allowed radius for circles and ellipses */

#define Q3C_MINDISCR 1e-10
/* minimum possible value of the discriminant of the 2nd order curves,
    before we start assuming parabola or hyperbola
 */

#define UNWRAP_RA(ra) ((ra < 0) ? (q3c_fmod(ra, 360) + 360) : ((ra > 360) ? q3c_fmod(ra, 360) : ra))

#ifdef __USE_GNU
#define q3c_sincos(a, b, c) q3c_sincos0(a, &b, &c)
#else
#define q3c_sincos(a, b, c)                                                                                            \
    do                                                                                                                 \
    {                                                                                                                  \
        b = q3c_sin(a);                                                                                                \
        c = q3c_cos(a);                                                                                                \
    } while (0);
#endif

struct q3c_prm
{
    const q3c_ipix_t nside;
    const q3c_ipix_t *xbits;
    const q3c_ipix_t *ybits;
    const q3c_ipix_t *xbits1;
    const q3c_ipix_t *ybits1;
};
struct q3c_prm_write
{
    q3c_ipix_t nside;
    q3c_ipix_t *xbits;
    q3c_ipix_t *ybits;
    q3c_ipix_t *xbits1;
    q3c_ipix_t *ybits1;
};

/* quadtree square (ix, iy) of the level with n0 squares per face side */
struct q3c_square
{
    q3c_ipix_t ix, iy;
    int n0;
    char status;
};

#define SET_SQUARE(sq, x, y, n)                                                                                        \
    do                                                                                                                 \
    {                                                                                                                  \
        sq->ix = x;                                                                                                    \
        sq->iy = y;                                                                                                    \
        sq->n0 = n;                                                                                                    \
    } while (0);

/* Input vertices in degrees, in boundary order. The last vertex connects
 * back to the first. Only the first n entries of each array are used. */
typedef struct
{
    int n;
    q3c_coord_t ra[Q3C_MAX_N_POLY_VERTEX], dec[Q3C_MAX_N_POLY_VERTEX];
} q3c_poly;

/* A cut removes k vertices and adds at most 2 min(k,n-k) crossings.
 * Four cuts therefore leave at most (3/2)^4 n vertices, even for a
 * concave polygon whose intersection has several components. */
#define Q3C_MAX_N_FACE_VERTEX (6 * Q3C_MAX_N_POLY_VERTEX)

/* The part of a polygon on one face. n == 0 means the face is empty.
 * x[i], y[i] store the face coordinates X, Y of vertex i.
 * ax[i], ay[i] store the differences dX, dY to the next vertex. */
typedef struct
{
    int n;
    q3c_coord_t x[Q3C_MAX_N_FACE_VERTEX], y[Q3C_MAX_N_FACE_VERTEX];
    q3c_coord_t ax[Q3C_MAX_N_FACE_VERTEX], ay[Q3C_MAX_N_FACE_VERTEX];
} q3c_face_poly;

/* Prepare once with q3c_prepare_poly. Both the ipix range search and
 * point tests read these pieces directly, without copying the arrays. */
typedef struct
{
    q3c_face_poly faces[6];
} q3c_prepared_poly;

typedef struct
{
    q3c_coord_t ra;
    q3c_coord_t dec;
    q3c_coord_t rad;
} q3c_circle_region;

typedef struct
{
    q3c_coord_t ra;
    q3c_coord_t dec;
    q3c_coord_t rad; /* major axis */
    q3c_coord_t e;   /* eccentricity */
    q3c_coord_t PA;
} q3c_ellipse_region;

typedef enum
{
    Q3C_CIRCLE,
    Q3C_POLYGON,
    Q3C_ELLIPSE,
    Q3C_BOX
} q3c_region;

void init_q3c(struct q3c_prm_write *, q3c_ipix_t);

void init_q3c1(struct q3c_prm_write *, q3c_ipix_t);

void q3c_dump_prm(struct q3c_prm_write *, char *);

void q3c_ang2ipix(struct q3c_prm *, q3c_coord_t, q3c_coord_t, q3c_ipix_t *);

void q3c_ipix2ang(struct q3c_prm *, q3c_ipix_t, q3c_coord_t *, q3c_coord_t *);

q3c_coord_t q3c_pixarea(struct q3c_prm *hprm, q3c_ipix_t ipix, int depth);

void q3c_get_nearby_split(struct q3c_prm *, q3c_coord_t, q3c_coord_t, q3c_coord_t, q3c_ipix_t *, int);

int q3c_get_nearby(struct q3c_prm *, q3c_region, void *, q3c_ipix_t *);

void q3c_ang2ipix_xy(struct q3c_prm *hprm, q3c_coord_t ra, q3c_coord_t dec, char *out_face_num, q3c_ipix_t *ipix,
                     q3c_coord_t *x_out, q3c_coord_t *y_out);

char q3c_xy2facenum(q3c_coord_t x, q3c_coord_t y, char face_num0);

char q3c_get_facenum(q3c_coord_t, q3c_coord_t);

char q3c_in_box(q3c_coord_t ra, q3c_coord_t dec, q3c_coord_t ramin, q3c_coord_t decmin,
                q3c_coord_t ramax, q3c_coord_t decmax);

char q3c_in_ellipse(q3c_coord_t alpha, q3c_coord_t delta0, q3c_coord_t alpha1, q3c_coord_t delta01, q3c_coord_t d0,
                    q3c_coord_t e, q3c_coord_t PA0);

q3c_coord_t q3c_dist(q3c_coord_t, q3c_coord_t, q3c_coord_t, q3c_coord_t);

q3c_coord_t q3c_sindist(q3c_coord_t, q3c_coord_t, q3c_coord_t, q3c_coord_t);

/* The query functions return 0 on success and 1 when the produced ranges
 * could not fit in the output arrays; the latter should never happen and
 * must be reported by the caller as an internal error
 */
int q3c_radial_query(struct q3c_prm *hprm, q3c_coord_t ra0, q3c_coord_t dec0, q3c_coord_t rad,
                     q3c_ipix_t *out_ipix_arr_fulls, q3c_ipix_t *out_ipix_arr_partials);
int q3c_box_query(struct q3c_prm *hprm, q3c_coord_t ramin, q3c_coord_t decmin, q3c_coord_t ramax, q3c_coord_t decmax,
                  q3c_ipix_t *fulls, q3c_ipix_t *partials);
int q3c_ellipse_query(struct q3c_prm *hprm, q3c_coord_t ra0, q3c_coord_t dec0, q3c_coord_t majax, q3c_coord_t ell,
                      q3c_coord_t PA, q3c_ipix_t *out_ipix_arr_fulls, q3c_ipix_t *out_ipix_arr_partials);

int q3c_poly_query(struct q3c_prm *hprm, const q3c_prepared_poly *prepared,
                   q3c_ipix_t *out_ipix_arr_fulls, q3c_ipix_t *out_ipix_arr_partials);

/* Returns 0 on success, 1 if the vertices do not fit in an open hemisphere. */
int q3c_prepare_poly(const q3c_poly *poly, q3c_prepared_poly *prepared);

int q3c_check_sphere_point_in_poly(struct q3c_prm *hprm, const q3c_prepared_poly *prepared,
                                   q3c_coord_t ra, q3c_coord_t dec);

void q3c_to_face_frame(char face_num, const q3c_coord_t v[3], q3c_coord_t t[3]);

int q3c_poly_cover_check(const q3c_face_poly *qp, q3c_coord_t Xc, q3c_coord_t Yc, q3c_coord_t size);

void q3c_get_minmax_poly(const q3c_face_poly *qp, q3c_coord_t *Xmin, q3c_coord_t *Xmax,
                         q3c_coord_t *Ymin, q3c_coord_t *Ymax);

char q3c_get_region_facenum(q3c_region region, const void *data);

q3c_ipix_t q3c_xiyi2ipix(const q3c_ipix_t nside, const q3c_ipix_t *xbits, const q3c_ipix_t *ybits, char face_num,
                         q3c_ipix_t xi, q3c_ipix_t yi);

void q3c_multi_face_check(q3c_coord_t *xmin0, q3c_coord_t *ymin0, q3c_coord_t *xmax0, q3c_coord_t *ymax0,
                          q3c_coord_t *points, char *multi_flag);

char q3c_too_big_check(q3c_region region, void *region_data);

void q3c_get_version(char *, int);
#endif /*  Q3C_COMMON_H  */
