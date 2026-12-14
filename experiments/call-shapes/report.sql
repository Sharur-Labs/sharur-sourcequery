WITH
definitions AS (
    SELECT functions.id, files.path, functions.name, functions.line, functions.column,
           files.has_errors
    FROM files
    JOIN functions ON functions.file_id = files.id
    WHERE files.path = :definition_file AND functions.name = :definition_name
      AND (:definition_line IS NULL OR functions.line = :definition_line)
      AND (:definition_column IS NULL OR functions.column = :definition_column)
),
selected AS (
    SELECT * FROM definitions WHERE (SELECT count(*) FROM definitions) = 1
),
formals AS (
    SELECT parameters.*,
           parameters.position || ':' || parameters.name AS label
    FROM selected
    JOIN parameters ON parameters.function_id = selected.id
),
bindings AS (
    SELECT arguments.call_id, arguments.id AS argument_id, formals.id AS parameter_id
    FROM formals
    JOIN argument_links ON argument_links.target_parameter_id = formals.id
    JOIN arguments ON arguments.id = argument_links.argument_id
    WHERE argument_links.status = 'resolved'
),
confirmed AS (
    SELECT DISTINCT call_id FROM bindings
),
same_spelling AS (
    SELECT calls.id AS call_id
    FROM selected
    JOIN calls ON calls.callee = selected.name
    WHERE NOT EXISTS (SELECT 1 FROM confirmed WHERE confirmed.call_id = calls.id)
      AND NOT EXISTS (
          SELECT 1 FROM arguments
          JOIN argument_links ON argument_links.argument_id = arguments.id
          WHERE arguments.call_id = calls.id AND argument_links.status = 'resolved'
            AND argument_links.target_parameter_id IS NOT NULL
      )
),
inspected AS (
    SELECT call_id FROM confirmed
    UNION ALL
    SELECT call_id FROM same_spelling
),
argument_states AS (
    SELECT arguments.call_id, arguments.position, arguments.text,
           CASE
               WHEN formals.id IS NOT NULL AND argument_links.status = 'resolved'
                   THEN 'to ' || formals.label
               WHEN argument_links.status = 'resolved' THEN 'different definition'
               ELSE coalesce(argument_links.status, 'unlinked')
           END AS binding,
           (formals.id IS NULL OR argument_links.status != 'resolved') AS uncertain
    FROM inspected
    JOIN arguments ON arguments.call_id = inspected.call_id
    LEFT JOIN argument_links ON argument_links.argument_id = arguments.id
    LEFT JOIN formals ON formals.id = argument_links.target_parameter_id
),
argument_details AS (
    SELECT call_id,
           group_concat(position || ': ' || text || ' [' || binding || ']', '; ') OVER (
               PARTITION BY call_id ORDER BY position
               ROWS BETWEEN UNBOUNDED PRECEDING AND UNBOUNDED FOLLOWING
           ) AS evidence,
           max(uncertain) OVER (PARTITION BY call_id) AS uncertain
    FROM argument_states
),
call_evidence AS (
    SELECT DISTINCT call_id, evidence, uncertain FROM argument_details
),
sites AS (
    SELECT calls.id AS call_id, calls.callee, calls.line, calls.column, files.path,
           files.has_errors, call_evidence.evidence,
           coalesce(call_evidence.uncertain, 0) AS uncertain_arguments
    FROM inspected
    JOIN calls ON calls.id = inspected.call_id
    JOIN functions ON functions.id = calls.function_id
    JOIN files ON files.id = functions.file_id
    LEFT JOIN call_evidence ON call_evidence.call_id = calls.id
),
supplied_pairs AS (
    SELECT DISTINCT call_id, parameter_id FROM bindings
),
parameter_states AS (
    SELECT confirmed.call_id, formals.position, formals.label,
           CASE
               WHEN supplied_pairs.parameter_id IS NOT NULL THEN 'supplied'
               WHEN sites.uncertain_arguments OR sites.has_errors OR selected.has_errors
                   THEN 'uncertain'
               ELSE 'omitted'
           END AS state
    FROM confirmed
    JOIN sites ON sites.call_id = confirmed.call_id
    CROSS JOIN selected
    CROSS JOIN formals
    LEFT JOIN supplied_pairs ON supplied_pairs.call_id = confirmed.call_id
                            AND supplied_pairs.parameter_id = formals.id
),
ordered_states AS (
    SELECT call_id, state,
           group_concat(label, ', ') OVER (
               PARTITION BY call_id, state ORDER BY position
               ROWS BETWEEN UNBOUNDED PRECEDING AND UNBOUNDED FOLLOWING
           ) AS labels
    FROM parameter_states
),
shapes AS (
    SELECT call_id,
           coalesce(max(CASE WHEN state = 'supplied' THEN labels END), '—') AS supplied,
           coalesce(max(CASE WHEN state = 'omitted' THEN labels END), '—') AS omitted,
           coalesce(max(CASE WHEN state = 'uncertain' THEN labels END), '—') AS uncertain
    FROM ordered_states GROUP BY call_id
),
report(section, record, sites, supplied, omitted, uncertain, site, evidence,
       sort_path, sort_line, sort_column, sort_call) AS (
    SELECT 0, 'definition', '', '—', '—', '—', path || ':' || line || ':' || column,
           name || CASE WHEN has_errors THEN ' [parse errors]' ELSE '' END, path, line, column, id
    FROM selected
    UNION ALL
    SELECT 0, 'selection', '', '—', '—', '—', :definition_file,
           CASE WHEN count(*) = 0 THEN 'No matching definition'
                ELSE 'Multiple definitions match. Specify the definition line and column.'
           END, '', 0, 0, 0
    FROM definitions HAVING count(*) != 1
    UNION ALL
    SELECT 1, 'shape', count(*), supplied, omitted, uncertain, '', '', '', 0, 0, 0
    FROM shapes GROUP BY supplied, omitted, uncertain
    UNION ALL
    SELECT 1, 'notice', 0, '—', '—', '—', '', 'No confirmed argument links to this definition',
           '', 0, 0, 0
    FROM selected WHERE NOT EXISTS (SELECT 1 FROM confirmed)
    UNION ALL
    SELECT 2, 'linked call', '', shapes.supplied, shapes.omitted, shapes.uncertain,
           sites.path || ':' || sites.line || ':' || sites.column,
           sites.callee || ': ' || sites.evidence ||
               CASE WHEN sites.has_errors THEN ' [caller file has parse errors]' ELSE '' END,
           sites.path, sites.line, sites.column, sites.call_id
    FROM shapes JOIN sites ON sites.call_id = shapes.call_id
    UNION ALL
    SELECT 3, 'candidate', '', '—', '—', '—',
           sites.path || ':' || sites.line || ':' || sites.column,
           sites.callee || ': ' || coalesce(sites.evidence, 'no indexed arguments'),
           sites.path, sites.line, sites.column, sites.call_id
    FROM same_spelling JOIN sites ON sites.call_id = same_spelling.call_id
)
SELECT record, sites, supplied, omitted, uncertain, site, evidence
FROM report
ORDER BY section, supplied, omitted, uncertain, sort_path, sort_line, sort_column, sort_call;
