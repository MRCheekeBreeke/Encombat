-- Daytime ambience script (embedded in the base map file): sparse bird calls in the
-- distance and the occasional high aircraft.  The steady bed is the engine ambience
-- (amb_wind); these are point sources, so they give the HRTF mixer real directions to
-- place — something above and behind the listener now and then.

local nextChirp = 2.0
local nextPlane = 14.0
local rng = 777
local function rnd()
    rng = (rng * 1103515245 + 12345) % 2147483648
    return rng / 2147483648.0
end

local px, py, pz = 0, 0, 0
local vx, vy, vz = 0, 0, 0
local planeVoice = 0
local planeT = 0

hook("on_level_start", function()
    nextChirp = 1.5 + rnd() * 2.0
    nextPlane = 10.0 + rnd() * 10.0
    planeVoice = 0
    script_log("day ambience script armed (birds + aircraft)")
end)

hook("on_level_tick", function(dt)
    local ex, ey, ez = listener()
    nextChirp = nextChirp - dt
    if nextChirp <= 0 then
        nextChirp = 2.2 + rnd() * 4.5
        local ang = rnd() * 6.28318530718
        local r = 16.0 + rnd() * 14.0
        -- bird calls sit up in the trees: 2-5 m above the listener's eye
        play_at("snd/amb_crickets.ews", 0.22 + rnd() * 0.16, 1.15 + rnd() * 0.3,
                ex + fcos(ang) * r, ey + 2.0 + rnd() * 3.0, ez + fsin(ang) * r, false)
    end
    nextPlane = nextPlane - dt
    if planeVoice == 0 and nextPlane <= 0 then
        local ang = rnd() * 6.28318530718
        local r = 160.0 + rnd() * 90.0
        px, py, pz = ex + fcos(ang) * r, ey + 70.0 + rnd() * 40.0, ez + fsin(ang) * r
        local speed = 110.0
        vx, vy, vz = -fsin(ang) * speed, 0.0, fcos(ang) * speed
        planeVoice = play_at_vel("snd/amb_plane.ews", 0.45, 1.0, px, py, pz, vx, vy, vz, false)
        planeT = 0.0
        nextPlane = 35.0 + rnd() * 40.0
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
