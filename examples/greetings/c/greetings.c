#include <stdio.h>

static void display(const char *text) {
  printf("Hello, %s!\n", text);
}

void greet(const char *name) {
  const char *label = name;
  display(label);
}
