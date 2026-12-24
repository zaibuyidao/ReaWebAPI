local source = debug.getinfo(1, 'S').source
local root = source:sub(2):match('^(.*[/\\])')
local key = source:gsub('\\', '\\\\'):gsub('"', '\\"')
local options = '{"instanceKey":"' .. key .. '","crossOriginIsolation":"required"}'
local window = reaper.ReaWeb_OpenEx(root .. 'index.html', options)
if window == 0 then reaper.MB(reaper.ReaWeb_GetLastError(), 'ReaWebAPI', 0) end
