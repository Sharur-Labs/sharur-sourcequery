export function format(label) {
  return bracket(label);
}

function bracket(value) {
  return `[${value}]`;
}

export function defaultLabel() {
  return format("Guest");
}
