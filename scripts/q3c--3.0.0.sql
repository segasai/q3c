\echo Use "CREATE EXTENSION q3c" to load this file. \quit


-- A dummy type used in the selectivity operator
create type q3c_type as (ra double precision, dec double precision,	
       ra1 double precision, dec1 double precision);


-- A dummy operator function (always returns true)
CREATE OR REPLACE FUNCTION q3c_seloper(double precision, q3c_type)
        RETURNS bool
        AS 'MODULE_PATHNAME', 'pgq3c_seloper'
        LANGUAGE C STRICT IMMUTABLE COST 1000;

-- A selectivity function for the q3c operator
CREATE OR REPLACE FUNCTION q3c_sel(internal, oid, internal, int4)
        RETURNS float8
        AS 'MODULE_PATHNAME', 'pgq3c_sel'
        LANGUAGE C IMMUTABLE STRICT ;
 
-- A selectivity function for the q3c operator
CREATE OR REPLACE FUNCTION q3c_seljoin(internal, oid, internal, int2, internal)
        RETURNS float8
        AS 'MODULE_PATHNAME', 'pgq3c_seljoin'
        LANGUAGE C IMMUTABLE STRICT ;
 

 -- distance operator with correct selectivity
CREATE OPERATOR ==<<>>== (
        LEFTARG = double precision,                                                    RIGHTARG = q3c_type,
        PROCEDURE = q3c_seloper,
        RESTRICT = q3c_sel,
	JOIN = q3c_seljoin
);



CREATE OR REPLACE FUNCTION q3c_version()
        RETURNS cstring
        AS 'MODULE_PATHNAME', 'pgq3c_get_version'
        LANGUAGE C IMMUTABLE STRICT;
COMMENT ON FUNCTION q3c_version()
	IS 'Function returning Q3C version';


CREATE OR REPLACE FUNCTION q3c_ang2ipix(double precision, double precision)
        RETURNS bigint
        AS 'MODULE_PATHNAME', 'pgq3c_ang2ipix'
        LANGUAGE C IMMUTABLE STRICT PARALLEL SAFE;
COMMENT ON FUNCTION q3c_ang2ipix (double precision, double precision)
	IS 'Function converting Ra and Dec to the Q3C ipix value';

CREATE OR REPLACE FUNCTION q3c_ang2ipix(ra real, decl real)
        RETURNS bigint
        AS 'MODULE_PATHNAME', 'pgq3c_ang2ipix_real'
        LANGUAGE C IMMUTABLE STRICT  PARALLEL SAFE;
COMMENT ON FUNCTION q3c_ang2ipix(real, real)
	IS 'Function converting Ra and Dec(floats) to the Q3C ipix value';

CREATE OR REPLACE FUNCTION q3c_ipix2ang(ipix bigint)
        RETURNS double precision[]
        AS 'MODULE_PATHNAME', 'pgq3c_ipix2ang'
        LANGUAGE C IMMUTABLE STRICT  PARALLEL SAFE;
COMMENT ON FUNCTION q3c_ipix2ang (bigint)
	IS 'Function converting the Q3C ipix value to Ra, Dec';

CREATE OR REPLACE FUNCTION q3c_pixarea(ipix bigint, depth int)
        RETURNS double precision
        AS 'MODULE_PATHNAME', 'pgq3c_pixarea'
        LANGUAGE C IMMUTABLE STRICT  PARALLEL SAFE;
COMMENT ON FUNCTION q3c_pixarea (bigint, int )
	IS 'Function returning the area of the pixel containing ipix being located at certain depth in the quadtree';

CREATE OR REPLACE FUNCTION q3c_ipixcenter(ra double precision, decl double precision, int)
        RETURNS bigint
        AS
   'SELECT ((q3c_ang2ipix($1,$2))>>((2*$3))<<((2*$3))) +
			((1::bigint)<<(2*($3-1))) -1'
	LANGUAGE SQL;

CREATE OR REPLACE FUNCTION q3c_dist(ra1 double precision, dec1 double precision,
									ra2 double precision, dec2 double precision)
        RETURNS double precision
        AS 'MODULE_PATHNAME', 'pgq3c_dist'
        LANGUAGE C IMMUTABLE STRICT  PARALLEL SAFE; 
COMMENT ON FUNCTION q3c_dist(double precision, double precision,
				double precision, double precision)
	IS 'Function q3c_dist(ra1, dec1, ra2, dec2) computing the distance between points (ra1, dec1) and (ra2, dec2)';

CREATE OR REPLACE FUNCTION q3c_sindist(double precision, double precision,
                                       double precision, double precision)
        RETURNS double precision
        AS 'MODULE_PATHNAME', 'pgq3c_sindist'
        LANGUAGE C IMMUTABLE STRICT  PARALLEL SAFE COST 100;
