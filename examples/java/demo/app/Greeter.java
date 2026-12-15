package demo.app;

import demo.format.Formatter;

final class Greeter {
  void greet(String name) {
    String person = name;
    this.render(person);
  }

  private void render(String text) {
    Formatter.display(text);
  }
}
