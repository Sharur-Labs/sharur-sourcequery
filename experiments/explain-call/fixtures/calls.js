import { label as choose } from "./choices.js";

export function imported(value) {
  const café = value; return choose(café);
}

export function shadowed(value, choose) {
  return choose(value);
}

export function withoutArguments() {
  return choose();
}