COMMENT ON FUNCTION q3c_sindist(double precision, double precision,
				double precision, double precision)
	IS 'Function q3c_sindist(ra1, dec1, ra2, dec2) computing the sin(distance/2)^2 between points (ra1, dec1) and (ra2, dec2)';

CREATE OR REPLACE FUNCTION q3c_sindist_pm(
       ra1 double precision, dec1 double precision,
       pmra1 double precision, pmdec1 double precision,
       cosdec_flag integer,
       epoch1 double precision, ra2 double precision, dec2 double precision,
       epoch2 double precision)
        RETURNS double precision
        AS 'MODULE_PATHNAME', 'pgq3c_sindist_pm'
        LANGUAGE C IMMUTABLE  PARALLEL SAFE COST 100;

-- Importantly this is not strict 
CREATE OR REPLACE FUNCTION q3c_dist_pm(
       ra1 double precision, dec1 double precision,
       pmra1 double precision, pmdec1 double precision,
       cosdec_flag int,
       epoch1 double precision, ra2 double precision, dec2 double precision,
       epoch2 double precision)
        RETURNS double precision
        AS 'MODULE_PATHNAME', 'pgq3c_dist_pm'
        LANGUAGE C IMMUTABLE  PARALLEL SAFE COST 100;
-- Importantly this is not strict 

CREATE OR REPLACE FUNCTION q3c_nearby_it(double precision, double precision, 
					 double precision, integer)
        RETURNS bigint
        AS 'MODULE_PATHNAME', 'pgq3c_nearby_it'
        LANGUAGE C IMMUTABLE STRICT PARALLEL SAFE COST 100;

CREATE OR REPLACE FUNCTION q3c_nearby_pm_it(
       ra1 double precision, dec1 double precision, 
       pmra1 double precision, pmdec1 double precision,
       cosdec_flag int,
       maxepoch_delta double precision, rad double precision, flag integer)
        RETURNS bigint
        AS 'MODULE_PATHNAME', 'pgq3c_nearby_pm_it'
        LANGUAGE C IMMUTABLE PARALLEL SAFE COST 100; 
-- Importantly this is NOT as strict function because we accept nulls as pms

CREATE OR REPLACE FUNCTION q3c_ellipse_nearby_it(double precision, double precision, 
		double precision, double precision, double precision, integer)
        RETURNS bigint
        AS 'MODULE_PATHNAME', 'pgq3c_ellipse_nearby_it'
        LANGUAGE C IMMUTABLE STRICT PARALLEL SAFE COST 100;

CREATE OR REPLACE FUNCTION q3c_in_ellipse(ra0 double precision, dec0 double precision,
					ra_ell double precision, dec_ell double precision,
					semimaj_ax double precision, axis_ratio double precision,
					pa double precision)
        RETURNS boolean
        AS 'MODULE_PATHNAME', 'pgq3c_in_ellipse'
        LANGUAGE C IMMUTABLE STRICT COST 100;


CREATE OR REPLACE FUNCTION q3c_radial_query_it(double precision, 
					       double precision, 
					       double precision,
					       integer, integer)
        RETURNS bigint
        AS 'MODULE_PATHNAME', 'pgq3c_radial_query_it'
        LANGUAGE C IMMUTABLE STRICT;


CREATE OR REPLACE FUNCTION q3c_ellipse_query_it(ra_ell double precision,
												dec_ell double precision,
												semimajax double precision,
												axis_ratio double precision,
												PA double precision,
												iteration integer,
												full_flag integer)
	RETURNS bigint
	AS 'MODULE_PATHNAME', 'pgq3c_ellipse_query_it'
LANGUAGE C IMMUTABLE STRICT;


CREATE OR REPLACE FUNCTION q3c_poly_query_it(double precision[], integer,
                                             integer)
        RETURNS bigint
        AS 'MODULE_PATHNAME', 'pgq3c_poly_query_it'
        LANGUAGE C IMMUTABLE STRICT;

CREATE OR REPLACE FUNCTION q3c_poly_query_it(polygon, integer,
                                             integer)
        RETURNS bigint
        AS 'MODULE_PATHNAME', 'pgq3c_poly_query1_it'
        LANGUAGE C IMMUTABLE STRICT;


CREATE OR REPLACE FUNCTION q3c_in_poly(double precision, double precision,
				       double precision[])
        RETURNS boolean
        AS 'MODULE_PATHNAME', 'pgq3c_in_poly'
        LANGUAGE C IMMUTABLE STRICT;

CREATE OR REPLACE FUNCTION q3c_in_poly(double precision, double precision,
				       polygon)
        RETURNS boolean
        AS 'MODULE_PATHNAME', 'pgq3c_in_poly1'
        LANGUAGE C IMMUTABLE STRICT;

