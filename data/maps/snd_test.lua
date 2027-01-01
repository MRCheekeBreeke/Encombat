-- snd_test.elvl -- scripted 3D sound test (embedded in the level file, not in the engine).
--
-- Listener: at the spawn point, eye at y=7.0, facing -Z (yaw 0).  The room is a closed
-- 24 x 24 x 14 m box with nothing else in it, so the whole timeline is audio only.
--
-- Timeline (seconds):
--   0.6 .. ~9   18 spoken directions, one every ~1.5 s.  Every source sits on the same
--               4.5 m sphere around the listener's eye (inside the mixer's 6 m minDist, so
--               all 18 are equally loud and only the direction changes) at the exact
--               direction the phrase names.
--   orbit       a looping tone circling the head (10 s): full-width pan sweep, ITD flip,
--               head shadow alternating ears and a Doppler swing as it closes and recedes.
--   closing     "Тест завершён" straight ahead, then the level leaves for the menu.
--
-- The engine knows nothing about this map: this chunk is stored inside snd_test.elvl and
-- drives the mixer through the level API (play_at / play_at_vel / update_voice / ...).

local R = 4.5           -- radius of the cue sphere, m
local GRACE = 0.45      -- silence between two direction phrases, s
local START_AT = 0.6    -- wait before the first phrase, s
local ORBIT_DUR = 10.0  -- length of the orbit phase, s
local ORBIT_A, ORBIT_B, ORBIT_H, ORBIT_PERIOD = 4.5, 1.6, 1.2, 1.3

-- Listener-space directions: +x right, +y up, +z forward.  The spawn faces -Z (world), so
-- world = eye + right*x + up*y + fwd*z, with right=+X and fwd=-Z at yaw 0.
local cues = {
    { label = "Спереди",          snd = "snd/sndtest_00_front.ews",       d = {  0,  0,  1 } },
    { label = "Справа-спереди",   snd = "snd/sndtest_01_front_right.ews", d = {  1,  0,  1 } },
    { label = "Справа",           snd = "snd/sndtest_02_right.ews",       d = {  1,  0,  0 } },
    { label = "Справа-сверху",    snd = "snd/sndtest_03_right_up.ews",    d = {  1,  1,  0 } },
    { label = "Справа-снизу",     snd = "snd/sndtest_04_right_down.ews",  d = {  1, -1,  0 } },
    { label = "Справа-сзади",     snd = "snd/sndtest_05_right_back.ews",  d = {  1,  0, -1 } },
    { label = "Сзади",            snd = "snd/sndtest_06_back.ews",        d = {  0,  0, -1 } },
    { label = "Слева-сзади",      snd = "snd/sndtest_07_left_back.ews",   d = { -1,  0, -1 } },
    { label = "Слева",            snd = "snd/sndtest_08_left.ews",        d = { -1,  0,  0 } },
    { label = "Слева-сверху",     snd = "snd/sndtest_09_left_up.ews",     d = { -1,  1,  0 } },
    { label = "Слева-снизу",      snd = "snd/sndtest_10_left_down.ews",   d = { -1, -1,  0 } },
    { label = "Слева-спереди",    snd = "snd/sndtest_11_left_front.ews",  d = { -1,  0,  1 } },
    { label = "Спереди-сверху",   snd = "snd/sndtest_12_front_up.ews",    d = {  0,  1,  1 } },
    { label = "Спереди-снизу",    snd = "snd/sndtest_13_front_down.ews",  d = {  0, -1,  1 } },
    { label = "Сзади-сверху",     snd = "snd/sndtest_14_back_up.ews",     d = {  0,  1, -1 } },
    { label = "Сзади-снизу",      snd = "snd/sndtest_15_back_down.ews",   d = {  0, -1, -1 } },
    { label = "Сверху",           snd = "snd/sndtest_16_up.ews",          d = {  0,  1,  0 } },
    { label = "Снизу",            snd = "snd/sndtest_17_down.ews",        d = {  0, -1,  0 } },
}
local DONE = { label = "Тест завершён", snd = "snd/sndtest_18_done.ews", d = { 0, 0, 1 } }

