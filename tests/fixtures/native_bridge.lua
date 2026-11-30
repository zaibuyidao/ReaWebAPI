local function write(name, text)
  local f=assert(io.open(root.."/"..name,"w")); f:write(text); f:close()
end
local function start()
  write("version.txt", reaper.GetAppVersion())
  for i=0,2 do
    reaper.InsertTrackAtIndex(i,false)
    local t = reaper.GetTrack(0,i)
    reaper.SetMediaTrackInfo_Value(t,"D_VOL",i==1 and 0.25 or 1)
    reaper.SetTrackSelected(t,false)
  end
  local t=reaper.GetTrack(0,0)
  assert(reaper.TrackFX_AddByName(t,"NativeAcceptance/tone.jsfx",false,-1)>=0,"Cannot load test JSFX")
  local oracle={}
  for _,n in ipairs({0,1,3}) do
    for i=0,2 do reaper.SetTrackSelected(reaper.GetTrack(0,i),i<n) end
    local tracks={}
    local count=reaper.CountSelectedTracks(0)
    for i=0,count-1 do
      local tr=reaper.GetSelectedTrack(0,i)
      local v=reaper.GetMediaTrackInfo_Value(tr,"D_VOL")
      if v>=0.5 then
        local fx={}
        for j=0,reaper.TrackFX_GetCount(tr)-1 do fx[#fx+1]=tostring(reaper.TrackFX_GetEnabled(tr,j)) end
        tracks[#tracks+1]=('{"fx":[%s],"volume":%g}'):format(table.concat(fx,","),v)
      end
    end
    oracle[#oracle+1]=('"%d":{"count_tracks":%d,"tracks":[%s]}'):format(n,count,table.concat(tracks,","))
  end
  write("Ordinary/oracle.json","{"..table.concat(oracle,",").."}")
  local times={}
  for _,n in ipairs({10,100,1000}) do
    local samples={}
    for rep=1,repeats do
      local start=reaper.time_precise()
      for i=1,n/2 do
        reaper.SetMediaTrackInfo_Value(t,"D_VOL",0.75)
        assert(reaper.GetMediaTrackInfo_Value(t,"D_VOL")==0.75)
      end
      samples[#samples+1]=("%.6f"):format((reaper.time_precise()-start)*1000)
    end
    times[#times+1]=('"%d":[%s]'):format(n,table.concat(samples,","))
  end
  write("Ordinary/lua.json","{"..table.concat(times,",").."}")
  reaper.SetMediaTrackInfo_Value(t,"D_VOL",1)
  reaper.AddMediaItemToTrack(t)
  local ordinary=root.."/Ordinary/index.html"
  assert(reaper.ReaWeb_GrantNative(ordinary,4095),reaper.ReaWeb_GetLastError())
  assert(reaper.ReaWeb_GrantNative(root.."/Effects/NativeAcceptance/index.html",7))
  local denied=root.."/Denied/index.html"
  assert(reaper.ReaWeb_GrantNative(denied,0))
  assert(reaper.ReaWeb_Open(denied)>0)
  local hostFiles=root.."/HostFiles/index.html"
  assert(reaper.ReaWeb_GrantNative(hostFiles,1+2+4+64+4096))
  assert(reaper.ReaWeb_Open(hostFiles)>0)
  local showAt=reaper.time_precise()+2
  local reopenAt
  local id=nil
  reaper.OnPlayButton()
  local function tick()
    if showAt and reaper.time_precise()>=showAt then
      reaper.TrackFX_Show(t,0,3)
      showAt=nil
      if reopenAt==nil then reopenAt=reaper.time_precise()+12 end
    end
    if not id then
      local ready=io.open(root.."/Effects/NativeAcceptance/jsfx.json","r")
      local files=io.open(root.."/HostFiles/result.json","r")
      if files then files:close() end
      if ready then ready:close() end
      if not ready and reopenAt and reaper.time_precise()>=reopenAt then
        reaper.TrackFX_Show(t,0,2)
        showAt=reaper.time_precise()+0.5
        reopenAt=false
      end
      if ready and files then
        id=reaper.ReaWeb_Open(ordinary)
        assert(id>0,reaper.ReaWeb_GetLastError())
        local audio,media=reaper.GetUnderrunTime()
        write("Ordinary/audio-before.json",("[%s,%s]"):format(audio,media))
      end
    end
    local switch=io.open(root.."/Ordinary/switch-tab","r")
    if switch then
      switch:close(); os.remove(root.."/Ordinary/switch-tab")
      reaper.Main_OnCommand(40859,0)
      write("Ordinary/switched","1")
    end
    local finished=io.open(root.."/Ordinary/report.json","r")
    if finished then
      finished:close()
      local audio,media=reaper.GetUnderrunTime()
      write("Ordinary/audio-after.json",("[%s,%s]"):format(audio,media))
      return
    end
    local request=io.open(root.."/Ordinary/undo-index","r")
    if request then
      local index=tonumber(request:read("*a"))
      request:close()
      os.remove(root.."/Ordinary/undo-index")
      local ok,value=pcall(reaper.Undo_GetEntryTime,0,index)
      if not ok then value="Lua API unavailable" end
      write("Ordinary/undo-time",tostring(value))
    end
    local signal=io.open(root.."/Ordinary/delete-item","r")
    if signal then
      signal:close(); os.remove(root.."/Ordinary/delete-item")
      assert(reaper.DeleteTrackMediaItem(t,reaper.GetMediaItem(0,0)))
      write("Ordinary/deleted","1")
    end
    reaper.defer(tick)
  end
  reaper.defer(tick)
end
local ok,err=xpcall(start,debug.traceback)
if not ok then write("error.txt",err) end
