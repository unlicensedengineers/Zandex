// Sockets on the loopback address: a TCP echo server with many clients at
// once, an HTTP server and fetch, UDP, a Unix socket. Prints NET_OK, exits 0.
const assert = require("node:assert");
const net = require("node:net");
const http = require("node:http");
const dgram = require("node:dgram");
const crypto = require("node:crypto");

function ok(what) { console.log("ok " + what); }
const listening = (server, ...args) => new Promise((resolve, reject) => { server.once("error", reject); server.listen(...args, () => resolve(server.address())); });

async function main() {
  // TCP echo, 20 clients at once, 200 KB each
  const echo = net.createServer((s) => s.pipe(s));
  const { port } = await listening(echo, 0, "127.0.0.1");
  const payload = crypto.randomBytes(200000);
  await Promise.all(Array.from({ length: 20 }, () => new Promise((resolve, reject) => {
    const chunks = [];
    const c = net.connect(port, "127.0.0.1", () => c.end(payload));
    c.on("data", (d) => chunks.push(d));
    c.on("end", () => { try { assert(Buffer.concat(chunks).equals(payload)); resolve(); } catch (e) { reject(e); } });
    c.on("error", reject);
  })));
  await new Promise((r) => echo.close(r));
  ok("tcp echo");

  // a refused connection is an error, not a hang
  const refused = await new Promise((r) => net.connect(port, "127.0.0.1").on("error", (e) => r(e.code)).on("connect", () => r("connected")));
  assert.strictEqual(refused, "ECONNREFUSED");
  ok("connection refused");

  // HTTP: a server, keep-alive requests, fetch
  const server = http.createServer((req, res) => {
    let body = "";
    req.on("data", (d) => { body += d; });
    req.on("end", () => { res.setHeader("content-type", "application/json"); res.end(JSON.stringify({ method: req.method, url: req.url, body })); });
  });
  const addr = await listening(server, 0, "127.0.0.1");
  const base = `http://127.0.0.1:${addr.port}`;
  for (let i = 0; i < 30; i++) {
    const r = await fetch(`${base}/n/${i}`, { method: "POST", body: "x".repeat(i * 100) });
    const j = await r.json();
    assert(r.status === 200 && j.method === "POST" && j.url === `/n/${i}` && j.body.length === i * 100);
  }
  const all = await Promise.all(Array.from({ length: 30 }, (_, i) => fetch(`${base}/p/${i}`).then((r) => r.json())));
  assert(all.every((j, i) => j.url === `/p/${i}`));
  server.closeAllConnections();
  await new Promise((r) => server.close(r));
  ok("http and fetch");

  // UDP
  const a = dgram.createSocket("udp4"), b = dgram.createSocket("udp4");
  await new Promise((r) => a.bind(0, "127.0.0.1", r));
  const heard = new Promise((r) => a.once("message", (m, from) => r([String(m), from.address])));
  b.send("datagram", a.address().port, "127.0.0.1");
  assert.deepStrictEqual(await heard, ["datagram", "127.0.0.1"]);
  a.close(); b.close();
  ok("udp");

  // a Unix socket
  const path = `/tmp/node-net-${process.pid}.sock`;
  const us = net.createServer((s) => s.end("unix"));
  await listening(us, path);
  const said = await new Promise((resolve, reject) => { let t = ""; net.connect(path).on("data", (d) => { t += d; }).on("end", () => resolve(t)).on("error", reject); });
  assert.strictEqual(said, "unix");
  await new Promise((r) => us.close(r));
  ok("unix socket");
  console.log("NET_OK");
}
main().catch((e) => { console.log("FAIL " + (e && e.stack || e)); process.exit(1); });
