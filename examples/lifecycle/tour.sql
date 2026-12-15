-- Pass through a helper, return to the same call, then cross a branch.
LIFECYCLE FROM 'app.js' LINE 4 COLUMN 25 SYMBOL 'title'
  TO 'board.js' LINE 1 COLUMN 22 SYMBOL 'item';

-- Follow the argument without restricting the destination.
LIFECYCLE FROM 'app.js' LINE 5 COLUMN 23;

-- The assignment to a literal does not carry the previous title.
LIFECYCLE FROM 'app.js' LINE 4 COLUMN 25 TO 'app.js' LINE 7 COLUMN 5;