local t = 0.0
local phase = 0            -- 0 directions, 1 orbit, 2 closing, 3 finished
local slot = -1            -- index of the last cue started
local cueAt = {}           -- start time of each direction
local orbitAt, closingAt, endAt = 0, 0, 0
local orbitVoice = 0
local lastVoice = 0        -- handle of the last play_at_vel voice (orbit / closing demo)
local dspMode = 0          -- 0 dry, 1 radio on the closing line, 2 robot on the orbit tone
local eye = { 0, 0, 0 }
local src = { 0, 0, 0 }      -- world position of the active source
local vel = { 0, 0, 0 }      -- its velocity (Doppler)

-- State snapshot for the console and the tests: snd_state() returns
-- phase, slot, time, src.x, src.y, src.z, vel.x, vel.y, vel.z, orbitVoice,
-- orbitAt, closingAt, endAt  (all numbers).
function snd_state()
    return phase, slot, t, src[1], src[2], src[3], vel[1], vel[2], vel[3],
           orbitVoice, orbitAt, closingAt, endAt
end

-- DSP snapshot (separate from snd_state so the timeline layout stays 13 numbers):
-- lastVoice = handle of the last tracked voice, dspMode = 0 dry / 1 radio on the closing
-- line / 2 robot chain on the orbit tone.
function snd_dsp_state()
    return lastVoice, dspMode
end

-- unit direction -> offset on the R sphere (listener space)
local function onSphere(d)
    local n = fsqrt(d[1]*d[1] + d[2]*d[2] + d[3]*d[3])
    return { d[1] / n * R, d[2] / n * R, d[3] / n * R }
end

-- listener-space offset -> world position (right = +X, up = +Y, forward = -Z at yaw 0)
local function toWorld(off)
    return eye[1] + off[1], eye[2] + off[2], eye[3] - off[3]
end

