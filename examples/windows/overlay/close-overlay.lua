-- @noindex
local directory = debug.getinfo(1, 'S').source:sub(2):match('^(.*[/\\])')
local id = tonumber(reaper.GetExtState('ReaWebAPI.OverlayDemo', directory))
if id and reaper.APIExists('ReaWeb_Close') then reaper.ReaWeb_Close(id) end
