-- Encombat Lua entry point
print("Encombat Lua 5.4 ready // 2082 protocols loaded")
hook("on_map_load", function(name) end)
register_command("lua_version", function() return "Lua 5.4.7 / Encombat bridge v1" end, "lua_version")
