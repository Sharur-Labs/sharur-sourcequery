-- id: entry-point
DEFINITIONS 'buildCard';

-- id: caption-callers
CALLS TO 'makeCaption';

-- id: card-calls
CALLS FROM 'buildCard' FILE 'agenda.js';

-- id: caption-argument
LOCATE 'agenda.js' LINE 5;

-- id: title-handoffs
TRACE PARAMETER 'title' IN 'buildCard' FILE 'agenda.js';

-- id: title-to-card
LIFECYCLE FROM 'agenda.js' LINE 4 COLUMN 27 SYMBOL 'title'
  TO 'board.js' LINE 1 COLUMN 26 SYMBOL 'label';
