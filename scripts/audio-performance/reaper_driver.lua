-- reaper_driver.lua -- started by measure_reaper.py on the REAPER command line; talks through files next to this script.
-- job.txt:    I_PERFFLAGS of the track: 0 = anticipative FX processing on, 2 = off, as for live playing
-- cmd.txt:    play | quit          status.txt: state, transport, position, details
local dir = select(2, reaper.get_action_context()):match("^(.*[/\\])")
local function read(n) local f = io.open(dir .. n); if not f then return end; local s = f:read("a"); f:close(); return s end
local function status(s) local f = io.open(dir .. "status.txt", "w"); f:write(s .. "\n"); f:close() end
local flags = tonumber(read("job.txt"))
local tr = reaper.GetTrack(0, 0)
local fx = reaper.TrackFX_AddByName(tr, "VST3i:Pianoteq 9", false, -1)
if fx < 0 then status("error no plugin") return end
reaper.TrackFX_Show(tr, fx, 2); reaper.TrackFX_Show(tr, fx, 0)
reaper.SetMediaTrackInfo_Value(tr, "I_PERFFLAGS", flags)
local state, last, peak = "ready", 0, 0
local function info()
  local _, name = reaper.TrackFX_GetFXName(tr, fx, ""); 
  local _, bs = reaper.GetAudioDeviceInfo("BSIZE", ""); local _, sr = reaper.GetAudioDeviceInfo("SRATE", ""); local _, mode = reaper.GetAudioDeviceInfo("MODE", ""); local _, id = reaper.GetAudioDeviceInfo("IDENT_OUT", "")
  return string.format("fx=%s|flags=%d|dev=%s %s %s/%s|ver=%s", name, reaper.GetMediaTrackInfo_Value(tr, "I_PERFFLAGS"), mode, id, bs, sr, reaper.GetAppVersion())
end
local function loop()
  local c = read("cmd.txt")
  if c then
    os.remove(dir .. "cmd.txt")
    if c:match("play") then reaper.SetEditCurPos(0, false, false); reaper.OnPlayButton(); state = "playing" end
    if c:match("quit") then reaper.OnStopButton(); reaper.Main_SaveProjectEx(0, dir .. "out.rpp", 0); reaper.Main_OnCommand(40004, 0) return end
  end
  local now = reaper.time_precise(); peak = math.max(peak, reaper.Track_GetPeakInfo(tr, 0))
  if now - last > 0.5 then
    last = now
    status(string.format("%s|play=%d|pos=%.2f|peak=%.4f|%s", state, reaper.GetPlayState(), reaper.GetPlayPosition(), peak, info()))
  end
  reaper.defer(loop)
end
loop()
