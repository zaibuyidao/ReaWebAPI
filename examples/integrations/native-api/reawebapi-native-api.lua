-- @description ReaWebAPI - Selected track FX
local entry = debug.getinfo(1, "S").source:sub(2):match("^(.*[/\\])") .. "index.html"
assert(reaper.ReaWeb_Open(entry, "native-api") > 0, reaper.ReaWeb_GetLastError())
