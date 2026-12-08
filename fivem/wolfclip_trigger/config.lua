Config = {}

-- Which events save a clip. WolfClip merges bursts (a multi-kill) into one clip.
Config.Triggers = {
    player_kill = true,   -- you killed another player
    npc_kill    = false,  -- you killed an NPC (noisy on most RP servers)
    death       = true,   -- you died
    command     = true,   -- /wclip (see Config.Command)
}

Config.Command = 'wclip'

-- Port of the WolfClip app. Must match "port" in %APPDATA%\WolfClip\config.json.
Config.Port = 47800

-- CEventNetworkEntityDamage argument that is 1 when the hit was fatal.
-- 6 on the builds checked by the community; set Config.Debug = true and look
-- at the F8 console after a kill to confirm it on your server's game build.
Config.FatalArgIndex = 6

-- If kills are missed on your build and you cannot find the right index, set
-- this to true: a kill also counts when the victim is dead after your hit.
Config.DeadStateFallback = false

-- Animals are peds too. Ignore them for npc_kill.
Config.IgnoreAnimals = true

-- Print every damage event's arguments to the F8 console.
Config.Debug = false
