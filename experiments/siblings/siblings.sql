-- Select exactly one origin by index-relative path and simple function name.
WITH selected AS (
    SELECT fn.id, f.language
    FROM functions AS fn
    JOIN files AS f ON f.id = fn.file_id
    WHERE f.path = :origin_path
      AND fn.name = :origin_function
      AND f.has_errors = 0
),
origin AS (
    SELECT id, language
    FROM selected
    WHERE (SELECT COUNT(*) FROM selected) = 1
),
parameter_counts AS (
    SELECT function_id, COUNT(*) AS parameter_count
    FROM parameters
    GROUP BY function_id
),
call_arity AS (
    SELECT c.id, c.function_id, c.line, c.column, COUNT(a.id) AS arity
    FROM calls AS c
    LEFT JOIN arguments AS a ON a.call_id = c.id
    GROUP BY c.id
),
call_slots AS (
    SELECT function_id, arity,
           ROW_NUMBER() OVER call_order AS slot,
           COUNT(*) OVER whole_function AS call_count,
           GROUP_CONCAT(arity, ',') OVER whole_function AS ordered_arities
    FROM call_arity
    WINDOW call_order AS (PARTITION BY function_id ORDER BY line, column, id),
           whole_function AS (
               call_order ROWS BETWEEN UNBOUNDED PRECEDING AND UNBOUNDED FOLLOWING
           )
),
call_shapes AS (
    SELECT function_id, call_count, ordered_arities
    FROM call_slots
    WHERE slot = 1
),
candidates AS (
    SELECT fn.id, fn.name, fn.line, fn.column, f.path, f.language,
           COALESCE(p.parameter_count, 0) AS parameters,
           cs.ordered_arities,
           o.id AS origin_id,
           ABS(COALESCE(p.parameter_count, 0) - COALESCE(op.parameter_count, 0)) AS parameter_delta
    FROM origin AS o
    JOIN call_shapes AS os ON os.function_id = o.id
    JOIN call_shapes AS cs ON cs.call_count = os.call_count
    JOIN functions AS fn ON fn.id = cs.function_id
    JOIN files AS f ON f.id = fn.file_id
    LEFT JOIN parameter_counts AS p ON p.function_id = fn.id
    LEFT JOIN parameter_counts AS op ON op.function_id = o.id
    WHERE f.language <> o.language
      AND f.has_errors = 0
      AND os.call_count >= 2
),
differences AS (
    SELECT candidate.*,
           SUM(ABS(anchor_slot.arity - candidate_slot.arity)) AS argument_delta
    FROM candidates AS candidate
    JOIN call_slots AS anchor_slot ON anchor_slot.function_id = candidate.origin_id
    JOIN call_slots AS candidate_slot ON candidate_slot.function_id = candidate.id
       AND candidate_slot.slot = anchor_slot.slot
    WHERE candidate.parameter_delta <= 1
    GROUP BY candidate.id
)
SELECT CASE WHEN parameter_delta + argument_delta = 0 THEN 'exact' ELSE 'near' END AS shape_match,
       language, path, line, column, name AS function,
       parameters, ordered_arities AS call_arities, parameter_delta, argument_delta
FROM differences
WHERE parameter_delta + argument_delta <= 1
ORDER BY parameter_delta + argument_delta, path, line, column, id
LIMIT 50;
