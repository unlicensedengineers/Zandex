// Flags: --allow-natives-syntax
// The compilers themselves: a function is run in the interpreter, then
// compiled by the optimizing compiler on request and must still be right,
// then deoptimized by a type it was not compiled for.
function check(what, ok) {
  if (!ok) { print("FAIL " + what); quit(1); }
  print("ok " + what);
}
function add(a, b) { return a + b; }
%PrepareFunctionForOptimization(add);
add(1, 2); add(3, 4);
%OptimizeFunctionOnNextCall(add);
check("optimized result", add(20, 22) === 42);
const optimized = 1 << 4;
check("runs optimized code", (%GetOptimizationStatus(add) & optimized) !== 0);
check("deoptimizes", add("a", "b") === "ab");
check("after the deopt", (%GetOptimizationStatus(add) & optimized) === 0);
print("TIERS_OK");
