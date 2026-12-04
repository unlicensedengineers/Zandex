// Processes, threads and signals: child processes with pipes, worker threads,
// a signal handler, exit codes. Prints PROC_OK and exits 0.
const assert = require("node:assert");
const cp = require("node:child_process");
const { Worker, isMainThread, parentPort, workerData } = require("node:worker_threads");

if (!isMainThread) {
  let n = 0;
  for (let i = 0; i < workerData.count; i++) n += i % 7;
  parentPort.postMessage({ id: workerData.id, n });
  return;
}
function ok(what) { console.log("ok " + what); }

async function main() {
  // a child with pipes for its stdio
  const out = cp.execFileSync(process.execPath, ["-e", "console.log(6 * 7)"], { encoding: "utf8" });
  assert.strictEqual(out.trim(), "42");
  ok("execFileSync");

  const child = cp.spawn(process.execPath, ["-e", "process.stdin.on('data', d => process.stdout.write(String(d).toUpperCase())); process.stdin.on('end', () => process.exit(7))"]);
  let got = "";
  child.stdout.on("data", (d) => { got += d; });
  child.stdin.end("through a pipe");
  const code = await new Promise((r) => child.on("exit", r));
  assert.strictEqual(got, "THROUGH A PIPE");
  assert.strictEqual(code, 7);
  ok("spawn, pipes, exit code");

  if (require("fs").existsSync("/bin/sh")) {
    const sh = cp.spawnSync("/bin/sh", ["-c", "echo from sh; exit 3"], { encoding: "utf8" });
    assert.strictEqual(sh.stdout, "from sh\n");
    assert.strictEqual(sh.status, 3);
    ok("a shell");
  } else {
    console.log("   no /bin/sh in this image: the shell check is skipped");
  }

  // a child killed by a signal
  const sleeper = cp.spawn(process.execPath, ["-e", "setTimeout(() => {}, 60000)"]);
  await new Promise((r) => setTimeout(r, 300));
  sleeper.kill("SIGTERM");
  const signal = await new Promise((r) => sleeper.on("exit", (c, s) => r(s)));
  assert.strictEqual(signal, "SIGTERM");
  ok("kill");

  // our own signal handler
  const caught = new Promise((r) => process.once("SIGUSR2", () => r(true)));
  process.kill(process.pid, "SIGUSR2");
  assert(await caught);
  ok("signal handler");

  // worker threads
  const results = await Promise.all([1, 2, 3, 4].map((id) => new Promise((resolve, reject) => {
    const w = new Worker(__filename, { workerData: { id, count: 3000000 } });
    w.on("message", resolve);
    w.on("error", reject);
  })));
  assert.deepStrictEqual(results.map((r) => r.id), [1, 2, 3, 4]);
  assert(results.every((r) => r.n === results[0].n && r.n > 0));
  ok("worker threads");

  const shared = new Int32Array(new SharedArrayBuffer(4));
  const waiter = new Worker("const { workerData } = require('node:worker_threads'); Atomics.wait(workerData, 0, 0); workerData[0] = 2; Atomics.notify(workerData, 0);", { eval: true, workerData: shared });
  await new Promise((r) => setTimeout(r, 100));
  Atomics.store(shared, 0, 1);
  Atomics.notify(shared, 0);
  await new Promise((r) => waiter.on("exit", r));
  assert.strictEqual(shared[0], 2);
  ok("Atomics.wait across threads");
  console.log("PROC_OK");
}
main().catch((e) => { console.log("FAIL " + (e && e.stack || e)); process.exit(1); });
