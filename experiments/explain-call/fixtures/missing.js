import { label as choose } from "./absent.js";

export function missingModule(value) {
  return choose(value);
}
