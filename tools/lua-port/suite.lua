-- Lua's libraries against InstantOS's C library (tools/run-lua-check.sh).
local n, bad = 0, 0
local function t(name, ok, why)
  n = n + 1
  if ok then print("ok " .. name) else bad = bad + 1; print("not ok " .. name .. (why and (": " .. tostring(why)) or "")) end
end

print(package.path)
t("integers are 64 bits", math.maxinteger == 9223372036854775807 and math.maxinteger + 1 == math.mininteger)
t("floats", string.format("%.14g", math.pi) == "3.1415926535898" and math.sqrt(2) ^ 2 - 2 < 1e-15)
t("math library", math.floor(-3.5) == -4 and math.fmod(7, 3) == 1 and math.tointeger(3.0) == 3 and math.huge > 1e308)
t("string.format", string.format("%5d|%-5s|%05.1f|%x|%q", 42, "ab", 3.14159, 255, "a\nb") == '   42|ab   |003.1|ff|"a\\\nb"')
t("patterns", ("key = value"):match("^(%w+)%s*=%s*(%w+)$") == "key" and ("a,b,,c"):gsub(",", ";") == "a;b;;c")
t("utf8", utf8.len("héllo·✓") == 7 and utf8.char(0x2713) == "✓")
t("string.pack", string.unpack("<i4", string.pack("<i4", -2)) == -2 and #string.pack("d", 1.5) == 8)
t("tonumber", tonumber("0x10") == 16 and tonumber("1e2") == 100.0 and tonumber("z", 36) == 35 and tonumber("") == nil)

local list = {}
for i = 1, 20000 do list[i] = (i * 7919) % 20011 end
table.sort(list)
local sorted = true
for i = 2, #list do if list[i - 1] > list[i] then sorted = false end end
t("table.sort", sorted and #list == 20000)
t("table library", table.concat({ 1, 2, 3 }, "-") == "1-2-3" and select("#", table.unpack({ 1, 2, 3 })) == 3)

local co = coroutine.wrap(function(a) local b = coroutine.yield(a + 1); return b * 2 end)
t("coroutines", co(1) == 2 and co(10) == 20)
local ok, err = pcall(function() error({ code = 5 }) end)
t("pcall and error values", not ok and err.code == 5)
t("error with position", select(2, pcall(error, "x", 0)) == "x" and tostring(select(2, pcall(function() local a = nil; return a.b end))):find("nil value"))
local closed = false
do local x <close> = setmetatable({}, { __close = function() closed = true end }) end
t("to-be-closed variables", closed)
t("goto and integer division", (function() local i = 0; ::top:: i = i + 1; if i < 5 then goto top end; return i end)() == 5 and -7 // 2 == -4)
local mt = setmetatable({}, { __index = function(_, k) return k .. "!" end, __call = function(_, a) return a + 1 end })
t("metatables", mt.hi == "hi!" and mt(1) == 2)

-- Garbage collection under load.
local before = collectgarbage("count")
for i = 1, 200000 do local s = { i, tostring(i), {} } end
collectgarbage(); collectgarbage()
t("the collector frees", collectgarbage("count") < before + 2048, collectgarbage("count"))
local weak = setmetatable({}, { __mode = "v" }); weak[1] = {}; collectgarbage()
t("weak tables", weak[1] == nil)
collectgarbage("generational")
local keep = {}
for i = 1, 100000 do keep[i % 1000 + 1] = { i } end
local mode = collectgarbage("incremental")
t("generational mode", mode == "generational" and #keep == 1000 and keep[1][1] == 100000, mode)

-- Files.
local path = os.tmpname()
local f = assert(io.open(path, "w"))
for i = 1, 1000 do f:write(i, "\n") end
t("write and seek", f:seek("cur") == 3893 and f:close())
local sum, lines = 0, 0
for line in io.lines(path) do sum = sum + tonumber(line); lines = lines + 1 end
t("io.lines", sum == 500500 and lines == 1000)
f = assert(io.open(path, "rb"))
t("read formats", f:read("n") == 1 and f:read("l") == "" and f:read(2) == "2\n" and f:seek("end") == 3893 and f:read("a") == "")
f:close()
f = assert(io.open(path, "a+")); f:write("tail\n"); f:seek("set", 0)
t("append and reread", f:read("l") == "1" and f:seek("end") == 3898); f:close()
t("rename and remove", os.rename(path, path .. ".2") and io.open(path) == nil and os.remove(path .. ".2") and not os.remove(path .. ".2"))
local _, msg, code = io.open("/nonexistent/x")
t("errno of a missing file", code == 2 and msg:find("No such file"), msg)
f = assert(io.open("/tmp/big.bin", "wb"))
local chunk = string.rep("0123456789abcdef", 4096)
for i = 1, 64 do f:write(chunk) end
f:close()
f = io.open("/tmp/big.bin", "rb"); local data = f:read("a"); f:close(); os.remove("/tmp/big.bin")
t("a 4 MiB file whole", #data == 64 * 65536 and data:sub(-16) == "0123456789abcdef")
f = io.tmpfile(); f:write("tmp"); f:seek("set"); t("io.tmpfile", f:read("a") == "tmp"); f:close()
f = io.open("/tmp/buf.txt", "w"); f:setvbuf("full", 4096); f:write("x"); f:flush(); f:close(); os.remove("/tmp/buf.txt")

-- The system.
t("os.time and os.date", os.time() > 1700000000 and os.date("!%Y-%m-%d %H:%M:%S", 86400) == "1970-01-02 00:00:00"
  and os.time({ year = 2026, month = 12, day = 4, hour = 12 }) - os.time({ year = 2026, month = 12, day = 3, hour = 12 }) == 86400)
local c0 = os.clock(); local x = 0; for i = 1, 3000000 do x = x + i % 7 end
t("os.clock advances", os.clock() > c0 and x == 8999997, os.clock() - c0)
t("os.getenv", os.getenv("HOME") == "/root" and os.getenv("NO_SUCH_VARIABLE") == nil)
local okx, how, status = os.execute("exit 3")
t("os.execute", okx == nil and how == "exit" and status == 3 and os.execute() == true)
local p = assert(io.popen("echo piped; echo two", "r"))
local out = p:read("a")
t("io.popen read", out == "piped\ntwo\n" and p:close())
p = assert(io.popen("cat > /tmp/popen.out", "w")); p:write("to the child\n"); p:close()
f = io.open("/tmp/popen.out"); t("io.popen write", f and f:read("a") == "to the child\n"); if f then f:close() end

-- Modules.
t("require of a Lua module", require("checkmod").answer == 42 and package.loaded.checkmod ~= nil)
t("dynamic loading is on", package.loadlib("/nonexistent.so", "*") == nil and select(3, package.loadlib("/nonexistent.so", "*")) == "open")
local chunk2 = load("return 1 + ...")
t("load and string.dump", chunk2(1) == 2 and load(string.dump(chunk2), "d", "b")(4) == 5)
t("os.setlocale", os.setlocale() ~= nil)

print(string.format("%s %d tests, %d failed", bad == 0 and "SUITE ok" or "SUITE FAILED", n, bad))
os.exit(bad == 0)
