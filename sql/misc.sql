select round(q3c_dist(1,2,3,4)::numeric,10);
select round(q3c_dist(null,null,3,4)::numeric,10);
select round(q3c_sindist(1,2,3,4)::numeric,10);
select round(q3c_sindist(null,null,3,4)::numeric,10);
select round(q3c_dist_pm(1,2,3,4,1,2000,1,0,2005)::numeric,10);
select round(q3c_sindist_pm(1,2,3,4,1,2000,1,0,2005)::numeric,10);
select round(q3c_dist_pm(1,2,3,4,1,2000,null,0,2005)::numeric,10);
select round(q3c_sindist_pm(1,2,3,4,1,2000,null,0,2005)::numeric,10);
select round(q3c_dist_pm(1,2,3,null,1,2000,0,0,2005)::numeric,10);
select round(q3c_sindist_pm(1,2,3,null,1,2000,0,0,2005)::numeric,10);
-- tiny cone near the pole used to drop its own centre (issue #51)
select q3c_radial_query(226.88753647119157, 76.232289097380033, 226.88753647119157, 76.232289097380033, 2.677e-08);
-- polygon cache must not reuse a quad's edges for a triangle sharing its first 3 vertices (issue #53)
select q3c_in_poly(9.5, 10.5, p) from (values (ARRAY[9,9, 11,9, 11,11, 9,11]::double precision[]), (ARRAY[9,9, 11,9, 11,11]::double precision[])) as t(p);
select q3c_in_poly(9.5, 10.5, p) from (values ('((9,9),(11,9),(11,11),(9,11))'::polygon), ('((9,9),(11,9),(11,11))'::polygon)) as t(p);
-- per-row polygon: row 1 warms every call site of q3c_poly_query with its ranges, row 2 must not reuse them (issue #53)
select q3c_poly_query(ra, dec, p) from (values (100.0::float8, 10.0::float8, ARRAY[9,9, 11,9, 11,11, 9,11]::double precision[]), (50.0, 50.0, ARRAY[49,49, 51,49, 51,51, 49,51])) as t(ra, dec, p);
select q3c_poly_query(ra, dec, p) from (values (100.0::float8, 10.0::float8, '((9,9),(11,9),(11,11),(9,11))'::polygon), (50.0, 50.0, '((49,49),(51,49),(51,51),(49,51))'::polygon)) as t(ra, dec, p);
-- non-finite point coordinates give NULL, like q3c_ang2ipix (issue #52)
select q3c_in_poly('NaN'::float8, 10, ARRAY[9,9, 11,9, 11,11, 9,11]::double precision[]);
select q3c_in_poly(10, 'Infinity'::float8, '((9,9),(11,9),(11,11),(9,11))'::polygon);
-- non-finite query centre/radius matches nothing instead of erroring, so a NaN row in the left table of q3c_join is skipped (issue #52)
select q3c_radial_query_it(0, 'NaN'::float8, 1, 0, 1);
select q3c_radial_query(10, 10, 10, 10, 'NaN'::float8);
select q3c_ellipse_query_it(0, 0, 1, 'NaN'::float8, 0, 0, 1);
select q3c_ellipse_query(10, 10, 10, 10, 1, 'Infinity'::float8, 0);
select q3c_nearby_it('NaN'::float8, 0, 1, 0), q3c_nearby_it('NaN'::float8, 0, 1, 1);
select l.ra, count(b.*) from (values ('NaN'::float8, 10::float8), (10, 10)) as l(ra, dec) left join test_small b on q3c_join(l.ra, l.dec, b.ra, b.dec, 1) group by l.ra order by l.ra;
-- NULL cosdec_flag gives NULL instead of reading an unchecked argument (issue #55)
select round(q3c_dist_pm(1,2,3,4,null,2000,1,0,2005)::numeric,10);
select round(q3c_sindist_pm(1,2,3,4,null,2000,1,0,2005)::numeric,10);
-- regions near a cube corner used to overflow the range arrays and raise "too many ipix ranges"
select (select count(*) from test_small where q3c_radial_query(ra, dec, 134.995731603, -35.227917892, 0.698377141)) as n_index, (select count(*) from test_small where q3c_dist(ra, dec, 134.995731603, -35.227917892) < 0.698377141) as n_exact;
select (select count(*) from test_small where q3c_ellipse_query(ra, dec, 315.016928013, -34.307924314, 2.96222095, 0.557272, 266.737)) as n_index, (select count(*) from test_small where q3c_in_ellipse(ra, dec, 315.016928013, -34.307924314, 2.96222095, 0.557272, 266.737)) as n_exact;
select (select count(*) from test_small where q3c_poly_query(ra, dec, ARRAY[133.5,-38, 136.5,-38, 136.5,-35, 133.5,-35])) as n_index, (select count(*) from test_small where q3c_in_poly(ra, dec, ARRAY[133.5,-38, 136.5,-38, 136.5,-35, 133.5,-35])) as n_exact;
-- thin ellipse at a cube corner: q3c_ellipse_join used to miss points on a secondary face
select q3c_in_ellipse(313.590741884, 35.718985187, 315.613281256, 34.023265614, 2.45639473, 0.0205003, 136.404) as in_ell, q3c_ellipse_join(315.613281256, 34.023265614, 313.590741884, 35.718985187, 2.45639473, 0.0205003, 136.404) as joined;
-- 1 mas ellipse: q3c_in_ellipse used to lose precision for tiny ellipses
select q3c_in_ellipse(350.8000002710, 27.3999998611, 350.8, 27.4, 1/3600000.0, 0.5, 30) as outside, q3c_in_ellipse(350.8000000782, 27.4000001203, 350.8, 27.4, 1/3600000.0, 0.5, 30) as inside;
-- issue #60: the region box on a neighbour face touching the far face edge made q3c_get_nearby loop forever (which cones trigger it depends on the libm: the first two on x86_64 glibc, the last two on macOS arm64)
select q3c_join(219.27811033058825, 22.634103768334768, 219.27811033058825, 22.634103768334768, 13.478208875278737) as j1, q3c_join(148.49373479769272, 19.932568534711635, 148.49373479769272, 19.932568534711635, 19.007358406707613) as j2, q3c_join(45.616377184920189, 26.923165993729214, 45.616377184920189, 26.923165993729214, 7.4928631702840676) as j3, q3c_join(312.93494563220764, 38.384335587445804, 312.93494563220764, 38.384335587445804, 3.5266124672562063) as j4;
-- a box side exactly on a quadtree cell boundary made q3c_get_nearby drop a cell of the main face (x86_64 glibc)
select q3c_join(276.02111089691249, -46.584458573904108, 278.4014844202834, -47.603933693246056, 2.0660123695071788) as joined;
-- a region smaller than a pixel is covered by the single pixel containing it
select q3c_join(10, 20, 10, 20, 1e-9) as tiny;
-- cones and ellipses below ~1e-4 deg used to miss points near their edge, or include outside points as fully covered
select sum((q3c_radial_query(ra, dec, ra0, dec0, r) != (q3c_dist(ra, dec, ra0, dec0) < r))::int) as cone_mismatch, sum((q3c_ellipse_query(ra, dec, ra0, dec0, r, 0.5, pa) != q3c_in_ellipse(ra, dec, ra0, dec0, r, 0.5, pa))::int) as ellipse_mismatch from (select ra0, dec0, r, pa, ra0 + f * r * sin(radians(t)) / cos(radians(dec0)) as ra, dec0 + f * r * cos(radians(t)) as dec from (select (i * 137.508) % 360 as ra0, degrees(asin((i * 0.618034) % 2 - 1)) as dec0, 10 ^ (-5 - i % 3) as r, (i * 77.7) % 180 as pa, 0.8 + 0.4 * ((i * 0.7548777) % 1) as f, (i * 222.49) % 360 as t from generate_series(1, 3000) as i) as x) as y;
-- Subpixel cones must find their centre and points just across a cube edge.
select bool_and(q3c_join(ra0, dec0, ra, dec, r)) as joined,
       bool_and(q3c_radial_query(ra, dec, ra0, dec0, r)) as queried
from (values (90, 0, 90, 0, 1e-16),
             (0, 45, 0, 45, 1e-16),
             (44.99999999999999, 0, 45.00000000000001, 0, 2e-14)) as t(ra0, dec0, ra, dec, r);
-- Thin ellipses, including eccentricities that round to one, must agree with the exact predicate.
select bool_and(q3c_ellipse_join(ra0, dec0, ra, dec, r, ratio, pa) = q3c_in_ellipse(ra, dec, ra0, dec0, r, ratio, pa)) as joined,
       bool_and(q3c_ellipse_query(ra, dec, ra0, dec0, r, ratio, pa) = q3c_in_ellipse(ra, dec, ra0, dec0, r, ratio, pa)) as queried
from (values (90, -45, 90, -45, 1e-8, 1e-8, 0),
             (63, 2, 63, 2, 0.5, 1e-9, 180),
             (63, 2, 63, 2.1, 0.5, 1e-8, 180),
             (63, 2, 63.1, 2, 0.5, 1e-8, 180),
             (10, 0, 10, 0, 1, 'NaN'::float8, 0),
             (10, 0, 10, 0, 1, 0.5, 'NaN'::float8)) as t(ra0, dec0, ra, dec, r, ratio, pa);

-- Existing expression indexes store these pixel IDs (one interior point per face).
select bool_and(q3c_ang2ipix(ra::float8, dec::float8) = ipix) as same_pixels
from (values (-25.75,  67.50,  244326859057059225),
             ( 13.25, -17.50, 1600968406226030421),
             ( 86.75,  32.50, 3131176974828382616),
             (166.50, -22.25, 3695363486926641513),
             (266.25,  19.75, 5322080616450692755),
             (312.50, -71.25, 6430990158141670679)) as t(ra, dec, ipix);

-- Rounding in the level calculation made the padded box span three columns.
-- Using only the outer columns dropped the middle one, including the centre.
select q3c_radial_query(ra, 0, ra, 0, 7.018121733963044) as cone,
       q3c_ellipse_query(ra, 0, ra, 0, 7.018121733963045, 0.5, 90) as ellipse
from (values (7.018121733963243::float8)) as t(ra);

-- The polygon starts on face 0 and extends just onto face 2. Converting the
-- probe back to angles rounded it onto face 0 again (x86-64 glibc).
select q3c_in_poly(90, 45, p) as inside, q3c_poly_query(90, 45, p) as queried
from (values (array[88.8, 50, 89.9999992, 44.99999999999999,
                    90.0000008, 44.99999999999999, 91, 50]::float8[])) as t(p);

-- Cross each cube edge in both directions, rotating the six cases by 90 degrees.
select bool_and(q3c_join(ra0, dec0, ra, dec, 1)) as joined,
       bool_and(q3c_radial_query(ra, dec, ra0, dec0, 1)) as cone,
       bool_and(q3c_ellipse_join(ra0, dec0, ra, dec, 1, 0.5, 0)) as ellipse_joined,
       bool_and(q3c_ellipse_query(ra, dec, ra0, dec0, 1, 0.5, 0)) as ellipse
from (select (rot + a0)::float8 as ra0, d0::float8 as dec0,
             (rot + a)::float8 as ra, d::float8 as dec
      from generate_series(0, 270, 90) as rotations(rot)
      cross join (values (44.9, 0, 45.1, 0), (45.1, 0, 44.9, 0),
                         (0, 44.9, 0, 45.1), (0, 45.1, 0, 44.9),
                         (0, -44.9, 0, -45.1), (0, -45.1, 0, -44.9)) as edges(a0, d0, a, d)
     ) as points;

-- Nearly parabolic projections on a neighbouring face. Cancellation in the
-- finite bound used to put the whole box outside the face. Exercise both
-- signs of X and Y and a non-circular ellipse aligned with the crossing.
select bool_and(q3c_join(a, d, x, y, r)) as joined,
       bool_and(q3c_join_pm(a, d, 0, 0, 1, 2000, x, y, 2000, 0, r)) as pm_joined,
       bool_and(q3c_radial_query(x, y, a, d, r)) as cone,
       bool_and(q3c_ellipse_join(a, d, x, y, r, ratio, pa)) as ellipse_joined,
       bool_and(q3c_ellipse_query(x, y, a, d, r, ratio, pa)) as ellipse
from (values (22.500000017::float8, 30::float8, 45.00000001::float8, 32.002::float8, 19.35459615165045, 1, 0),
             (22.50000008, 0, 45.00000004, 0, 22.5, 0.5, 90),
             (67.49999992, 0, 44.99999996, 0, 22.5, 0.5, 90),
             (0, 22.50000008, 0, 45.00000004, 22.5, 0.5, 0),
             (0, -22.50000008, 0, -45.00000004, 22.5, 0.5, 0)) as t(a, d, x, y, r, ratio, pa);