-- ---------------------------------------------------------------------------
-- Q3C 3.0: planner support.  The region predicates below are C functions that
-- evaluate the same condition as the 2.x SQL bodies.  q3c_support gives the
-- planner one selectivity per predicate and lets the extension offer the
-- "Q3C Range Scan" access path over the q3c_ang2ipix(ra, dec) btree index.
-- ---------------------------------------------------------------------------
CREATE OR REPLACE FUNCTION q3c_support(internal)
        RETURNS internal
        AS 'MODULE_PATHNAME', 'pgq3c_support'
        LANGUAGE C STRICT;

CREATE OR REPLACE FUNCTION q3c_join(leftra double precision, leftdec double precision,
				    rightra double precision, rightdec double precision,
				    radius double precision)
        RETURNS boolean AS 'MODULE_PATHNAME', 'pgq3c_join_pred'
        LANGUAGE C IMMUTABLE STRICT PARALLEL SAFE COST 10 SUPPORT q3c_support;

CREATE OR REPLACE FUNCTION q3c_join(leftra double precision, leftdec double precision,
				    rightra real, rightdec real,
				    radius double precision)
        RETURNS boolean AS 'MODULE_PATHNAME', 'pgq3c_join_pred_real'
        LANGUAGE C IMMUTABLE STRICT PARALLEL SAFE COST 10 SUPPORT q3c_support;

-- not strict: NULL proper motions or epochs disable the propagation
CREATE OR REPLACE FUNCTION q3c_join_pm(
       left_ra double precision, left_dec double precision,
       left_pmra double precision, left_pmdec double precision,
       cosdec_flag int, left_epoch double precision,
       right_ra double precision, right_dec double precision,
       right_epoch double precision, max_epoch_delta double precision,
       radius double precision)
        RETURNS boolean AS 'MODULE_PATHNAME', 'pgq3c_join_pm_pred'
        LANGUAGE C IMMUTABLE PARALLEL SAFE COST 10 SUPPORT q3c_support;

CREATE OR REPLACE FUNCTION q3c_ellipse_join(leftra double precision, leftdec double precision,
				rightra double precision, rightdec double precision,
				semimajoraxis double precision, axisratio double precision,
				pa double precision)
        RETURNS boolean AS 'MODULE_PATHNAME', 'pgq3c_ellipse_join_pred'
        LANGUAGE C IMMUTABLE STRICT PARALLEL SAFE COST 10 SUPPORT q3c_support;

CREATE OR REPLACE FUNCTION q3c_radial_query(real, real,
                  double precision, double precision, double precision)
        RETURNS boolean AS 'MODULE_PATHNAME', 'pgq3c_radial_query_pred_real'
        LANGUAGE C IMMUTABLE STRICT PARALLEL SAFE COST 10 SUPPORT q3c_support;

CREATE OR REPLACE FUNCTION q3c_radial_query(double precision, double precision,
                  double precision, double precision, double precision)
        RETURNS boolean AS 'MODULE_PATHNAME', 'pgq3c_radial_query_pred'
        LANGUAGE C IMMUTABLE STRICT PARALLEL SAFE COST 10 SUPPORT q3c_support;

CREATE OR REPLACE FUNCTION q3c_ellipse_query(
                ra_col double precision, dec_col double precision,
                ra_ell double precision, dec_ell double precision,
                semimajax double precision, axis_ratio double precision,
				PA double precision)
        RETURNS boolean AS 'MODULE_PATHNAME', 'pgq3c_ellipse_query_pred'
        LANGUAGE C IMMUTABLE STRICT PARALLEL SAFE COST 10 SUPPORT q3c_support;

CREATE OR REPLACE FUNCTION q3c_poly_query(double precision, double precision, double precision[])
        RETURNS boolean AS 'MODULE_PATHNAME', 'pgq3c_poly_query_pred'
        LANGUAGE C IMMUTABLE STRICT PARALLEL SAFE COST 20 SUPPORT q3c_support;

CREATE OR REPLACE FUNCTION q3c_poly_query(real, real, double precision[])
        RETURNS boolean AS 'MODULE_PATHNAME', 'pgq3c_poly_query_pred_real'
        LANGUAGE C IMMUTABLE STRICT PARALLEL SAFE COST 20 SUPPORT q3c_support;

CREATE OR REPLACE FUNCTION q3c_poly_query(double precision, double precision, polygon)
        RETURNS boolean AS 'MODULE_PATHNAME', 'pgq3c_poly_query1_pred'
        LANGUAGE C IMMUTABLE STRICT PARALLEL SAFE COST 20 SUPPORT q3c_support;

CREATE OR REPLACE FUNCTION q3c_poly_query(real, real, polygon)
        RETURNS boolean AS 'MODULE_PATHNAME', 'pgq3c_poly_query1_pred_real'
        LANGUAGE C IMMUTABLE STRICT PARALLEL SAFE COST 20 SUPPORT q3c_support;
