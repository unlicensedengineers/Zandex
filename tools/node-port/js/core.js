// The event loop and the core modules that need no network: timers, files,
// streams, crypto, zlib, os, the module loaders. Prints CORE_OK and exits 0.
const assert = require("node:assert");
const fs = require("node:fs");
const fsp = require("node:fs/promises");
const os = require("node:os");
const path = require("node:path");
const crypto = require("node:crypto");
const zlib = require("node:zlib");
const { promisify } = require("node:util");
const { pipeline } = require("node:stream/promises");

function ok(what) { console.log("ok " + what); }

async function main() {
  // timers
  const t0 = performance.now();
  await new Promise((r) => setTimeout(r, 100));
  const took = performance.now() - t0;
  assert(took >= 95 && took < 500, `setTimeout(100) took ${took}`);
  let ticks = 0;
  await new Promise((r) => { const i = setInterval(() => { if (++ticks === 5) { clearInterval(i); r(); } }, 10); });
  await new Promise((r) => setImmediate(r));
  await new Promise((r) => process.nextTick(r));
  ok("timers");

  // files, sync and through the thread pool
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "node-core-"));
  const file = path.join(dir, "a.txt");
  fs.writeFileSync(file, "one\n");
  fs.appendFileSync(file, "two\n");
  assert.strictEqual(fs.readFileSync(file, "utf8"), "one\ntwo\n");
  assert.strictEqual(fs.statSync(file).size, 8);
  await fsp.writeFile(path.join(dir, "b.bin"), crypto.randomBytes(300000));
  const many = await Promise.all(Array.from({ length: 40 }, (_, i) => fsp.writeFile(path.join(dir, `f${i}`), String(i)).then(() => fsp.readFile(path.join(dir, `f${i}`), "utf8"))));
  assert.deepStrictEqual(many, Array.from({ length: 40 }, (_, i) => String(i)));
  assert.strictEqual((await fsp.readdir(dir)).length, 42);
  await fsp.rename(file, path.join(dir, "c.txt"));
  assert(!fs.existsSync(file) && fs.existsSync(path.join(dir, "c.txt")));
  ok("files");

  // streams: a file gzipped through a pipeline and back
  await pipeline(fs.createReadStream(path.join(dir, "b.bin")), zlib.createGzip(), fs.createWriteStream(path.join(dir, "b.gz")));
  await pipeline(fs.createReadStream(path.join(dir, "b.gz")), zlib.createGunzip(), fs.createWriteStream(path.join(dir, "b.out")));
  assert(fs.readFileSync(path.join(dir, "b.bin")).equals(fs.readFileSync(path.join(dir, "b.out"))));
  assert.strictEqual(zlib.brotliDecompressSync(zlib.brotliCompressSync("brotli")).toString(), "brotli");
  ok("streams and zlib");

  fs.rmSync(dir, { recursive: true });
  assert(!fs.existsSync(dir));
  ok("rm -r");

  // crypto (OpenSSL)
  assert.strictEqual(crypto.createHash("sha256").update("abc").digest("hex"),
    "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  const key = await promisify(crypto.scrypt)("password", "salt", 32);
  const iv = crypto.randomBytes(12);
  const enc = crypto.createCipheriv("aes-256-gcm", key, iv);
  const secret = Buffer.concat([enc.update("secret text"), enc.final()]);
  const dec = crypto.createDecipheriv("aes-256-gcm", key, iv).setAuthTag(enc.getAuthTag());
  assert.strictEqual(Buffer.concat([dec.update(secret), dec.final()]).toString(), "secret text");
  const { publicKey, privateKey } = crypto.generateKeyPairSync("ed25519");
  assert(crypto.verify(null, Buffer.from("msg"), publicKey, crypto.sign(null, Buffer.from("msg"), privateKey)));
  assert.strictEqual(crypto.randomUUID().length, 36);
  ok("crypto");

  // the machine
  assert.strictEqual(os.platform(), "linux");
  assert(os.totalmem() > 64 * 1024 * 1024 && os.freemem() > 0);
  assert(os.availableParallelism() >= 1);
  assert(os.hostname().length > 0 && os.homedir().length > 0);
  console.log(`   ${os.availableParallelism()} CPUs, ${Math.round(os.totalmem() / 1048576)} MiB, uptime ${Math.round(os.uptime())} s, ${os.hostname()}, ${os.release()}`);
  ok("os");

  // modules: CommonJS from a file, ES modules, JSON
  const mdir = fs.mkdtempSync(path.join(os.tmpdir(), "node-mod-"));
  fs.writeFileSync(path.join(mdir, "cjs.js"), "module.exports = { n: 6 * 7 };");
  fs.writeFileSync(path.join(mdir, "esm.mjs"), "export const n = 42; export default import.meta.url;");
  fs.writeFileSync(path.join(mdir, "d.json"), '{"n": 42}');
  assert.strictEqual(require(path.join(mdir, "cjs.js")).n, 42);
  assert.strictEqual(require(path.join(mdir, "d.json")).n, 42);
  const esm = await import(path.join(mdir, "esm.mjs"));
  assert(esm.n === 42 && esm.default.startsWith("file://"));
  fs.rmSync(mdir, { recursive: true });
  ok("modules");

  assert.strictEqual(new Intl.NumberFormat("de-DE").format(1234.5), "1.234,5");
  assert.strictEqual(new TextDecoder("utf-8").decode(new TextEncoder().encode("grüß")), "grüß");
  assert.strictEqual(new URL("https://example.com:8443/a?b=c#d").port, "8443");
  ok("intl, encoding, url");
  console.log("CORE_OK");
}
main().catch((e) => { console.log("FAIL " + (e && e.stack || e)); process.exit(1); });
