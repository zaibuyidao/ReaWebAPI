-- @noindex
-- @description ReaWebAPI: Video Preview
local source = debug.getinfo(1, 'S').source
if not reaper.APIExists('ReaWeb_OpenEx') then
  reaper.MB('Install ReaWebAPI v0.3.10.19 or later and restart REAPER.', 'Video Preview', 0)
  return
end
local key = source:gsub('\\', '\\\\'):gsub('"', '\\"')
local options = '{"instanceKey":"' .. key .. '","dawKeyboard":true,"videoHighRefreshRate":true}'
local id = reaper.ReaWeb_OpenEx(source:sub(2):match('^(.*[/\\])') .. 'index.html', options)
if id == 0 then reaper.MB(reaper.ReaWeb_GetLastError(), 'Video Preview', 0) end
