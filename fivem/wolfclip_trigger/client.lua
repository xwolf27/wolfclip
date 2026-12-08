-- Client Lua cannot make HTTP requests, so events go to the NUI page, which
-- POSTs to the WolfClip app on 127.0.0.1. Nothing here reads or writes game
-- memory; it only uses public natives and game events.

local recentlyKilled = {}   -- victim entity -> game timer, so one kill clips once

local function clip(reason)
    if Config.Debug then print(('[wolfclip] clip: %s'):format(reason)) end
    SendNUIMessage({ type = 'clip', reason = reason, port = Config.Port })
end

local function seenRecently(entity)
    local now = GetGameTimer()
    local t = recentlyKilled[entity]
    if t and now - t < 10000 then return true end
    recentlyKilled[entity] = now
    return false
end

local function isAnimal(ped)
    return GetPedType(ped) == 28
end

AddEventHandler('gameEventTriggered', function(name, args)
    if name ~= 'CEventNetworkEntityDamage' then return end

    if Config.Debug then
        local parts = {}
        for i = 1, #args do parts[#parts + 1] = ('[%d]=%s'):format(i, tostring(args[i])) end
        print('[wolfclip] CEventNetworkEntityDamage ' .. table.concat(parts, ' '))
    end

    local victim, attacker = args[1], args[2]
    local me = PlayerPedId()
    if attacker ~= me or victim == me then return end
    if not DoesEntityExist(victim) or not IsEntityAPed(victim) then return end

    -- The fatal flag is the signal. The optional dead-state check covers a
    -- build where the index moved, at the cost of also firing when you shoot
    -- someone else's kill. seenRecently stops repeat shots from re-firing.
    local fatal = args[Config.FatalArgIndex] == 1
    if not fatal and Config.DeadStateFallback then fatal = IsPedDeadOrDying(victim, true) end
    if not fatal or seenRecently(victim) then return end

    if IsPedAPlayer(victim) then
        if Config.Triggers.player_kill then clip('player_kill') end
    elseif Config.Triggers.npc_kill and not (Config.IgnoreAnimals and isAnimal(victim)) then
        clip('npc_kill')
    end
end)

-- Own death: watch the dead flag change instead of relying on the damage
-- event, so falls, explosions and drowning count too.
CreateThread(function()
    local wasDead = false
    while true do
        local dead = IsEntityDead(PlayerPedId())
        if dead and not wasDead and Config.Triggers.death then clip('death') end
        wasDead = dead
        Wait(250)
    end
end)

-- Housekeeping for the recently-killed table.
CreateThread(function()
    while true do
        Wait(30000)
        local now = GetGameTimer()
        for e, t in pairs(recentlyKilled) do
            if now - t > 10000 then recentlyKilled[e] = nil end
        end
    end
end)

if Config.Triggers.command then
    RegisterCommand(Config.Command, function(_, cmdArgs)
        clip(cmdArgs[1] or 'command')
    end, false)
end

if Config.KeyMapping then
    RegisterCommand('wolfclip_save', function() clip('hotkey') end, false)
    RegisterKeyMapping('wolfclip_save', 'WolfClip: save clip', 'keyboard', Config.KeyMappingDefault or '')
end

-- Other resources can ask for a clip:
--   exports.wolfclip_trigger:clip('heist')                (client side)
--   TriggerClientEvent('wolfclip:clip', playerId, 'heist') (server side)
exports('clip', function(reason) clip(reason or 'export') end)
RegisterNetEvent('wolfclip:clip', function(reason) clip(reason or 'server') end)
