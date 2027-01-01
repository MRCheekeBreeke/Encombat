-- Night ambience script (embedded in an .elvl layer): insects around the listener and a
-- rare distant aircraft pass.  The map's own bed (amb_wind) stays the steady layer; this
-- adds sparse point sources so the night has direction and depth (and the HRTF mixer has
-- something to place behind / above the listener).

local nextChirp = 1.5
local nextPlane = 9.0
local rng = 12345
local function rnd()                        -- tiny deterministic LCG: no math.random state
    rng = (rng * 1103515245 + 12345) % 2147483648
    return rng / 2147483648.0
end

local px, py, pz = 0, 0, 0                  -- plane position
local vx, vy, vz = 0, 0, 0                  -- plane velocity
local planeVoice = 0
local planeT = 0

hook("on_level_start", function()
    nextChirp = 1.2 + rnd() * 1.5
    nextPlane = 6.0 + rnd() * 8.0
    planeVoice = 0
    script_log("night ambience script armed (crickets + distant aircraft)")
end)

hook("on_level_tick", function(dt)
    local ex, ey, ez = listener()
    -- Insects: a chirp every ~1.5-4 s, on a ring 14-22 m around the listener, near the ground.
    nextChirp = nextChirp - dt
    if nextChirp <= 0 then
        nextChirp = 1.4 + rnd() * 2.6
        local ang = rnd() * 6.28318530718
        local r = 14.0 + rnd() * 8.0
        play_at("snd/amb_crickets.ews", 0.32 + rnd() * 0.22, 0.9 + rnd() * 0.25,
                ex + fcos(ang) * r, ey - 0.9 + rnd() * 0.8, ez + fsin(ang) * r, false)
    end
    -- A distant plane: one 10 s pass every ~30-60 s, crossing 130-200 m out, 55-85 m up.
    nextPlane = nextPlane - dt
    if planeVoice == 0 and nextPlane <= 0 then
        local ang = rnd() * 6.28318530718
        local r = 130.0 + rnd() * 70.0
        local h = 55.0 + rnd() * 30.0
        px, py, pz = ex + fcos(ang) * r, ey + h, ez + fsin(ang) * r
        local speed = 95.0
        -- Travel along the tangent: the pass goes across the sky, not at the listener.
        vx, vy, vz = -fsin(ang) * speed, 0.0, fcos(ang) * speed
        planeVoice = play_at_vel("snd/amb_plane.ews", 0.55, 1.0, px, py, pz, vx, vy, vz, false)
        planeT = 0.0
        nextPlane = 26.0 + rnd() * 30.0
    end
    if planeVoice ~= 0 then
        planeT = planeT + dt
        px = px + vx * dt
        pz = pz + vz * dt
        update_voice(planeVoice, px, py, pz, vx, vy, vz)
        if planeT >= 10.0 then
            stop_voice(planeVoice)
            planeVoice = 0
        end
    end
end)

hook("on_level_end", function()
    if planeVoice ~= 0 then stop_voice(planeVoice) end
    planeVoice = 0
end)
