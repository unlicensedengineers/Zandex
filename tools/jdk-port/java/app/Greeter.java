package app;

record Greeter(String name) {
    String greet() { return "hello, " + name; }
}
