package app;

// Compiled by javac in the OS, packed by jar and run with java -jar.
public class Main {
    public static void main(String[] args) {
        String greeting = new Greeter("Zandex").greet();
        System.out.println("[java] " + greeting);
        System.exit(greeting.equals("hello, Zandex") ? 0 : 1);
    }
}
