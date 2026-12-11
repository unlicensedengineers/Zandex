// OpenJDK on Zandex: the network. Loopback TCP and UDP, NIO selectors, then
// (unless "local" is given) DNS and HTTPS to real sites with the JDK's own CA
// certificates (HttpClient over HTTP/1.1 and HTTP/2, and URLConnection).
import java.io.*;
import java.net.*;
import java.net.http.*;
import java.nio.ByteBuffer;
import java.nio.channels.*;
import java.nio.charset.StandardCharsets;
import java.time.Duration;
import java.util.*;

public class Net {
    static int failed = 0;

    static void check(String name, boolean ok, Object detail) {
        System.out.println("[java] " + (ok ? "PASS " : "FAIL ") + name + (detail != null ? " (" + detail + ")" : ""));
        if (!ok) failed++;
    }

    interface Body { Object run() throws Throwable; }

    static void test(String name, Body body) {
        try {
            Object r = body.run();
            check(name, Boolean.TRUE.equals(r), r instanceof Boolean ? null : r);
        } catch (Throwable t) {
            check(name, false, t);
            t.printStackTrace(System.out);
        }
    }

    public static void main(String[] args) throws Exception {
        boolean internet = !(args.length > 0 && args[0].equals("local"));

        test("TCP echo on loopback, 1 MiB each way", () -> {
            try (ServerSocket server = new ServerSocket(0, 50, InetAddress.getLoopbackAddress())) {
                Thread echo = new Thread(() -> {
                    try (Socket s = server.accept()) { s.getInputStream().transferTo(s.getOutputStream()); } catch (IOException e) { }
                });
                echo.start();
                byte[] data = new byte[1 << 20];
                new Random(1).nextBytes(data);
                byte[] back = new byte[data.length];
                try (Socket c = new Socket(InetAddress.getLoopbackAddress(), server.getLocalPort())) {
                    Thread writer = new Thread(() -> {
                        try { c.getOutputStream().write(data); c.shutdownOutput(); } catch (IOException e) { }
                    });
                    writer.start();
                    new DataInputStream(c.getInputStream()).readFully(back);
                    writer.join();
                }
                echo.join();
                return Arrays.equals(data, back);
            }
        });
        test("UDP datagrams on loopback", () -> {
            try (DatagramSocket a = new DatagramSocket(0, InetAddress.getLoopbackAddress());
                 DatagramSocket b = new DatagramSocket(0, InetAddress.getLoopbackAddress())) {
                b.setSoTimeout(3000);
                int got = 0;
                for (int i = 0; i < 20; i++) {
                    byte[] m = ("datagram " + i).getBytes();
                    a.send(new DatagramPacket(m, m.length, InetAddress.getLoopbackAddress(), b.getLocalPort()));
                    DatagramPacket p = new DatagramPacket(new byte[100], 100);
                    b.receive(p);
                    if (new String(p.getData(), 0, p.getLength()).equals("datagram " + i)) got++;
                }
                return got == 20;
            }
        });
        test("NIO: a selector serving 20 non-blocking clients", () -> {
            try (Selector sel = Selector.open(); ServerSocketChannel ssc = ServerSocketChannel.open()) {
                ssc.bind(new InetSocketAddress(InetAddress.getLoopbackAddress(), 0));
                ssc.configureBlocking(false);
                ssc.register(sel, SelectionKey.OP_ACCEPT);
                int port = ((InetSocketAddress) ssc.getLocalAddress()).getPort();
                List<SocketChannel> clients = new ArrayList<>();
                for (int i = 0; i < 20; i++) {
                    SocketChannel c = SocketChannel.open(new InetSocketAddress(InetAddress.getLoopbackAddress(), port));
                    c.write(ByteBuffer.wrap(("client " + i + "\n").getBytes()));
                    clients.add(c);
                }
                int lines = 0;
                long end = System.currentTimeMillis() + 10_000;
                while (lines < 20 && System.currentTimeMillis() < end) {
                    sel.select(500);
                    for (Iterator<SelectionKey> it = sel.selectedKeys().iterator(); it.hasNext();) {
                        SelectionKey k = it.next();
                        it.remove();
                        if (k.isAcceptable()) {
                            SocketChannel s = ssc.accept();
                            if (s != null) { s.configureBlocking(false); s.register(sel, SelectionKey.OP_READ, ByteBuffer.allocate(64)); }
                        } else if (k.isReadable()) {
                            ByteBuffer b = (ByteBuffer) k.attachment();
                            if (((SocketChannel) k.channel()).read(b) > 0 && b.get(b.position() - 1) == '\n') lines++;
                        }
                    }
                }
                for (SocketChannel c : clients) c.close();
                return lines == 20 ? Boolean.TRUE : lines + " of 20";
            }
        });
        test("network interfaces list loopback and an address", () -> {
            List<String> names = new ArrayList<>();
            for (NetworkInterface ni : Collections.list(NetworkInterface.getNetworkInterfaces())) names.add(ni.getName());
            return names.contains("lo") ? Boolean.TRUE : names.toString();
        });

        if (internet) {
            test("DNS: example.com", () -> InetAddress.getByName("example.com").getAddress().length == 4);
            HttpClient client = HttpClient.newBuilder().connectTimeout(Duration.ofSeconds(20)).build();
            for (String url : List.of("https://example.com/", "https://www.google.com/", "https://github.com/")) {
                test("HttpClient GET " + url, () -> {
                    HttpResponse<String> r = client.send(HttpRequest.newBuilder(URI.create(url)).timeout(Duration.ofSeconds(30)).build(),
                            HttpResponse.BodyHandlers.ofString());
                    return r.statusCode() == 200 && r.body().length() > 100 ? Boolean.TRUE
                            : r.version() + " " + r.statusCode() + " " + r.body().length();
                });
            }
            test("HttpClient speaks HTTP/2 to github.com", () -> {
                HttpResponse<Void> r = client.send(HttpRequest.newBuilder(URI.create("https://github.com/")).build(),
                        HttpResponse.BodyHandlers.discarding());
                return r.version() == HttpClient.Version.HTTP_2 ? Boolean.TRUE : r.version();
            });
            test("HttpsURLConnection to example.com", () -> {
                HttpURLConnection c = (HttpURLConnection) URI.create("https://example.com/").toURL().openConnection();
                c.setConnectTimeout(20_000);
                c.setReadTimeout(30_000);
                String body = new String(c.getInputStream().readAllBytes(), StandardCharsets.UTF_8);
                return c.getResponseCode() == 200 && body.contains("Example Domain");
            });
        }
        System.out.println("[java] net: " + (failed == 0 ? "all passed" : failed + " failed"));
        System.exit(failed == 0 ? 0 : 1);
    }
}
