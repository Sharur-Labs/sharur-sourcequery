import { render, ping } from "./morning.js";
import { label } from "./label.js";

export function preview() {
  render("Mira");
  label("preview");
  ping();
}
