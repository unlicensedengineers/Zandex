// The first check: the VM starts, the source launcher compiles this with javac
// in memory and runs it.
public class Hello {
    public static void main(String[] args) {
        System.out.println("[java] hello from " + System.getProperty("java.vm.name") + " "
            + System.getProperty("java.version") + " on " + System.getProperty("os.name")
            + ", " + Runtime.getRuntime().availableProcessors() + " CPUs, max heap "
            + (Runtime.getRuntime().maxMemory() >> 20) + " MiB");
    }
}
