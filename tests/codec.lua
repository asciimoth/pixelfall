local encode, decode = game.binary_encode, game.binary_decode
local byte, random = string.char, math.random

-- Test all readers on exactly the same bytes. Every accepted encoding is unique.
local function check(bytes, expected)
    local ok, value = pcall(decode, bytes)
    if expected ~= nil then assert(ok == expected, "unexpected acceptance or rejection") end
    check_wire(bytes, ok)
    if ok then
        assert(encode(value) == bytes, "noncanonical round trip")
        return value
    end
end

-- Exercise exact budgets, a one-byte shortfall, and a retry after each error.
for _, n in ipairs({0, 28, 29, 253, 254, 255, 256, 509, 510, 1021, 4093, 4094, 8185, 8186}) do
    local s = ("x"):rep(n)
    local bytes = encode(s)
    assert(bounded(s, #bytes) == bytes)
    assert(not pcall(bounded, s, #bytes - 1))
    assert(pcall(bounded, s, 4096) == (n <= 4093))
    assert(bounded(s, #bytes) == bytes)
    assert(check(bytes, true) == s)
end
assert(not pcall(bounded, game.null, 0))

-- Fill a 4 KiB buffer with one-byte numbers. A string key in
-- place of a numeric index keeps the count but leaves a hole.
local dense = {}
for i = 1, 4093 do dense[i] = i % 128 end
local full = encode(dense)
assert(#full == 4096 and bounded(dense, 4096) == full)
assert(not pcall(bounded, dense, 4095))
local copy = check(full, true)
for i = 1, 4093 do assert(copy[i] == dense[i]) end
dense[2048], dense["2048"] = nil, 0
assert(not pcall(bounded, dense, 4096))
dense[2048], dense["2048"] = game.null, nil
assert(check(bounded(dense, 4096), true)[2048] == game.null)

-- Consecutive unaligned 16- and 32-bit arguments in little-endian order.
local wide = {0x1234, -0x1235, 0x12345678, -0x12345679}
local packed = byte(0xc4, 0xf0, 0x34, 0x12, 0xf1, 0x34, 0x12,
                    0xf2, 0x78, 0x56, 0x34, 0x12, 0xf3, 0x78, 0x56, 0x34, 0x12)
assert(bounded(wide, #packed) == packed)
local unpacked = check(packed, true)
for i, n in ipairs(wide) do assert(unpacked[i] == n) end
for i = 0, #packed - 1 do check(packed:sub(1, i), false) end

-- Leave zero to nine bytes in scratch before numbers of every encoded width.
for left = 0, 9 do
    local prefix = ("p"):rep(256 - 3 - left) -- Array tag and two-byte string header.
    for _, n in ipairs({0, -33, 2048, 65536, 1.25}) do
        local value = {prefix, n}
        local bytes = byte(0xc2) .. encode(prefix) .. encode(n)
        assert(not pcall(bounded, value, #bytes - 1))
        assert(bounded(value, #bytes) == bytes)
        assert(bounded(value, 4096) == bytes)
    end
end

-- Cross the stack budget with nested objects. The child sorts between
-- the other keys so the parent resumes reading its slots after recursion.
local fields = game.null
for i = 1, 64 do
    local t = {child = fields}
    for j = 1, 16 do t[byte(90 + j)] = ("z"):rep(j) end
    fields = t
end
local deep = encode(fields)
assert(not pcall(bounded, fields, #deep - 1))
assert(bounded(fields, #deep) == deep)
local child = check(deep, true)
for i = 1, 64 do
    assert(child[byte(91)] == "z" and child[byte(106)] == ("z"):rep(16))
    child = child.child
end
assert(child == game.null)
assert(encode({fields}) == byte(0xc1) .. deep)
check(byte(0xc1) .. deep, true)

-- Every parent has an outstanding key after the nested child.
local prefix = (byte(0xd2, 0xa1) .. "a"):rep(256)
local suffix = (byte(0xa1) .. "b" .. byte(1)):rep(256)
check(prefix .. byte(0xc0) .. suffix, true)
check(prefix .. byte(0xc0) .. suffix:sub(1, -4) .. byte(0xa1) .. "a" .. byte(1), false)

-- A nested object has its own key order. Resume the parent's order after it.
local outer = byte(0xd2, 0xa1) .. "b" .. byte(0xd1, 0xa1) .. "z" .. byte(1, 0xa1)
local nested = check(outer .. "c" .. byte(2), true)
assert(nested.b.z == 1 and nested.c == 2)
check(outer .. "b" .. byte(2), false)
check(outer .. "a" .. byte(2), false)

-- Short keys can have equal zero-padded bytes. Mix in longer keys with
-- the same prefix and verify the exact order independently of the encoder.
local prefix = "1234567"
local names = {"", "\0", prefix, prefix .. "\0", prefix .. "\0\0", prefix .. "\0a",
               prefix .. "\1", prefix .. "\255", "\255"}
local object, expected = {}, byte(0xd0 + #names)
for i, name in ipairs(names) do
    object[name] = i
    expected = expected .. byte(0xa0 + #name) .. name .. byte(i)
end
assert(encode(object) == expected)
check(expected, true)

-- Cross the local index, Lua stack growth and copied-key boundaries.
-- Use keys with a common zero prefix and suffixes spanning the full byte range.
for _, count in ipairs({12, 13, 16, 17, 32, 33, 255, 256, 511, 512, 513, 1023, 1024, 1025,
                         65535, 65536}) do
    local object = {}
    for i = count - 1, 0, -1 do
        local key = byte(0, math.floor(i / 256), i % 256) .. (i % 2 == 0 and "suffix" or "")
        object[key] = i
    end
    local bytes = encode(object)
    if count <= 1025 then
        assert(not pcall(bounded, object, #bytes - 1))
        assert(bounded(object, #bytes) == bytes)
    end
    local copy = check(bytes, true)
    for key, value in pairs(object) do assert(copy[key] == value) end
    check(bytes:sub(1, -2), false)
end

-- Noncanonical forms, truncated children and key order are errors in every path.
for _, bytes in ipairs({
    "", byte(0xe0, 1), byte(0xf1, 0, 0), byte(0xf2, 0, 8, 0, 0),
    byte(0xf7) .. ("\0"):rep(8), byte(0xf7) .. ("\0"):rep(6) .. byte(0xf0, 0xff),
    byte(0xbd, 0), byte(0xcd, 1, 0), byte(0xdd, 1, 0xa0, 1),
    byte(0xbe, 29, 0) .. ("a"):rep(29), byte(0xbf, 0, 1, 0, 0) .. ("a"):rep(256),
    byte(0xce, 13, 0) .. byte(0xf6):rep(13),
    byte(0xc2, 0xc2, 0xc2, 1, 2), byte(0xd1, 0xa0, 0xc1),
    byte(0xd2, 0xa0, 0, 0xa0, 1), byte(0xd1, 1, 2),
    byte(0xd2, 0xa2, 97, 0, 1, 0xa1, 97, 2),
}) do check(bytes, false) end

local function same(a, b)
    if type(a) ~= "table" then
        assert(a == b and (a ~= 0 or 1 / a == 1 / b), "scalar changed")
        return
    end
    assert(type(b) == "table" and a ~= b, "table changed type or identity")
    for k, v in pairs(a) do same(v, b[k]) end
    for k in pairs(b) do assert(a[k] ~= nil, "unexpected key") end
end

local function bytes(n)
    local t = {}
    for i = 1, n do t[i] = byte(random(0, 255)) end
    return table.concat(t)
end

local numbers = {0, -1 / math.huge, -32, 127, 128, -2048, 2048, 65535, 65536, 2^32, -2^53}
local string_sizes = {0, 1, 28, 29, 254, 255, 256}
local table_sizes = {12, 13, 16, 17}
local function generate(depth)
    local kind = random(depth == 0 and 6 or 9)
    if kind == 1 then return game.null end
    if kind == 2 then return random(2) == 1 end
    if kind == 3 then return numbers[random(#numbers)] end
    if kind == 4 then return random(-100000, 100000) end
    if kind == 5 then return math.ldexp(random() - 0.5, random(-1073, 1023)) end
    if kind == 6 then
        if random(4) == 1 then return bytes(string_sizes[random(#string_sizes)]) end
        return bytes(random(0, 40))
    end
    local array = kind == 7
    local t = array and game.array() or {}
    -- Bias some tables toward key sorting and header transitions. Give wide
    -- tables scalar children so a generated tree stays within the Lua budget.
    local count = random(0, 4)
    if random(4) == 1 then
        count = table_sizes[random(#table_sizes)]
        depth = 1
    end
    for i = 1, count do
        local key = array and i or bytes(random(0, 32)) .. byte(i)
        t[key] = generate(depth - 1)
    end
    return t
end

local function exercise(seed)
    math.randomseed(seed)
    local value = generate(5)
    local encoded = encode(value)
    same(value, check(encoded, true))
    -- A prefix cannot contain a complete value. A changed byte may still be legal.
    local i = random(#encoded)
    check(encoded:sub(1, i - 1), false)
    check(encoded .. byte(random(0, 255)), false)
    local replacement = (encoded:byte(i) + random(1, 255)) % 256
    check(encoded:sub(1, i - 1) .. byte(replacement) .. encoded:sub(i + 1))
    check(bytes(random(0, 32)))
end

local first, count = ...
first, count = tonumber(first or "1"), tonumber(count or "512")
assert(first and first >= 0 and first % 1 == 0, "expected an integer seed")
assert(count and count > 0 and count % 1 == 0 and first + count <= 2^32, "invalid case range")
for seed = first, first + count - 1 do
    local ok, err = pcall(exercise, seed)
    if not ok then
        error(("make fuzz-codec FUZZ_SEED=%d FUZZ_CASES=1\n%s"):format(seed, err))
    end
end
