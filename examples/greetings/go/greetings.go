package greetings

import "fmt"

func display(text string) {
	fmt.Printf("Hello, %s!\n", text)
}

func greet(name string) {
	label := name
	display(label)
}