hook("on_level_start", function(name)
    eye[1], eye[2], eye[3] = 0.0, 7.0, 0.0
    -- The spawn of this map is the listening point: put the player's feet under the eye and
    -- pin the listener there.  The camera sits at feet + eyeBlend (1.68 m by default), so
    -- the feet go 1.68 m below the spawn eye.
    set_player_pos(0.0, 7.0 - 1.68, 0.0)
    freeze_player(true)
    set_hud_visible(false)
    set_viewmodel_visible(false)
    set_ambience("")
    set_caption("")
    set_caption_sub("")
    t = 0.0
    phase = 0
    slot = -1
    cueAt = {}
    orbitVoice = 0
    orbitAt = START_AT
    for i = 1, #cues do
        cueAt[i] = orbitAt
        local dur = sound_duration(cues[i].snd)
        if dur <= 0 then dur = 1.0 end
        orbitAt = orbitAt + dur + GRACE
    end
    closingAt = orbitAt + ORBIT_DUR
    local doneDur = sound_duration(DONE.snd)
    if doneDur <= 0 then doneDur = 1.2 end
    endAt = closingAt + doneDur + 1.2
    script_log("sound test ready: " .. #cues .. " directions, orbit at " .. orbitAt .. "s, end at " .. endAt .. "s")
end)

hook("on_level_tick", function(dt)
    t = t + dt
    -- Keep the listener on the spawn eye whatever physics or console commands did.
    set_player_pos(eye[1], eye[2] - 1.68, eye[3])
    -- ---- phase 0: the spoken directions ----
    if phase == 0 then
        local due = -1
        for i = 1, #cues do
            if t >= cueAt[i] then due = i end
        end
        if due >= 0 and due ~= slot + 1 then
            local c = cues[due]
            local x, y, z = toWorld(onSphere(c.d))
            play_at(c.snd, 1.25, 1.0, x, y, z, false)
            slot = due - 1
            src[1], src[2], src[3] = x, y, z
            vel[1], vel[2], vel[3] = 0.0, 0.0, 0.0
            set_caption(c.label)
            set_caption_sub("")
        end
        if t >= orbitAt then
            phase = 1
            set_caption("ОРБИТА (Доплер)")
            set_caption_sub("")
        end
    end
    -- ---- phase 1: orbiting loop source ----
    if phase == 1 then
        local A, B, H, P = ORBIT_A, ORBIT_B, ORBIT_H, ORBIT_PERIOD
        local w = 2.0 * 3.14159265358979 / P
        local tt = t - orbitAt
        if tt > ORBIT_DUR then tt = ORBIT_DUR end
        local ang = tt * w
        local x, y, z = toWorld({ A * fsin(ang), H * fsin(ang * 2.0), B * fcos(ang) })
        local wx, wy, wz = toWorld({ A * w * fcos(ang), H * 2.0 * w * fcos(ang * 2.0), -B * w * fsin(ang) })
        src[1], src[2], src[3] = x, y, z
        vel[1], vel[2], vel[3] = wx, wy, wz
        if orbitVoice == 0 and slot ~= 18 then
            slot = 18
            orbitVoice = play_at_vel("snd/sndtest_orbit.ews", 1.0, 1.0, x, y, z, wx, wy, wz, true)
            lastVoice = orbitVoice
            -- Runtime DSP on a live voice: the orbiting tone gets a robot chain built
            -- here, in the map script (the engine knows nothing about it).  The chain is
            -- mono and runs before the HRTF stage, so the orbit is still spatial.
            if orbitVoice ~= 0 then
                local ok = dsp_set("voice:" .. orbitVoice,
                    "ringmod freq=52 depth=0.8 mix=0.6 | biquad kind=hp freq=120 q=0.7 | pitchshift semitones=-5 window=30")
                if ok then dspMode = 2 end
                script_log("sound test: orbit DSP " .. (ok and "on" or "off") .. " (" .. dsp_describe("voice:" .. orbitVoice) .. ")")
            end
        end
        if orbitVoice ~= 0 then update_voice(orbitVoice, x, y, z, wx, wy, wz) end
        if t >= closingAt then
            if orbitVoice ~= 0 then stop_voice(orbitVoice) end
            orbitVoice = 0
            phase = 2
        end
    end
    -- ---- phase 2: closing line, then leave the level ----
    if phase == 2 then
        if slot ~= 19 then
            slot = 19
            set_caption(DONE.label)
            set_caption_sub("")
            local x, y, z = toWorld({ 0.0, 0.0, 3.6 })
            src[1], src[2], src[3] = x, y, z
            vel[1], vel[2], vel[3] = 0.0, 0.0, 0.0
            -- The closing line is played as a tracked voice so the script can put a radio
            -- chain on exactly that voice: same file, dry in the cue phase, broadcast-quality
            -- here.  play_at_vel with zero velocity is the same 3D path as play_at.
            lastVoice = play_at_vel(DONE.snd, 1.25, 1.0, x, y, z, 0.0, 0.0, 0.0, false)
            if lastVoice ~= 0 and dsp_set("voice:" .. lastVoice, "radio") then dspMode = 1 end
            script_log("sound test: closing line DSP " .. dsp_describe("voice:" .. lastVoice))
        end
        if t >= endAt then
            phase = 3
            script_log("sound test complete, leaving the level")
            leave_level()
        end
    end
end)

hook("on_level_end", function()
    if orbitVoice ~= 0 then stop_voice(orbitVoice) end
    orbitVoice = 0
    lastVoice = 0
    dspMode = 0
    -- Level effects must not leak into the next map: "level" drops exactly what a map may
    -- set (sound:* rules + per-voice chains) and leaves the session's master/global chains.
    dsp_clear("level")
    set_caption("")
    set_caption_sub("")
end)
