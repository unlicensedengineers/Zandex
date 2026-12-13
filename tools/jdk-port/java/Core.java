// OpenJDK on Zandex: the VM's own machinery. Prints "[java] PASS|FAIL name"
// per check and exits 1 if any failed. Run as "java /java/Core.java" (javac in
// memory) under each collector (tools/jdk-port/run-check.sh).
import java.io.*;
import java.lang.management.*;
import java.lang.ref.WeakReference;
import java.math.BigDecimal;
import java.math.BigInteger;
import java.nio.ByteBuffer;
import java.nio.MappedByteBuffer;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.security.*;
import java.time.*;
import java.time.format.DateTimeFormatter;
import java.util.*;
import java.util.concurrent.*;
import java.util.concurrent.atomic.*;
import java.util.concurrent.locks.ReentrantLock;
import java.util.stream.*;
import java.util.zip.*;
import javax.crypto.Cipher;
import javax.crypto.KeyGenerator;
import javax.crypto.spec.GCMParameterSpec;

public class Core {
    static int failed = 0;

    static void check(String name, boolean ok, Object detail) {
        System.out.println("[java] " + (ok ? "PASS " : "FAIL ") + name + (detail != null ? " (" + detail + ")" : ""));
        if (!ok) failed++;
    }

    interface Body { Object run() throws Throwable; }

    // A check that passes when body returns Boolean.TRUE; anything else fails, shown as the detail.
    static void test(String name, Body body) {
        try {
            Object r = body.run();
            if (r instanceof Boolean b) check(name, b, null);
            else check(name, false, r);
        } catch (Throwable t) {
            check(name, false, t);
            t.printStackTrace(System.out);
        }
    }

    record Point(int x, int y) {}
    sealed interface Shape permits Circle, Square {}
    record Circle(double r) implements Shape {}
    record Square(double s) implements Shape {}

    static double area(Shape s) {
        return switch (s) {
            case Circle c -> Math.PI * c.r() * c.r();
            case Square q -> q.s() * q.s();
        };
    }

    // Hot code for the JIT: C1 then C2 compile it.
    static long mix(long x) { x ^= x >>> 33; x *= 0xff51afd7ed558ccdL; x ^= x >>> 33; return x; }
    static long hot(int n) { long acc = 0; for (int i = 0; i < n; i++) acc += mix(i); return acc; }

    // Implicit null checks: compiled code faults on the null and the signal handler turns it into an NPE.
    static int length(String s) { return s.length(); }
    static int divide(int a, int b) { return a / b; }
    static int depth = 0;
    static void recurse() { depth++; recurse(); }

    interface Op { int apply(int v); }
    static int applyAll(Op op, int n) { int s = 0; for (int i = 0; i < n; i++) s += op.apply(i); return s; }

