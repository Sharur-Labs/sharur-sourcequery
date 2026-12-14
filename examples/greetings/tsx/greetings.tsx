function display(text: string) {
  return <p>Hello, {text}!</p>;
}

export function greet(name: string) {
  const label = name;
  return display(label);
}
