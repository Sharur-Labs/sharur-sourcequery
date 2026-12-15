#include <stdio.h>

int main(int argc, char **argv) {
  if (argc != 2) {
    fputs("Usage: input-greeting NAME\n", stderr);
    return 2;
  }

  const char *name = argv[1];
  const char *label = name;
  printf("Hello, %s!\n", label);
  return 0;
}
