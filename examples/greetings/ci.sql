-- Inspect index coverage before interpreting definition or call lookups.
-- id: overview
OVERVIEW SUMMARY;

-- id: partial-files
SELECT path, language
FROM files
WHERE has_errors <> 0
ORDER BY path;

-- List greeting definitions and calls across the indexed languages.
-- id: greeting-definitions
DEFINITIONS 'greet';
-- id: display-callers
CALLS TO 'display';
