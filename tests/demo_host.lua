-- Run the unmodified Demo launcher. The Python host owns the plugin, project
-- and UI thread. Send primitive ReaScript arguments and results over stdio.
local function encode(value)
  if type(value) ~= 'string' then return tostring(value) end
  return 's' .. value:gsub('[%%\t\r\n]', function(c) return ('%%%02X'):format(c:byte()) end)
end

local function decode(value)
  if value:sub(1, 1) == 's' then
    return (value:sub(2):gsub('%%(%x%x)', function(hex) return string.char(tonumber(hex, 16)) end))
  end
  if value == 'true' or value == 'false' then return value == 'true' end
  if value ~= 'nil' then return assert(tonumber(value)) end
end

local function call(name, ...)
  local args = table.pack(...)
  for i = 1, args.n do args[i] = encode(args[i]) end
  print(name, table.concat(args, '\t'))
  io.flush()
  local results, n = {}, 0
  for token in (assert(io.read()) .. '\t'):gmatch('(.-)\t') do
    n = n + 1
    results[n] = decode(token)
  end
  return table.unpack(results, 1, n)
end

local deferred, cleanup, ext = nil, nil, {}
reaper = setmetatable({
  defer = function(fn) deferred = fn end,
  atexit = function(fn) cleanup = fn end,
  MB = function(message) error(message) end,
  GetExtState = function(section, key) return ext[section .. key] or '' end,
  SetExtState = function(section, key, value) ext[section .. key] = value end,
  DeleteExtState = function(section, key) ext[section .. key] = nil end,
}, {__index = function(t, name)
  t[name] = function(...) return call(name, ...) end
  return t[name]
end})

-- Use a relative filename for the Windows CRT and preserve the UTF-8 source
-- path for debug.getinfo(), which the launcher uses as its instance key.
local file = assert(io.open('ReaWebAPI_Demo.lua', 'rb'))
local launch = assert(load(file:read('*a'), '@' .. assert(io.read()), 't'))
file:close()
launch()
while deferred do
  call('tick')
  local fn = deferred
  deferred = nil
  fn()
end
assert(cleanup)()
assert(next(ext) == nil, 'Demo leaked its backend ownership')
