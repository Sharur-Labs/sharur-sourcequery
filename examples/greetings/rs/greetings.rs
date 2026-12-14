fn display(text: &str) {
    println!("Hello, {text}!");
}

pub fn greet(name: &str) {
    let label = name;
    display(label);
}
