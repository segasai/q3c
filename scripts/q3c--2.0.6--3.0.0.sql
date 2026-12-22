\echo Use "ALTER EXTENSION q3c UPDATE TO '3.0.0'" to load this file. \quit

-- Q3C 3.0: the region predicates become C functions with a planner support
-- function.  They evaluate the same condition as the 2.x SQL bodies; the
-- planner gets one density-aware selectivity per predicate and can use the
-- "Q3C Range Scan" access path over the q3c_ang2ipix(ra, dec) btree index.

CREATE OR REPLACE FUNCTION q3c_support(internal)
        RETURNS internal
        AS 'MODULE_PATHNAME', 'pgq3c_support'
        LANGUAGE C STRICT;

-- Parameter names differ between installations that were upgraded from
-- older releases, and CREATE OR REPLACE may not rename parameters, so the
-- new definitions reuse the names the installed functions carry.
DO $q3c$
DECLARE
    r record;
    sym text;
    attrs text;
BEGIN
    FOR r IN
        SELECT p.oid, p.proname, n.nspname,
               pg_get_function_arguments(p.oid) AS args,
               pg_get_function_identity_arguments(p.oid) AS ident
        FROM pg_proc p
        JOIN pg_namespace n ON n.oid = p.pronamespace
        JOIN pg_depend d ON d.classid = 'pg_proc'::regclass AND d.objid = p.oid
                         AND d.refclassid = 'pg_extension'::regclass AND d.deptype = 'e'
        JOIN pg_extension e ON e.oid = d.refobjid AND e.extname = 'q3c'
        WHERE p.proname IN ('q3c_join', 'q3c_join_pm', 'q3c_ellipse_join', 'q3c_radial_query',
                            'q3c_ellipse_query', 'q3c_poly_query')
    LOOP
        attrs := 'LANGUAGE C IMMUTABLE STRICT PARALLEL SAFE COST 10 SUPPORT q3c_support';
        IF r.proname = 'q3c_join' THEN
            sym := CASE WHEN r.ident LIKE '%real%' THEN 'pgq3c_join_pred_real' ELSE 'pgq3c_join_pred' END;
        ELSIF r.proname = 'q3c_join_pm' THEN
            sym := 'pgq3c_join_pm_pred';
            attrs := 'LANGUAGE C IMMUTABLE PARALLEL SAFE COST 10 SUPPORT q3c_support'; -- not strict
        ELSIF r.proname = 'q3c_ellipse_join' THEN
            sym := 'pgq3c_ellipse_join_pred';
        ELSIF r.proname = 'q3c_radial_query' THEN
            sym := CASE WHEN r.ident LIKE 'real%' THEN 'pgq3c_radial_query_pred_real' ELSE 'pgq3c_radial_query_pred' END;
        ELSIF r.proname = 'q3c_ellipse_query' THEN
            sym := 'pgq3c_ellipse_query_pred';
        ELSE -- q3c_poly_query
            sym := 'pgq3c_poly_query' || CASE WHEN r.ident LIKE '%polygon%' THEN '1' ELSE '' END || '_pred'
                   || CASE WHEN r.ident LIKE 'real%' THEN '_real' ELSE '' END;
            attrs := replace(attrs, 'COST 10', 'COST 20');
        END IF;
        EXECUTE format('CREATE OR REPLACE FUNCTION %I.%I(%s) RETURNS boolean AS %L, %L %s',
                       r.nspname, r.proname, r.args, 'MODULE_PATHNAME', sym, attrs);
    END LOOP;
END
$q3c$;
