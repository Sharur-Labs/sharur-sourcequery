-- Which languages and files are in the index?
OVERVIEW;

-- Where is greet defined?
DEFINITIONS 'greet';

-- Which functions call display?
CALLS TO 'display';

-- Which argument receives the original name?
TRACE PARAMETER 'name' IN 'greet' TO 'display';

-- What does display do with that argument in these examples?
-- Each file defines just one display with a positional text parameter.
-- Joining on spelling alone is ambiguous in a repository with overloads.
SELECT first.path, first.callee, next.parameter, next.callee AS next_call,
       next.argument AS expression
FROM flows AS first
JOIN flows AS next ON first.file_id = next.file_id
                  AND first.callee = next.function_name
                  AND first.argument_position = next.parameter_position
WHERE first.function_name = 'greet' AND first.parameter = 'name'
ORDER BY first.path, next.call_line;
