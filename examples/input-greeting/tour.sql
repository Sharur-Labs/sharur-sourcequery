-- Follow the command-line name assignment to the second argument of printf.
LIFECYCLE FROM 'greet.c' LINE 9 COLUMN 15 SYMBOL 'name'
  TO 'greet.c' LINE 11 COLUMN 26 SYMBOL 'label';

-- Keep the same source and choose the format literal at that call.
LIFECYCLE FROM 'greet.c' LINE 9 COLUMN 15 SYMBOL 'name'
  TO 'greet.c' LINE 11 COLUMN 10;

-- Follow the editable field's value to the helper that writes textContent.
LIFECYCLE FROM 'display.js' LINE 9 COLUMN 9 SYMBOL 'value'
  TO 'display.js' LINE 4 COLUMN 25 SYMBOL 'value';
