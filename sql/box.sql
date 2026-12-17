-- Compare every row, including boxes spanning several faces and both poles.
SELECT count(*) FROM test_small WHERE
    q3c_box_query(ra, dec, 40, 30, 50, 45)
        IS DISTINCT FROM (ra BETWEEN 40 AND 50 AND dec BETWEEN 30 AND 45)
 OR q3c_box_query(ra, dec, 355, -10, 5, 20)
        IS DISTINCT FROM ((ra >= 355 OR ra <= 5) AND dec BETWEEN -10 AND 20)
 OR q3c_box_query(ra, dec, 100, -90, 340, 90)
        IS DISTINCT FROM (ra BETWEEN 100 AND 340)
 OR q3c_box_query(ra, dec, 0, -1, 360, 1)
        IS DISTINCT FROM (dec BETWEEN -1 AND 1)
 OR q3c_box_query(ra::real, dec::real, 300, -90, 210, -60)
        IS DISTINCT FROM ((ra::real >= 300 OR ra::real <= 210) AND dec::real <= -60);

-- Vary bounds between rows, including exact edges, degenerate boxes,
-- sub-pixel widths, RA aliases and points with a catalogue RA at a pole.
SELECT count(*) FROM (VALUES
    (10, 20, 10, 20, 30, 40, true),
    (30, 40, 10, 20, 30, 40, true),
    (20, 40.01, 10, 20, 30, 40, false),
    (45, 0, 45, 0, 45, 0, true),
    (225, 0, 45, 0, 45, 0, false),
    (360, 0, -1, 0, 1, 0, true),
    (-1, 0, 359, 0, 360, 0, true),
    (0, 0, 359, 0, 360, 0, true),
    (50, 90, 40, 85, 60, 90, true),
    (70, 90, 40, 85, 60, 90, false),
    (25, -90, 0, -90, 360, -90, true),
    (45, 35.26438968275, 45, 35.26438968274, 45.00000000001, 35.26438968275, true),
    (45, 35.26438968276, 45, 35.26438968274, 45.00000000001, 35.26438968275, false),
    (180, 0, 0, 10, 360, -10, false)
) AS p(ra, dec, a, b, c, d, expected)
WHERE q3c_box_query(ra::float8, dec::float8, a, b, c, d) IS DISTINCT FROM expected;

SELECT q3c_box_query(10, 0, 0, -1, 'NaN'::float8, 1),
       q3c_box_query(NULL::float8, 0, 0, -1, 360, 1) IS NULL;

-- A small box must reach fine cells, not just filter a whole face.
WITH ranges AS (
    SELECT q3c_box_query_it(10, 20, 10.01, 20.01, i, f) AS lo,
           q3c_box_query_it(10, 20, 10.01, 20.01, i+1, f) AS hi, f
    FROM generate_series(0, 98, 2) AS i, generate_series(0, 1) AS f
)
SELECT bool_or(f = 1), bool_or(f = 0), sum(hi - lo) < (1::bigint << 40)
FROM ranges WHERE lo < hi;
