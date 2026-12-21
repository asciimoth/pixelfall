local json, from_json = game.json_encode, game.json_decode
local cbor, from_cbor = game.cbor_encode, game.cbor_decode
local byte = string.char
local function rejects(fn, ...)
    local ok, message = pcall(fn, ...)
    assert(not ok and type(message) == "string", tostring(message))
end

local function check(encode, decode, overhead)
    assert(decode(encode(nil)) == game.null)
    assert(decode(encode(game.null)) == game.null)
    local negative_zero = -1 / math.huge
    assert(1 / decode(encode(negative_zero)) == -math.huge)
    local items = decode(encode({42}))
    table.remove(items)
    collectgarbage()
    assert(encode(items) == encode(game.array()))
    assert(getmetatable(items) == nil and getmetatable(decode(encode(items))) == nil)
    items.x = 1
    rejects(encode, items)
    local weak = setmetatable({game.array(), decode(encode({1}))}, {__mode = "v"})
    collectgarbage()
    assert(next(weak) == nil)
    for _, value in ipairs({true, false, 0, -1, 23, 24, -24, -25, 255, 256, 65535,
                            65536, 2^32, 2^53-1, 2^53, -2^53, 0.125, 1.1, 1e308,
                            1e-308, "", "a\0b", "☃", ('"\n'):rep(32768)}) do
        assert(decode(encode(value)) == value)
    end
    local shared = {false, game.null, "x\0", {y = 4}}
    local original = {a = shared, b = shared, ["a\0"] = game.array(), [""] = {}}
    local encoded = encode(original)
    local copy = decode(encoded)
    assert(encode(copy) == encoded)
    assert(copy.a ~= copy.b and copy.a ~= shared and original.a == original.b)
    assert(#copy.b == 4 and not copy.b[1] and copy.b[2] == game.null)
    assert(copy.a[3] == "x\0" and copy.a[4].y == 4)
    assert(encode(copy["a\0"]) ~= encode(copy[""]))
    local reverse = {}
    for _, key in ipairs({"b", "a\0", "a", ""}) do reverse[key] = original[key] end
    assert(encode(reverse) == encoded)

    local nested = true
    for _ = 1, 64 do nested = {child = nested} end
    assert(encode(decode(encode(nested))) == encode(nested))
    rejects(encode, {nested})
    local cycle = {}
    cycle.next = {cycle}
    rejects(encode, cycle)
    rejects(encode, setmetatable({}, {}))
    rejects(encode, {1, x = 2})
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
    rejects(encode, fits .. "a")
    rejects(encode, large)
    rejects(decode, large .. "a")
    local repeated = large:sub(1, 65536)
    for _ = 1, 20 do repeated = {repeated, repeated} end
    rejects(encode, repeated)
    assert(decode(encode("retry")) == "retry")
end

rejects(game.array, {})
local items = game.array()
items[1] = 2
assert(json(items) == "[2]")
items[1] = nil
assert(json(items) == "[]")
check(json, from_json, 2)
assert(json({z = {}, a = {1, game.null, game.array()}}) == '{"a":[1,null,[]],"z":{}}')
assert(from_json([[ "\uD83D\uDE80\u0000\n\t\\" ]]) == "🚀\0\n\t\\")
assert(from_json("  -2.5e2\n") == -250)
rejects(json, byte(255))
for _, bad in ipairs({'[1,]', '[,1]', '{"a":1,"a":2}', [[{"a":false,"\u0061":0}]],
                       "NaN", "1e999", "01", "true\0", '"\n"', '"' .. byte(255) .. '"',
                       [["\uD800"]], ("["):rep(65) .. ("]"):rep(65)}) do
    rejects(from_json, bad)
end

check(cbor, from_cbor, 5)
local raw = byte(0, 255, 128)
assert(from_cbor(cbor({[raw] = raw}))[raw] == raw)
local sample = {x = {-25, 24, 256, false, true, game.null, raw}}
local bytes = byte(0xa1, 0x41, 120, 0x87, 0x38, 24, 0x18, 24, 0x19, 1, 0,
                   0xf4, 0xf5, 0xf6, 0x43) .. raw
assert(cbor(sample) == bytes)
assert(cbor(1.5) == byte(0xfb, 0x3f, 0xf8) .. ("\0"):rep(6))
local limit = byte(0, 32) .. ("\0"):rep(6)
local below = byte(0, 31) .. byte(255):rep(6)
assert(cbor(2^53) == byte(0x1b) .. limit)
assert(cbor(-2^53) == byte(0x3b) .. below)
assert(from_cbor(byte(0x1b) .. limit) == 2^53)
assert(from_cbor(byte(0x3b) .. below) == -2^53)
rejects(from_cbor, byte(0x1b) .. limit:sub(1, -2) .. byte(1))
rejects(from_cbor, byte(0x3b) .. limit)
for i = 0, #bytes - 1 do rejects(from_cbor, bytes:sub(1, i)) end
for _, bad in ipairs({byte(0x9f), byte(0xff), byte(0xa1, 1, 2), byte(0xa2, 64, 0, 64, 1),
                       byte(0x61, 65), byte(0xc0, 0), byte(0xf9, 0, 0), byte(0xfa, 0, 0, 0, 0),
                       byte(0xfb, 0x7f, 0xf0) .. ("\0"):rep(6),
                       byte(0x81):rep(65) .. byte(0), byte(0x1b) .. byte(255):rep(8),
                       byte(0x5b) .. byte(255):rep(8), byte(0x9a) .. byte(255):rep(4)}) do
    rejects(from_cbor, bad)
end