    public static void main(String[] args) throws Exception {
        String gc = ManagementFactory.getGarbageCollectorMXBeans().stream().map(GarbageCollectorMXBean::getName)
                .collect(Collectors.joining("+"));
        System.out.println("[java] " + System.getProperty("java.vm.name") + " " + System.getProperty("java.vm.version")
                + ", os.name=" + System.getProperty("os.name") + ", collectors " + gc);

        test("language: records, sealed types, pattern switch, text blocks", () -> {
            String block = """
                a
                b""";
            Object o = new Point(3, 4);
            boolean pattern = o instanceof Point(int x, int y) && x + y == 7;
            return pattern && block.equals("a\nb") && Math.abs(area(new Square(3)) - 9) < 1e-9
                    && Math.abs(area(new Circle(1)) - Math.PI) < 1e-9;
        });
        test("collections and streams", () -> {
            Map<String, Long> counts = Stream.of("a b c a b a".split(" "))
                    .collect(Collectors.groupingBy(s -> s, TreeMap::new, Collectors.counting()));
            List<Integer> sorted = new ArrayList<>(List.of(5, 3, 9, 1));
            Collections.sort(sorted);
            return counts.toString().equals("{a=3, b=2, c=1}") && sorted.equals(List.of(1, 3, 5, 9))
                    && IntStream.rangeClosed(1, 100).sum() == 5050;
        });
        test("BigInteger, BigDecimal, Math", () -> {
            long p = 1_000_000_007L, want = 1;
            for (int i = 0; i < 200; i++) want = want * 2 % p;
            BigInteger got = BigInteger.TWO.pow(200).mod(BigInteger.valueOf(p));
            String sum = new BigDecimal("1.10").add(new BigDecimal("2.205")).toString();
            boolean ok = got.longValue() == want && sum.equals("3.305") && Math.sqrt(2) == 1.4142135623730951
                    && Math.abs(StrictMath.sin(1) - Math.sin(1)) < 1e-15;
            return ok ? Boolean.TRUE : got + " vs " + want + ", " + sum + ", " + Math.sqrt(2) + ", " + Math.sin(1);
        });
        test("strings: format, UTF-8, Unicode", () -> {
            String s = "Zandex ✓ 日本 🙂";
            byte[] u = s.getBytes(StandardCharsets.UTF_8);
            return String.format("%05d|%-4s|%.3f|%x", 42, "ab", Math.E, 255).equals("00042|ab  |2.718|ff")
                    && new String(u, StandardCharsets.UTF_8).equals(s) && s.codePointCount(0, s.length()) == 13
                    && "ǅ".toUpperCase().equals("Ǆ");
        });

        test("JIT: hot code compiled (C1 and C2) gives the interpreter's answer", () -> {
            long want = 0;
            for (int i = 0; i < 1000; i++) want += mix(i);
            long first = hot(1000);
            for (int r = 0; r < 200; r++) hot(20_000);
            long again = hot(1000);
            CompilationMXBean jit = ManagementFactory.getCompilationMXBean();
            long ms = jit.getTotalCompilationTime();
            check("  compiler " + jit.getName() + " ran " + ms + " ms", ms > 0, null);
            return first == want && again == want;
        });
        test("JIT: a call site goes megamorphic after warming up (deoptimization)", () -> {
            Op a = v -> v + 1;
            int s = 0;
            for (int i = 0; i < 20_000; i++) s += applyAll(a, 10);
            Op b = v -> v * 2, c = v -> v - 3;
            int s2 = applyAll(b, 10) + applyAll(c, 10) + applyAll(a, 10);
            return s == 20_000 * 55 && s2 == 90 + 15 + 55;
        });

        test("NullPointerException from compiled code (the SIGSEGV handler)", () -> {
            int caught = 0;
            for (int i = 0; i < 50_000; i++) {
                try { length(i % 1000 == 0 ? null : "abc"); } catch (NullPointerException e) { caught++; }
            }
            String msg = null;
            try { length(null); } catch (NullPointerException e) { msg = e.getMessage(); }
            return caught == 50 ? Boolean.TRUE : caught + " caught, " + msg;   // a hot NPE may be the preallocated one, without a message
        });
        test("ArithmeticException for / by zero (SIGFPE)", () -> {
            int caught = 0;
            for (int i = 0; i < 50_000; i++) {
                try { divide(i, i % 1000 == 0 ? 0 : 3); } catch (ArithmeticException e) { caught++; }
            }
            return caught == 50;
        });
        test("Integer.MIN_VALUE / -1 does not trap", () -> divide(Integer.MIN_VALUE, -1) == Integer.MIN_VALUE);
        test("StackOverflowError is caught and the thread goes on", () -> {
            for (int round = 0; round < 3; round++) {
                depth = 0;
                try { recurse(); } catch (StackOverflowError e) { }
                if (depth < 1000) return "depth " + depth;
            }
            return depth > 1000;
        });
        test("StackOverflowError on a new thread with a small stack", () -> {
            AtomicInteger d = new AtomicInteger();
            Thread t = new Thread(null, () -> {
                try { recurse(); } catch (StackOverflowError e) { d.set(depth); }
            }, "deep", 256 * 1024);
            depth = 0;
            t.start();
            t.join();
            return d.get() > 100;
        });

        test("threads: synchronized, ReentrantLock, atomics across 8 threads", () -> {
            final int[] plain = {0};
            final Object mon = new Object();
            ReentrantLock lock = new ReentrantLock();
            long[] locked = {0};
            AtomicLong atomic = new AtomicLong();
            Thread[] ts = new Thread[8];
            for (int t = 0; t < ts.length; t++) {
                ts[t] = new Thread(() -> {
                    for (int i = 0; i < 100_000; i++) {
                        synchronized (mon) { plain[0]++; }
                        lock.lock();
                        try { locked[0]++; } finally { lock.unlock(); }
                        atomic.incrementAndGet();
                    }
                });
                ts[t].start();
            }
            for (Thread t : ts) t.join();
            return plain[0] == 800_000 && locked[0] == 800_000 && atomic.get() == 800_000;
        });
        test("wait/notify and park/unpark", () -> {
            BlockingQueue<Integer> q = new ArrayBlockingQueue<>(4);
            Thread producer = new Thread(() -> {
                try { for (int i = 1; i <= 1000; i++) q.put(i); q.put(-1); } catch (InterruptedException e) { }
            });
            producer.start();
            long sum = 0;
            for (int v; (v = q.take()) != -1;) sum += v;
            producer.join();
            Object mon = new Object();
            boolean[] woke = {false};
            Thread waiter = new Thread(() -> {
                synchronized (mon) { try { mon.wait(5000); woke[0] = true; } catch (InterruptedException e) { } }
            });
            waiter.start();
            Thread.sleep(100);
            synchronized (mon) { mon.notifyAll(); }
            waiter.join();
            return sum == 500_500 && woke[0];
        });
        test("executors, CompletableFuture, parallel streams", () -> {
            ExecutorService pool = Executors.newFixedThreadPool(4);
            List<Future<Integer>> fs = new ArrayList<>();
            for (int i = 0; i < 100; i++) { int n = i; fs.add(pool.submit(() -> n * n)); }
            int s = 0;
            for (Future<Integer> f : fs) s += f.get();
            pool.shutdown();
            int cf = CompletableFuture.supplyAsync(() -> 20).thenApplyAsync(v -> v + 22).get(10, TimeUnit.SECONDS);
            long par = LongStream.rangeClosed(1, 5_000_000).parallel().map(v -> v % 7).sum();
            return s == 328_350 && cf == 42 && par == LongStream.rangeClosed(1, 5_000_000).map(v -> v % 7).sum();
        });
        test("10000 virtual threads", () -> {
            AtomicInteger done = new AtomicInteger();
            try (ExecutorService v = Executors.newVirtualThreadPerTaskExecutor()) {
                for (int i = 0; i < 10_000; i++) v.submit(() -> { Thread.sleep(10); done.incrementAndGet(); return null; });
            }
            return done.get() == 10_000;
        });
        test("interrupting a sleeping thread", () -> {
            boolean[] interrupted = {false};
            Thread t = new Thread(() -> { try { Thread.sleep(60_000); } catch (InterruptedException e) { interrupted[0] = true; } });
            t.start();
            Thread.sleep(100);
            t.interrupt();
            t.join(5000);
            return interrupted[0] && !t.isAlive();
        });

        test("GC: 3 GiB allocated through the heap, weak references cleared", () -> {
            List<byte[]> keep = new ArrayList<>();
            long total = 0;
            for (int i = 0; i < 3072; i++) {
                byte[] b = new byte[1 << 20];
                b[i % b.length] = (byte) i;
                total += b.length;
                if (i % 64 == 0) keep.add(b);
            }
            Object referent = new Object();
            WeakReference<Object> weak = new WeakReference<>(referent);
            referent = null;
            for (int i = 0; i < 5 && weak.get() != null; i++) { System.gc(); Thread.sleep(50); }
            long collections = ManagementFactory.getGarbageCollectorMXBeans().stream()
                    .mapToLong(GarbageCollectorMXBean::getCollectionCount).sum();
            boolean kept = true;
            for (int i = 0; i < keep.size(); i++) kept &= keep.get(i)[(i * 64) % (1 << 20)] == (byte) (i * 64);
            check("  " + collections + " collections", collections > 0, null);
            return total == 3072L << 20 && weak.get() == null && kept;
        });

        Path dir = Files.createTempDirectory("core");
        test("files: write, read, list, rename, delete (NIO and java.io)", () -> {
            Path f = dir.resolve("a.txt");
            Files.writeString(f, "hello\nZandex\n");
            List<String> lines = Files.readAllLines(f);
            try (Writer w = new FileWriter(dir.resolve("b.txt").toFile())) { w.write("x".repeat(100_000)); }
            Files.move(dir.resolve("b.txt"), dir.resolve("c.txt"));
            List<String> names;
            try (Stream<Path> s = Files.list(dir)) { names = s.map(p -> p.getFileName().toString()).sorted().toList(); }
            boolean ok = lines.equals(List.of("hello", "Zandex")) && names.equals(List.of("a.txt", "c.txt"))
                    && Files.size(dir.resolve("c.txt")) == 100_000;
            Files.delete(dir.resolve("c.txt"));
            return ok && !Files.exists(dir.resolve("c.txt"));
        });
        // LinuxFileStore finds the mount in /proc/mounts ("Mount point not
        // found" without it); the CPU count from /proc and /sys.
        test("FileStore of a file and of /proc: mount point, type, space", () -> {
            java.nio.file.FileStore root = Files.getFileStore(Path.of("/java")), tmp = Files.getFileStore(dir);
            java.nio.file.FileStore proc = Files.getFileStore(Path.of("/proc/cpuinfo"));
            check("  " + root + " (" + root.type() + "), " + tmp + ", " + proc + " (" + proc.type() + ")", true, null);
            return root.getTotalSpace() > 0 && proc.type().equals("proc")
                    && Files.readString(Path.of("/proc/cpuinfo")).contains("processor");
        });
        test("FileChannel positional reads from 4 threads at once", () -> {
            Path f = dir.resolve("pos.bin");
            byte[] data = new byte[1 << 20];
            for (int i = 0; i < data.length; i++) data[i] = (byte) (i * 31 + (i >> 8));
            Files.write(f, data);
            AtomicInteger bad = new AtomicInteger();
            try (FileChannel ch = FileChannel.open(f, StandardOpenOption.READ)) {
                Thread[] ts = new Thread[4];
                for (int t = 0; t < 4; t++) {
                    int seed = t;
                    ts[t] = new Thread(() -> {
                        Random r = new Random(seed);
                        ByteBuffer buf = ByteBuffer.allocate(4096);
                        try {
                            for (int i = 0; i < 2000; i++) {
                                int at = r.nextInt(data.length - 4096);
                                buf.clear();
                                ch.read(buf, at);
                                for (int k = 0; k < 4096; k += 509) if (buf.get(k) != data[at + k]) bad.incrementAndGet();
                            }
                        } catch (IOException e) { bad.addAndGet(1000); }
                    });
                    ts[t].start();
                }
                for (Thread t : ts) t.join();
                return bad.get() == 0 && ch.position() == 0;
            }
        });
        test("memory-mapped file", () -> {
            Path f = dir.resolve("map.bin");
            try (FileChannel ch = FileChannel.open(f, StandardOpenOption.CREATE, StandardOpenOption.READ, StandardOpenOption.WRITE)) {
                MappedByteBuffer m = ch.map(FileChannel.MapMode.READ_WRITE, 0, 1 << 16);
                for (int i = 0; i < 1 << 14; i++) m.putInt(i * 4, i * 7);
                m.force();
            }
            ByteBuffer back = ByteBuffer.wrap(Files.readAllBytes(f));
            return back.getInt(4 * 1234) == 1234 * 7 && back.capacity() == 1 << 16;
        });
        test("zip: deflate/inflate and a zip file", () -> {
            byte[] in = "Zandex ".repeat(10_000).getBytes(StandardCharsets.UTF_8);
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            try (GZIPOutputStream gz = new GZIPOutputStream(out)) { gz.write(in); }
            byte[] packed = out.toByteArray();
            byte[] back = new GZIPInputStream(new ByteArrayInputStream(packed)).readAllBytes();
            Path z = dir.resolve("t.zip");
            try (ZipOutputStream zo = new ZipOutputStream(Files.newOutputStream(z))) {
                zo.putNextEntry(new ZipEntry("dir/hello.txt"));
                zo.write("hi".getBytes());
            }
            String inside;
            try (ZipFile zf = new ZipFile(z.toFile())) { inside = new String(zf.getInputStream(zf.getEntry("dir/hello.txt")).readAllBytes()); }
            return Arrays.equals(in, back) && packed.length < 1000 && inside.equals("hi");
        });

        test("time zones and formatting", () -> {
            ZonedDateTime t = ZonedDateTime.of(2026, 3, 29, 1, 30, 0, 0, ZoneId.of("Europe/Berlin")).plusHours(1);
            String f = t.format(DateTimeFormatter.ISO_OFFSET_DATE_TIME);
            long now = System.currentTimeMillis();
            return f.equals("2026-03-29T03:30:00+02:00") && now > 1_780_000_000_000L ? Boolean.TRUE
                    : f + ", now " + Instant.ofEpochMilli(now) + ", zone " + ZoneId.systemDefault();
        });
        test("crypto: SHA-256, SecureRandom, AES-GCM, RSA", () -> {
            byte[] h = MessageDigest.getInstance("SHA-256").digest("abc".getBytes());
            String hex = HexFormat.of().formatHex(h);
            SecureRandom sr = new SecureRandom();
            byte[] rnd = new byte[32];
            sr.nextBytes(rnd);
            Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
            var key = KeyGenerator.getInstance("AES").generateKey();
            byte[] iv = new byte[12];
            sr.nextBytes(iv);
            c.init(Cipher.ENCRYPT_MODE, key, new GCMParameterSpec(128, iv));
            byte[] ct = c.doFinal("secret".getBytes());
            c.init(Cipher.DECRYPT_MODE, key, new GCMParameterSpec(128, iv));
            String pt = new String(c.doFinal(ct));
            KeyPairGenerator kpg = KeyPairGenerator.getInstance("RSA");
            kpg.initialize(2048);
            KeyPair kp = kpg.generateKeyPair();
            Signature s = Signature.getInstance("SHA256withRSA");
            s.initSign(kp.getPrivate());
            s.update("m".getBytes());
            byte[] sig = s.sign();
            s.initVerify(kp.getPublic());
            s.update("m".getBytes());
            return hex.equals("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") && pt.equals("secret")
                    && s.verify(sig) && Arrays.stream(new int[]{0}).allMatch(z -> !Arrays.equals(rnd, new byte[32]));
        });
        test("a child process (the JDK's own java -version)", () -> {
            String java = Path.of(System.getProperty("java.home"), "bin", "java").toString();
            Process p = new ProcessBuilder(java, "-version").redirectErrorStream(true).start();
            String out = new String(p.getInputStream().readAllBytes());
            return p.waitFor() == 0 && out.contains("OpenJDK") ? Boolean.TRUE : out;
        });
        test("runtime: processors, memory, uptime, PID", () -> {
            RuntimeMXBean rt = ManagementFactory.getRuntimeMXBean();
            OperatingSystemMXBean os = ManagementFactory.getOperatingSystemMXBean();
            return Runtime.getRuntime().availableProcessors() >= 1 && rt.getUptime() > 0 && ProcessHandle.current().pid() > 0
                    && os.getArch().equals("amd64") ? Boolean.TRUE
                    : "cpus " + Runtime.getRuntime().availableProcessors() + " arch " + os.getArch();
        });

        System.out.println("[java] core: " + (failed == 0 ? "all passed" : failed + " failed"));
        System.exit(failed == 0 ? 0 : 1);
    }
}
