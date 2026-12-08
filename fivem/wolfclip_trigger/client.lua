-- Client Lua cannot make HTTP calls, so we hand events to the NUI page,
-- which POSTs to the WolfClip app on 127.0.0.1.

local function clip(reason)
    SendNUIMessage({ type = 'clip', reason = reason })
end

AddEventHandler('gameEventTriggered', function(name, args)
    if name ~= 'CEventNetworkEntityDamage' then return end
    local victim, attacker = args[1], args[2]
    local fatal = args[6] == 1          -- index used by most kill-feed scripts; verify on your build
    if not fatal then return end

    local me = PlayerPedId()
    if attacker == me and victim ~= me and IsEntityAPed(victim) then
        clip(IsPedAPlayer(victim) and 'player_kill' or 'npc_kill')
    elseif victim == me then
        clip('death')
    end
end)

-- Manual command for testing: /wclip
RegisterCommand('wclip', function() clip('command') end, false)
