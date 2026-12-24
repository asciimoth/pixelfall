local json, from_json = data.json_encode, data.json_decode
local binary, from_binary = data.binary_encode, data.binary_decode
local byte = string.char
local function rejects(fn, ...)
    local ok, message = pcall(fn, ...)
    assert(not ok and type(message) == "string", tostring(message))
end

local function check(encode, decode, overhead)
    assert(decode(encode(nil)) == data.null)
    assert(decode(encode(data.null)) == data.null)
    local negative_zero = -1 / math.huge
    assert(1 / decode(encode(negative_zero)) == -math.huge)
    local items = decode(encode({42}))
    table.remove(items)
    collectgarbage()
    assert(encode(items) == encode(data.array()))
    assert(getmetatable(items) == nil and getmetatable(decode(encode(items))) == nil)
    items.x = 1
    rejects(encode, items)
    local weak = setmetatable({data.array(), decode(encode({1}))}, {__mode = "v"})
    collectgarbage()
    assert(next(weak) == nil)
    for _, value in ipairs({true, false, 0, -1, 23, 24, -24, -25, 255, 256, 65535,
                            65536, 2^32, 2^53-1, 2^53, -2^53, 0.125, 1.1, 1e308,
                            1e-308, "", "a\0b", "☃", ('"\n'):rep(32768)}) do
        assert(decode(encode(value)) == value)
    end
    local shared = {false, data.null, "x\0", {y = 4}}
    local original = {a = shared, b = shared, ["a\0"] = data.array(), [""] = {}}
    local encoded = encode(original)
    local copy = decode(encoded)
    assert(encode(copy) == encoded)
    assert(copy.a ~= copy.b and copy.a ~= shared and original.a == original.b)
    assert(#copy.b == 4 and not copy.b[1] and copy.b[2] == data.null)
    assert(copy.a[3] == "x\0" and copy.a[4].y == 4)
    assert(encode(copy["a\0"]) ~= encode(copy[""]))
    local reverse = {}
    for _, key in ipairs({"b", "a\0", "a", ""}) do reverse[key] = original[key] end
    assert(encode(reverse) == encoded)

    -- Keep the indices in LuaJIT's hash part so iteration can differ from array order.
    local new_table = require("table.new")
    local hashed = new_table(0, 16)
    for i = 12, 1, -1 do hashed[i] = {i, false} end
    local ordered = decode(encode(hashed))
    assert(#ordered == 12)
    for i = 1, 12 do
        assert(ordered[i][1] == i and ordered[i][2] == false)
    end
    hashed[4] = nil
    rejects(encode, hashed)
    hashed[4] = ordered[4]
    hashed[20] = true
    rejects(encode, hashed)
    hashed[20] = nil
    assert(encode(hashed) == encode(ordered))

    -- Length and entry count can both be three despite the missing second index.
    local sparse = new_table(3, 1)
    sparse[1], sparse[3], sparse[100] = true, true, true
    rejects(encode, sparse)
    sparse[100], sparse["2"] = nil, true
    rejects(encode, {sparse})
    sparse["2"], sparse[2] = nil, data.null
    assert(decode(encode({sparse}))[1][2] == data.null)

    local nested = true
    for i = 1, 1024 do
        nested = i % 2 == 0 and {a = i, child = nested, z = true} or {i, nested, false}
    end
    assert(encode(decode(encode(nested))) == encode(nested))
    local deep_cycle = {}
    local tail = deep_cycle
    for _ = 1, 256 do
        tail.next = {}
        tail = tail.next
    end
    tail.next = deep_cycle
    rejects(encode, deep_cycle)
    local cycle = {}
    cycle.next = {cycle}
    rejects(encode, cycle)
    rejects(encode, setmetatable({}, {}))
    rejects(encode, {1, x = 2})
    rejects(encode, {1, ["2"] = 2})
    rejects(encode, {1, 2, [0] = 3})
    rejects(encode, {[2] = "hole"})
    rejects(encode, {[0] = 1})
    rejects(encode, {[1.5] = 1})
    rejects(encode, {[false] = 1})
    rejects(encode, {fn = print})
    rejects(encode, math.huge)
    rejects(encode, 0/0)
    rejects(encode)
    rejects(decode, 42)
    rejects(decode, "")
    rejects(decode, encoded .. encoded)

    local large = ("a"):rep(1024 * 1024)
    local fits = large:sub(1, #large - overhead)
    local full = encode(fits)
    assert(#full == #large and decode(full) == fits)
    assert(decode(encode(large)) == large)
    local repeated = large:sub(1, 65536)
    for _ = 1, 5 do repeated = {repeated, repeated} end
    local expanded = decode(encode(repeated))
    for _ = 1, 5 do expanded = expanded[2] end
    assert(expanded == large:sub(1, 65536))
    assert(decode(encode("retry")) == "retry")
end

rejects(data.array, {})
local items = data.array()
items[1] = 2
assert(json(items) == "[2]")
items[1] = nil
assert(json(items) == "[]")
check(json, from_json, 2)
assert(json({z = {}, a = {1, data.null, data.array()}}) == '{"a":[1,null,[]],"z":{}}')
assert(from_json([[ "\uD83D\uDE80\u0000\n\t\\" ]]) == "🚀\0\n\t\\")
assert(from_json("  -2.5e2\n") == -250)
rejects(json, byte(255))
for _, bad in ipairs({'[1,]', '[,1]', '{"a":1,"a":2}', [[{"a":false,"\u0061":0}]],
                       "NaN", "1e999", "01", "true\0", '"\n"', '"' .. byte(255) .. '"',
                       [["\uD800"]], ("["):rep(256) .. ("]"):rep(255)}) do
    rejects(from_json, bad)
end

check(binary, from_binary, 5)
local raw = byte(0, 255, 128)
assert(from_binary(binary({[raw] = raw}))[raw] == raw)
rejects(json, {[raw] = true})

-- Cross the stack index limit with keys that differ only after byte eight.
-- The shorter prefix and embedded NUL must survive both sorting and lookup.
local wide, fields = {abcdefgh = false}, {'"abcdefgh":false'}
for i = 1024, 1, -1 do
    local suffix = ("%04d"):format(i)
    wide["abcdefgh\0" .. suffix] = i
    fields[i + 1] = '"abcdefgh\\u0000' .. suffix .. '":' .. i
end
assert(json(wide) == "{" .. table.concat(fields, ",") .. "}")
local restored = from_binary(binary(wide))
for key, value in pairs(wide) do assert(restored[key] == value) end
assert(binary(restored) == binary(wide))

local sample = {x = {-25, 24, 256, false, true, data.null, raw}}
local bytes = byte(0xd1, 0xa1, 120, 0xc7, 0x98, 24, 0xe1, 0,
                   0xf4, 0xf5, 0xf6, 0xa3) .. raw
assert(binary(sample) == bytes)
assert(binary(1.5) == byte(0xf7) .. ("\0"):rep(6) .. byte(0xf8, 0x3f))
assert(binary(2048) == byte(0xf0, 0, 8))
assert(binary(-65537) == byte(0xf3, 0, 0, 1, 0))
for _, case in ipairs({{0,1}, {127,1}, {128,2}, {-32,1}, {-33,2}, {2047,2}, {-2048,2},
                       {2048,3}, {-2049,3}, {65535,3}, {-65536,3}, {65536,5}, {-65537,5},
                       {2^32-1,5}, {-2^32,5}, {2^32,9}, {-2^32-1,9}, {1.25,9}}) do
    local encoded = binary(case[1])
    assert(#encoded == case[2] and from_binary(encoded) == case[1])
    for i = 0, #encoded - 1 do rejects(from_binary, encoded:sub(1, i)) end
end

local array, object = {}, {}
for _, n in ipairs({12, 13, 16, 17, 28, 29, 255, 256, 512, 513, 1024, 1025, 65535, 65536}) do
    local s = ("z"):rep(n)
    local extra = n <= 255 and 2 or n <= 65535 and 3 or 5
    assert(#binary(s) == n + (n <= 28 and 1 or extra) and from_binary(binary(s)) == s)
    for i = #array + 1, n do array[i] = true end
    local encoded = binary(array)
    assert(#encoded == n + (n <= 12 and 1 or extra) and #from_binary(encoded) == n)
    if n <= 1025 then
        for i = 1, n do object["k" .. i] = {child = i} end
        local copy = from_binary(binary(object))
        assert(copy["k" .. n].child == n and binary(copy) == binary(object))
        assert(json(from_json(json(object))) == json(object))
    end
end
for i = 0, #bytes - 1 do rejects(from_binary, bytes:sub(1, i)) end
for _, bad in ipairs({byte(0xff), byte(0xd1, 1, 2), byte(0xd2, 0xa0, 0, 0xa0, 1),
                       byte(0xd2, 0xa1, 97, 0, 0xa0, 1), byte(0xf8), byte(0xbd), byte(0xbe, 1),
                       byte(0xf7) .. ("\0"):rep(6) .. byte(0xf0, 0x7f),
                       byte(0xf7) .. byte(255):rep(8), byte(0xc1):rep(256),
                       byte(0xbf) .. byte(255):rep(4), byte(0xcf) .. byte(255):rep(4),
                       byte(0xdf) .. byte(255):rep(4)}) do
    rejects(from_binary, bad)
end
