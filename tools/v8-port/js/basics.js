// Language and library basics, enough work that the optimizing compilers run.
function check(what, ok) {
  if (!ok) { print("FAIL " + what); quit(1); }
  print("ok " + what);
}
function fib(n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
check("recursion", fib(30) === 832040);

let sum = 0;
for (let i = 0; i < 20000000; i++) sum = (sum + i * 3) | 0;
check("hot loop", sum === 1628683392);

const a = Array.from({ length: 200000 }, (_, i) => (i * 7919) % 100003);
a.sort((x, y) => x - y);
check("sort", a.every((v, i) => i === 0 || a[i - 1] <= v));

const m = new Map();
for (let i = 0; i < 300000; i++) m.set("k" + i, { i, s: "v" + i });
check("map", m.size === 300000 && m.get("k123456").s === "v123456");

check("regexp", "2026-12-04".replace(/(\d+)-(\d+)-(\d+)/, "$3.$2.$1") === "04.12.2026");
check("json", JSON.parse(JSON.stringify({ a: [1, 2, { b: "c" }] })).a[2].b === "c");
check("bigint", 2n ** 100n === 1267650600228229401496703205376n);
check("float", Math.abs(Math.sin(1) ** 2 + Math.cos(1) ** 2 - 1) < 1e-15);
check("date", new Date(Date.UTC(2026, 11, 4)).toISOString() === "2026-12-04T00:00:00.000Z");
check("clock", Date.now() > 1700000000000);

class Shape { area() { return 0; } }
class Sq extends Shape { constructor(s) { super(); this.s = s; } area() { return this.s * this.s; } }
class Ci extends Shape { constructor(r) { super(); this.r = r; } area() { return 3 * this.r * this.r; } }
let total = 0;
for (let i = 0; i < 3000000; i++) total += (i & 1 ? new Sq(2) : new Ci(1)).area();
check("polymorphism", total === 1500000 * 4 + 1500000 * 3);

try { null.x; check("exception", false); } catch (e) { check("exception", e instanceof TypeError); }

let garbage = [];
for (let round = 0; round < 40; round++) {
  garbage = [];
  for (let i = 0; i < 100000; i++) garbage.push({ round, i, text: "x".repeat(20) });
}
check("gc", garbage.length === 100000);

let resolved = 0;
Promise.all([1, 2, 3].map(async (x) => x * 2)).then((v) => { resolved = v.reduce((p, q) => p + q); });
setTimeout(() => { check("promises", resolved === 12); print("BASICS_OK"); }, 0);
