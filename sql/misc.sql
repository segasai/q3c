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

\pset format unaligned
-- Octant and 160 degree wedge, with independent membership tests.
select count(*) filter (where q3c_poly_query(ra, dec, array[0,0, 90,0, 45,90])
                        <> (ra > 0 and ra < 90 and dec > 0)) as octant_misses,
       count(*) filter (where q3c_poly_query(ra, dec, array[0.137,0, 80,0, 160.137,0, 160.137,90])
                        <> (ra > 0.137 and ra < 160.137 and dec > 0)) as wedge_misses
from test_small;

-- A polygon covering parts of all six faces, reversed for the exact test.
select count(*) filter (where q3c_poly_query(ra, dec,
    '((320,3),(350,-31),(45,-49),(100,-31),(130,3),(160,39),(225,61),(290,39))'::polygon)
    <> q3c_in_poly(ra, dec, array[290,39, 225,61, 160,39, 130,3, 100,-31, 45,-49, 350,-31, 320,3]))
    as six_face_mismatches
from test_small;

-- Concave notch, repeated first vertex, a nearly hemispherical triangle and its antipode.
select q3c_poly_query(0, -20, array[300,-30, 60,-30, 60,30, 0,0, 300,30, 300,-30]) as inside,
       q3c_in_poly(0, 20, array[300,-30, 60,-30, 60,30, 0,0, 300,30]) as notch,
       q3c_in_poly(0, 90, array[0,0.00001, 120,0.00001, 240,0.00001]) as north,
       q3c_in_poly(0, -90, array[0,0.00001, 120,0.00001, 240,0.00001]) as south;

-- Rotate two nearly hemispherical triangles through one period. All the
-- seam and corner probes are strictly inside. At 1e-12 degrees even a
-- relative clipping margin of 0.1% can lose points to roundoff.
select count(*) filter (where q3c_in_poly(ra, dec,
           array[r,h, r+120,h, r+240,h]) is not true) as north_misses,
       count(*) filter (where q3c_in_poly(ra, -dec,
           array[r,-h, r+120,-h, r+240,-h]) is not true) as south_misses
from (values (1e-5::float8), (1e-12::float8)) as heights(h)
cross join generate_series(0,119) as rotations(r)
cross join generate_series(0,270,90) as quadrants(q)
cross join lateral (values (q+45, 10), (q, 45),
                           (q+45, degrees(atan(1/sqrt(2::float8))))) as points(ra, dec);

-- Both counts must match the independent reference in utils/large_poly_counts.py.
select shape,
       (select count(*) from test_small where q3c_poly_query(ra, dec, poly)) as n_index,
       (select count(*) from test_small where q3c_in_poly(ra, dec, poly)) as n_exact
