-- Find definitions and inspect the sites that call frame.
DEFINITIONS 'greet';
CALLS TO 'frame';
CALLS FROM 'greet' FILE 'compose.js';

-- Follow name from greet in compose.js through the resolved calls.
TRACE PARAMETER 'name' IN 'greet' FILE 'compose.js';

-- Show the call to frame and retain the earlier call site in its breadcrumbs.
TRACE PARAMETER 'name' IN 'greet' FILE 'compose.js' TO 'frame';
