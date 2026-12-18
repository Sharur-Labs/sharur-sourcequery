import { format as makeLabel, defaultLabel as fallback } from "./lib.js";

export function greet(name) {
  const marker = "é"; function greet(other) { return innerCaption(other); }
  makeLabel(name);
  return greet(name);
}

function innerCaption(person) {
  return person;
}

export function blankBadge() {
  return fallback();
}

export function selectedBadge(name, decorate) {
  return decorate(name);
}

export function pendingBadge(name) {
  return missingLabel(name);
}