from (values
    ('concave', '((300,-30),(60,-30),(60,30),(0,0),(300,30),(300,-30))'::polygon),
    ('near_hemisphere', '((0,0.00001),(120,0.00001),(240,0.00001))'::polygon),
    ('octant', '((0,0),(90,0),(45,90))'::polygon),
    -- Seeded polygons from python3 utils/large_poly_counts.py --sql
    ('random_01', '((290.081,-29.629),(313.992,10.254),(6.000,-31.800))'::polygon),
    ('random_02', '((225.406,-1.726),(277.061,-6.445),(278.760,48.303),(220.791,41.082))'::polygon),
    ('random_03', '((146.231,-59.420),(158.002,-28.402),(128.954,3.140),(87.453,-9.458),(76.859,-44.207))'::polygon),
    ('random_04', '((31.847,14.550),(7.263,21.744),(334.293,59.047),(10.376,83.897),(94.360,59.286),(67.514,25.683))'::polygon),
    ('random_05', '((128.878,-5.163),(159.181,-23.222),(183.784,-13.790),(195.518,13.094),(185.849,37.819),(148.801,45.526),(124.128,19.351))'::polygon),
    ('random_06', '((173.985,4.713),(191.564,-1.163),(222.145,9.031),(233.044,22.608),(237.178,51.260),(181.749,67.817),(155.027,55.065),(155.597,25.765))'::polygon),
    ('random_07', '((92.135,50.380),(117.278,55.926),(170.852,64.963),(227.119,66.772),(268.796,62.943),(320.084,52.850),(349.408,46.854),(22.678,43.125),(47.704,43.522))'::polygon),
    ('random_08', '((188.531,-8.482),(190.140,-28.605),(212.200,-46.616),(236.692,-46.318),(256.533,-31.026),(259.606,-10.761),(254.109,4.968),(235.261,20.136),(216.063,21.120),(196.820,9.393))'::polygon),
    ('random_09', '((175.259,-10.796),(157.109,-1.284),(148.412,10.528),(143.859,29.759),(151.873,48.817),(173.119,57.801),(209.151,51.950),(220.626,35.506),(219.127,16.397),(206.724,-2.443),(190.151,-10.735))'::polygon),
    ('random_10', '((277.843,34.421),(259.439,19.163),(243.055,13.234),(226.164,13.044),(213.212,16.902),(198.220,26.454),(182.855,44.664),(176.609,59.445),(185.562,76.817),(270.365,80.088),(291.888,61.862),(285.600,45.250))'::polygon),
    ('random_11', '((86.166,30.723),(77.790,21.892),(72.490,3.294),(75.303,-12.040),(81.544,-21.984),(95.435,-30.923),(113.484,-32.405),(129.458,-25.686),(140.628,-9.566),(142.300,6.964),(136.380,23.178),(124.295,33.410),(106.406,37.120))'::polygon),
    ('random_12', '((227.573,-69.610),(274.617,-77.480),(317.849,-67.194),(322.107,-52.340),(317.799,-39.004),(308.228,-24.992),(297.356,-15.590),(285.396,-9.777),(266.350,-7.774),(253.256,-11.209),(240.410,-19.083),(231.003,-28.884),(222.945,-42.866),(220.198,-54.136))'::polygon),
    ('random_13', '((340.796,54.613),(346.084,-11.410),(279.643,2.359))'::polygon),
    ('random_14', '((40.342,-32.561),(20.893,42.734),(297.135,39.646),(299.714,-58.097))'::polygon),
    ('random_15', '((56.462,-29.099),(99.405,-11.153),(146.883,52.305),(330.058,64.622),(355.831,8.485))'::polygon),
    ('random_16', '((108.049,26.811),(160.099,38.772),(191.768,-6.932),(203.255,-63.878),(108.787,-46.482),(83.851,-17.192))'::polygon),
    ('random_17', '((132.239,23.835),(67.518,59.288),(340.938,55.180),(348.940,11.070),(5.864,-31.063),(59.714,-8.938),(113.999,-14.903))'::polygon),
    ('random_18', '((297.071,46.858),(301.011,0.931),(288.914,-30.751),(329.207,-72.975),(36.018,-44.450),(39.209,-4.269),(35.198,30.579),(340.256,36.864))'::polygon),
    ('random_19', '((315.616,53.876),(237.029,48.688),(189.142,47.353),(175.190,11.257),(134.933,21.542),(108.475,8.589),(77.496,2.890),(42.912,27.602),(58.608,56.695))'::polygon),
    ('random_20', '((315.846,-40.609),(341.598,-15.585),(341.652,17.373),(17.026,25.681),(48.750,16.198),(91.524,17.818),(83.115,-23.882),(68.928,-44.131),(73.646,-79.218),(292.817,-63.888))'::polygon),
    ('random_21', '((214.715,-44.119),(212.716,-2.008),(225.344,19.556),(207.159,37.099),(234.066,68.086),(146.937,61.942),(91.660,44.803),(96.759,15.963),(122.575,-5.872),(133.701,-26.434),(168.072,-29.675))'::polygon),
    ('random_22', '((30.439,-68.596),(70.581,-43.040),(59.198,-12.368),(18.724,-12.924),(1.971,4.462),(338.152,-8.093),(319.478,-14.378),(307.332,-28.377),(276.723,-34.383),(257.583,-51.408),(209.412,-47.549),(147.040,-65.118))'::polygon),
    ('random_23', '((18.749,8.006),(40.466,-19.217),(356.864,-10.090),(343.645,-14.925),(299.861,-43.937),(283.129,-20.345),(290.616,6.580),(267.278,24.750),(310.930,37.190),(305.518,71.790),(33.973,71.028),(64.541,51.078),(20.919,28.747))'::polygon),
    ('random_24', '((150.686,-23.872),(140.993,-45.190),(157.330,-57.077),(221.382,-71.543),(317.564,-65.543),(345.306,-47.367),(34.312,-41.398),(42.929,-27.625),(58.328,-15.594),(72.044,-3.679),(77.698,14.064),(102.525,32.618),(117.359,-3.003),(131.342,-6.002))'::polygon),
    ('random_25', '((170.937,-59.547),(79.681,-30.961),(359.545,14.442))'::polygon),
    ('random_26', '((220.330,7.377),(134.620,46.240),(46.667,30.740),(149.154,73.195))'::polygon),
    ('random_27', '((327.889,-30.876),(251.728,-28.477),(197.033,22.899),(211.681,-45.528),(352.187,-74.110))'::polygon),
    ('random_28', '((276.253,-62.577),(243.978,-4.862),(221.446,-65.633),(137.867,-13.418),(215.330,-80.698),(3.891,-34.680))'::polygon),
    ('random_29', '((141.441,46.973),(118.681,-3.035),(47.252,-12.611),(122.336,-20.431),(204.358,-66.053),(145.640,-15.554),(194.359,32.019))'::polygon),
    ('random_30', '((78.868,-18.937),(19.848,-13.371),(74.083,-31.754),(43.363,-81.455),(94.819,-35.672),(170.042,-12.252),(104.661,-12.212),(91.660,46.666))'::polygon),
    ('random_31', '((152.240,-0.135),(78.188,-10.054),(63.470,-85.599),(58.070,-21.874),(6.064,-20.020),(51.230,1.670),(25.067,59.483),(71.933,3.671),(127.151,34.526))'::polygon),
    ('random_32', '((128.925,-40.843),(51.079,-53.712),(237.366,-65.733),(14.657,-47.526),(319.696,-11.750),(18.297,-28.978),(22.243,18.970),(41.463,-26.394),(93.014,25.060),(44.718,-36.634))'::polygon),
    ('random_33', '((6.676,66.966),(136.923,41.568),(73.144,16.481),(137.216,25.393),(114.163,-28.542),(150.632,11.239),(187.930,-37.233),(166.425,24.964),(234.175,15.814),(155.743,36.324),(272.906,77.817))'::polygon),
    ('random_34', '((326.187,-52.295),(114.882,-62.033),(345.380,-50.067),(61.395,-17.934),(344.632,-39.359),(13.657,12.843),(334.479,-34.027),(321.058,15.085),(323.695,-33.674),(265.086,-7.229),(300.328,-42.218),(222.511,-46.949))'::polygon),
    ('random_35', '((293.445,-77.534),(269.475,-12.429),(223.848,-35.311),(266.843,-2.196),(217.769,12.333),(260.439,9.977),(229.186,58.114),(275.561,13.876),(312.537,47.286),(285.029,5.693),(334.786,4.322),(282.630,-3.575),(318.199,-39.462))'::polygon),
    ('random_36', '((285.007,26.034),(331.631,1.547),(293.859,31.692),(352.763,36.924),(295.568,47.595),(56.020,71.103),(272.916,50.543),(161.752,46.089),(259.885,35.765),(199.403,2.597),(260.873,20.654),(244.452,-25.641),(274.665,6.972),(292.103,-30.534))'::polygon),
    ('random_37', '((102.527,37.897),(121.449,-49.084),(305.042,0.628))'::polygon),
    ('random_38', '((113.383,-13.031),(0.805,-56.943),(284.610,0.725),(182.860,45.185))'::polygon),
    ('random_39', '((112.625,41.826),(154.717,-8.403),(266.897,-65.147),(323.560,-30.100),(19.316,37.686))'::polygon),
    ('random_40', '((91.152,-6.312),(102.305,-61.900),(279.581,-61.900),(279.093,4.668),(334.774,68.808),(74.834,48.954))'::polygon),
    ('random_41', '((237.196,64.725),(51.728,73.841),(58.722,14.220),(60.942,-20.356),(131.296,-73.112),(218.598,-37.341),(223.528,12.743))'::polygon),
    ('random_42', '((352.316,28.694),(53.123,60.093),(118.370,43.593),(141.492,8.896),(157.898,-41.057),(239.343,-70.614),(301.134,-49.878),(330.895,-3.096))'::polygon),
    ('random_43', '((272.480,-3.373),(234.819,10.080),(192.176,22.239),(155.654,24.177),(117.600,4.070),(85.650,-9.030),(35.253,-28.703),(2.381,-33.233),(317.044,-24.149))'::polygon),
    ('random_44', '((326.906,55.684),(302.374,22.221),(290.611,-11.474),(286.902,-47.887),(260.853,-75.103),(130.380,-56.288),(114.757,-22.517),(99.732,-0.392),(92.194,40.398),(64.746,66.260))'::polygon),
    ('random_45', '((60.308,-78.756),(254.318,-58.210),(248.704,-36.597),(243.055,-3.566),(239.265,31.549),(217.151,67.764),(123.955,71.728),(84.864,48.567),(76.448,6.624),(71.303,-15.303),(72.661,-53.385))'::polygon),
    ('random_46', '((263.591,-8.629),(244.373,-23.303),(212.750,-46.429),(166.239,-49.365),(124.028,-46.851),(95.961,-29.299),(78.303,-1.424),(56.244,18.201),(30.412,28.519),(349.945,40.601),(316.862,33.345),(283.723,14.355))'::polygon),
    ('random_47', '((144.645,5.547),(170.003,2.858),(191.052,8.854),(226.339,-0.710),(250.046,-0.466),(278.443,-7.916),(307.706,-10.408),(332.543,-14.165),(0.955,-18.974),(32.246,-14.541),(54.223,-8.642),(84.553,-2.129),(114.243,-0.927))'::polygon),
    ('random_48', '((5.794,-24.294),(352.048,-1.500),(346.340,25.109),(327.714,46.253),(288.484,72.193),(217.995,66.227),(183.603,49.335),(169.853,27.938),(165.426,0.203),(147.322,-20.376),(136.283,-42.357),(94.798,-59.057),(44.652,-62.613),(24.857,-44.972))'::polygon),
    ('six_faces', '((320,3),(350,-31),(45,-49),(100,-31),(130,3),(160,39),(225,61),(290,39))'::polygon),
    ('southern', '((10,-60),(120,-30),(200,10),(300,-20))'::polygon),
    ('wedge', '((0.137,0),(80,0),(160.137,0),(160.137,90))'::polygon)
) as cases(shape, poly)
order by shape;
