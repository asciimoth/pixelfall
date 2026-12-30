local last = menu.info().saved or {}
local sky = require("sky")
menu.default {
    seed = false,
    accent = 0xffba63,
    background = sky,
    mode = last.mode,
    hint = function(mode, s)
        if mode == "story" then return last.result or "Solo mission. Guests stay in the lobby." end
        if s.link == "offline" then
            return s.coop and "Choose Host or Join to play together." or "Multiplayer is disabled.", false
        end
        if mode == "duel" then return "One challenger plays. Others watch." end
        return "Late pilots watch until the next round."
    end,
    modes = {"story", "duel", "teams"},
    labels = {story="Story", duel="1 vs 1", teams="Team arena"},
    option = {label="Charge length", values={3, 5, 7}, value=last.charge},
    start = function(mode, charge)
        menu.save({mode=mode, charge=charge})
        menu.start(mode, {charge=charge})
        local rival
        for slot=1,menu.capacity-1 do
            if menu.supports(slot,mode) then
                if mode == "story" then
                    menu.assign(slot,"waiting")
                elseif mode == "duel" then
                    if rival then menu.assign(slot,"spectator") else rival = slot end
                end
            end
        end
    end,
}
