function display(text: string) {
  console.log(`Hello, ${text}!`);
}

export function greet(name: string) {
  const label = name;
  display(label);
}
