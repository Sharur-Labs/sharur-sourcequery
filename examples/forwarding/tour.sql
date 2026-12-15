-- Find definitions and inspect the sites that call frame.
DEFINITIONS 'greet';
CALLS TO 'frame';
CALLS FROM 'greet' FILE 'compose.js';

-- Choose the greet function in compose.js and inspect its local argument.
TRACE PARAMETER 'name' IN 'greet' FILE 'compose.js';

-- Follow two calls and inspect the receiving parameters and locations.
TRACE PARAMETER 'name' IN 'greet' FILE 'compose.js' DEPTH 2;

-- Show the call to frame and retain the earlier call site in its breadcrumbs.
TRACE PARAMETER 'name' IN 'greet' FILE 'compose.js' TO 'frame' DEPTH 2;
