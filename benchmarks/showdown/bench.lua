-- bench.lua — same workloads as bench.js, for Lua 5.5 (stock interpreter).
-- Prints: BENCH <name> <best_ms> <checksum>
local N = 1000000

local function benchIntAcc(iters)
  local s = 0
  for i = 0, iters - 1 do s = (s * 31 + i) % 1000003 end
  return s
end

local function benchArrDense(iters)
  local arr = {}
  for i = 0, iters - 1 do arr[i] = (i ~ (i >> 3)) & 0xffff end
  local sum = 0
  for i = 0, iters - 1 do sum = (sum + arr[i]) % 1000003 end
  return sum
end

local function stepHash(acc, x)
  local v = (((acc & 0xffffffff) << 5) - acc + x) & 0xffffffff
  if v >= 0x80000000 then v = v - 0x100000000 end
  return v
end

local function benchCallRet(iters)
  local h = 17
  for i = 0, iters - 1 do h = stepHash(h, i) end
  return h
end

local function fib(n)
  if n < 2 then return n end
  return fib(n - 1) + fib(n - 2)
end

local function sumTo(n)
  local s = 0
  for i = 1, n do s = s + i end
  return s
end

local function run(name, fn, arg, reps)
  local r = fn(arg)
  local best = 1e9
  for k = 1, reps do
    local t0 = os.clock()
    local v = fn(arg)
    local dt = (os.clock() - t0) * 1000
    if v ~= r then print("BENCH " .. name .. " MISMATCH") return end
    if dt < best then best = dt end
  end
  print(string.format("BENCH %s %.3f %s", name, best, tostring(r)))
end

run("w1_int_acc_1m", benchIntAcc, N, 5)
run("w2_arr_dense_1m", benchArrDense, N, 5)
run("w3_call_ret_1m", benchCallRet, N, 5)
run("w4_fib28", fib, 28, 3)
run("w5_sumto_10m", sumTo, 10000000, 3)
