#include <iostream>
#include <string_view>

static void display(std::string_view text) {
  std::cout << "Hello, " << text << "!\n";
}

void greet(std::string_view name) {
  auto label = name;
  display(label);
}
