-- CompleteRDF: talks to the mod-complete-rdf server module over addon whispers to yourself.
-- Server -> client messages are "CMD:payload"; fields are ',' separated and list entries ';' separated.

CompleteRDF = {
    PREFIX = "CRDF",
    dungeons = {},          -- ordered list of { id, min, max, target, exp, heroic, lock, blocker, name }
    dungeonById = {},
    tiers = {               -- difficulty tiers synced from server config
        { id = 0, name = "Standard", hp = 1.0, dmg = 1.0 },
        { id = 1, name = "Veteran",  hp = 1.35, dmg = 1.2 },
        { id = 2, name = "Heroic+",  hp = 1.75, dmg = 1.45 },
        { id = 3, name = "Mythic",   hp = 2.35, dmg = 1.75 },
    },
    progressionActive = false,
    scalingActive = true,
    party = {},             -- { guid, class, level, kind, allowed, chosen, assigned, name }
    alts = {},              -- local player's offline characters: { guid, class, level, tab, roles, name }
    fills = {},             -- { altGuid, ownerGuid, role, class, level, tab, ownerName, altName }
    fillByAltGuid = {},
    need = { tanks = 0, healers = 0, dps = 0, offline = 0, allowMemberAlts = true, isLeader = true, error = "" },
    state = {
        phase = 0, dungeonId = 0, filled = 0, toFill = 0, random = false, heroic = false,
        hasWing = false, outside = false, tier = 0, readyAccepted = 0, readyTotal = 1,
        selfAccepted = false, isLeader = true, humanCount = 1, name = "",
    },
    listeners = {},
}

local S = CompleteRDF

S.PHASE_IDLE      = 0
S.PHASE_FILLING   = 1
S.PHASE_READY     = 2
S.PHASE_ENTERING  = 3
S.PHASE_INRUN     = 4
S.PHASE_COMPLETE  = 5
S.PHASE_RETURNING = 6

S.ROLE_AUTO = 0
S.ROLE_TANK = 1
S.ROLE_HEAL = 2
S.ROLE_DPS  = 4

S.KIND_SELF   = 0
S.KIND_ALT    = 1
S.KIND_POOL   = 2
S.KIND_PLAYER = 3

S.CLASS_TOKENS = {
    [1] = "WARRIOR", [2] = "PALADIN", [3] = "HUNTER", [4] = "ROGUE", [5] = "PRIEST",
    [6] = "DEATHKNIGHT", [7] = "SHAMAN", [8] = "MAGE", [9] = "WARLOCK", [11] = "DRUID",
}

local function ResolveLocaleCode(setting)
    if setting == "ruRU" or setting == "enUS" then
        return setting
    end
    local client = GetLocale and GetLocale() or "enUS"
    if client == "ruRU" then
        return "ruRU"
    end
    return "enUS"
end

function S:ApplyLocale()
    local setting = CompleteRDFDB and CompleteRDFDB.locale or "auto"
    local code = ResolveLocaleCode(setting)
    local loc = CompleteRDF_Locales and (CompleteRDF_Locales[code] or CompleteRDF_Locales.enUS) or {}
    self.localeCode = code
    self.L = loc
    self.EXPANSIONS = loc.EXPANSIONS or {}
    self.SPEC_NAMES = loc.SPEC_NAMES or {}
    self.LOCK_TEXT = loc.LOCK_TEXT or {}
    self:Fire("LOCALE", code)
end

function S:SetLocale(setting)
    if not CompleteRDFDB then
        return
    end
    if setting == "ru" or setting == "ruru" then
        setting = "ruRU"
    elseif setting == "en" or setting == "enus" then
        setting = "enUS"
    elseif setting ~= "ruRU" and setting ~= "enUS" then
        setting = "auto"
    end
    CompleteRDFDB.locale = setting
    self:ApplyLocale()
    if setting == "auto" then
        self:Print(string.format(self.L.LANG_SET_AUTO or "Language: Auto (%s).", self.localeCode))
    else
        self:Print(string.format(self.L.LANG_SET_EXPLICIT or "Language: %s.", self.localeCode))
    end
end

function S:ToggleLocale()
    local nextCode = self.localeCode == "ruRU" and "enUS" or "ruRU"
    self:SetLocale(nextCode)
end

function S:TierDisplayName(tierName)
    local names = self.L and self.L.TIER_NAMES
    return (names and names[tierName]) or tierName
end

S:ApplyLocale()

local DEFAULTS = {
    locale = "auto",
    expansions = { [0] = true, [1] = true, [2] = true },
    heroic = false,
    random = false,
    showLocked = false,
    selected = {},
    collapsed = {},
    minimapAngle = 200,
    hideMinimap = false,
}

-- ---------------------------------------------------------------------------------------------------------------
-- Helpers

function S.Split(text, sep, limit)
    local out = {}
    if not text or text == "" then
        return out
    end
    local start = 1
    while true do
        if limit and #out == limit - 1 then
            out[#out + 1] = text:sub(start)
            break
        end
        local pos = text:find(sep, start, true)
        if not pos then
            out[#out + 1] = text:sub(start)
            break
        end
        out[#out + 1] = text:sub(start, pos - 1)
        start = pos + 1
    end
    return out
end

function S:On(event, callback)
    self.listeners[event] = self.listeners[event] or {}
    table.insert(self.listeners[event], callback)
end

function S:Fire(event, ...)
    for _, callback in ipairs(self.listeners[event] or {}) do
        callback(...)
    end
end

function S:Print(text)
    local prefix = (self.L and self.L.CHAT_PREFIX) or "|cff66ccff[Dungeon Finder]|r "
    DEFAULT_CHAT_FRAME:AddMessage(prefix .. text)
end

function S:Send(command, payload)
    local message = command .. ":" .. (payload or "")
    SendAddonMessage(self.PREFIX, message, "WHISPER", UnitName("player"))
end

function S:SendSelection(ids)
    self:Send("QSELB")
    local chunk = {}
    local length = 0
    for _, id in ipairs(ids) do
        local text = tostring(id)
        if length + #text + 1 > 200 then
            self:Send("QSEL", table.concat(chunk, ";"))
            chunk, length = {}, 0
        end
        chunk[#chunk + 1] = text
        length = length + #text + 1
    end
    if #chunk > 0 then
        self:Send("QSEL", table.concat(chunk, ";"))
    end
end

-- ---------------------------------------------------------------------------------------------------------------
-- Requests

function S:RequestAll()
    self:Send("HELLO")
end

function S:SetRole(guid, role)
    self:Send("ROLE", tostring(guid) .. "," .. tostring(role))
end

function S:SetFill(role, oldGuid, newGuid)
    self:Send("FILL", tostring(role) .. "," .. tostring(oldGuid or 0) .. "," .. tostring(newGuid or 0))
end

function S:SetTier(tier)
    self:Send("TIER", tostring(tier or 0))
end

function S:FindAlt(guid)
    for _, alt in ipairs(self.alts) do
        if alt.guid == guid then
            return alt
        end
    end
    return nil
end

function S:GetTierInfo(tierId)
    for _, tier in ipairs(self.tiers) do
        if tier.id == tierId then
            return tier
        end
    end
    return self.tiers[1] or { id = 0, name = "Standard", hp = 1.0, dmg = 1.0 }
end

function S:ExpansionMask()
    local mask = 0
    for exp = 0, 2 do
        if CompleteRDFDB.expansions[exp] then
            mask = mask + 2 ^ exp
        end
    end
    return mask
end

function S:SelectedIds()
    local ids = {}
    for _, dungeon in ipairs(self.dungeons) do
        if CompleteRDFDB.selected[dungeon.id] and self:IsVisible(dungeon) and dungeon.lock == 0 then
            ids[#ids + 1] = dungeon.id
        end
    end
    return ids
end

function S:Queue()
    local random = CompleteRDFDB.random
    if not random then
        local ids = self:SelectedIds()
        if #ids == 0 then
            self:Print((self.L and self.L.ERR_NO_DUNGEON_SELECTED) or "Tick at least one dungeon, or switch to Random.")
            return
        end
        self:SendSelection(ids)
    end
    local heroic = CompleteRDFDB.heroic and "1" or "0"
    local tier = tostring(self.state.tier or 0)
    self:Send("QUEUE", (random and "1" or "0") .. "," .. heroic .. "," .. self:ExpansionMask() .. "," .. tier)
end

function S:Accept()
    self:Send("ACCEPT")
end

function S:Leave()
    self:Send("LEAVE")
end

function S:StartDungeonClear()
    self:Send("DCON")
end

function S:IsVisible(dungeon)
    if not CompleteRDFDB.expansions[dungeon.exp] then
        return false
    end
    if dungeon.heroic ~= CompleteRDFDB.heroic then
        return false
    end
    return dungeon.lock == 0 or CompleteRDFDB.showLocked
end

-- ---------------------------------------------------------------------------------------------------------------
-- Incoming

local pendingDungeons
local pendingParty
local pendingAlts
local pendingFills

local handlers = {}

handlers.TIERS = function(payload)
    local list = {}
    for _, entry in ipairs(S.Split(payload, ";")) do
        local f = S.Split(entry, ",", 4)
        if #f == 4 then
            table.insert(list, {
                id = tonumber(f[1]) or 0,
                name = f[2],
                hp = tonumber(f[3]) or 1.0,
                dmg = tonumber(f[4]) or 1.0,
            })
        end
    end
    if #list > 0 then
        S.tiers = list
        S:Fire("TIERS")
    end
end

handlers.DUNGB = function(payload)
    local fields = S.Split(payload, ",")
    S.progressionActive = fields[2] == "1"
    S.scalingActive = fields[3] ~= "0"
    pendingDungeons = {}
end

handlers.DUNG = function(payload)
    pendingDungeons = pendingDungeons or {}
    for _, entry in ipairs(S.Split(payload, ";")) do
        local f = S.Split(entry, ",", 9)
        if #f == 9 then
            table.insert(pendingDungeons, {
                id = tonumber(f[1]), min = tonumber(f[2]), max = tonumber(f[3]), target = tonumber(f[4]),
                exp = tonumber(f[5]), heroic = f[6] == "1", lock = tonumber(f[7]), blocker = f[8], name = f[9],
            })
        end
    end
end

handlers.DUNGE = function()
    S.dungeons = pendingDungeons or {}
    S.dungeonById = {}
    for _, dungeon in ipairs(S.dungeons) do
        S.dungeonById[dungeon.id] = dungeon
    end
    pendingDungeons = nil
    S:Fire("LIST")
end

handlers.PARTYB = function()
    pendingParty = {}
    pendingAlts = {}
    pendingFills = {}
end

handlers.ALT = function(payload)
    pendingAlts = pendingAlts or {}
    for _, entry in ipairs(S.Split(payload, ";")) do
        local f = S.Split(entry, ",", 6)
        if #f == 6 then
            table.insert(pendingAlts, {
                guid = tonumber(f[1]), class = tonumber(f[2]), level = tonumber(f[3]), tab = tonumber(f[4]),
                roles = tonumber(f[5]), name = f[6],
            })
        end
    end
end

handlers.FILLS = function(payload)
    pendingFills = pendingFills or {}
    for _, entry in ipairs(S.Split(payload, ";")) do
        local f = S.Split(entry, ",", 8)
        if #f == 8 then
            table.insert(pendingFills, {
                altGuid = tonumber(f[1]), ownerGuid = tonumber(f[2]), role = tonumber(f[3]),
                class = tonumber(f[4]), level = tonumber(f[5]), tab = tonumber(f[6]),
                ownerName = f[7], altName = f[8],
            })
        end
    end
end

handlers.PARTY = function(payload)
    pendingParty = pendingParty or {}
    for _, entry in ipairs(S.Split(payload, ";")) do
        local f = S.Split(entry, ",", 8)
        if #f == 8 then
            table.insert(pendingParty, {
                guid = tonumber(f[1]), class = tonumber(f[2]), level = tonumber(f[3]), kind = tonumber(f[4]),
                allowed = tonumber(f[5]), chosen = tonumber(f[6]), assigned = tonumber(f[7]), name = f[8],
            })
        end
    end
end

handlers.PARTYE = function(payload)
    local f = S.Split(payload, ",", 7)
    S.party = pendingParty or {}
    S.alts = pendingAlts or {}
    S.fills = pendingFills or {}
    S.fillByAltGuid = {}
    for _, fill in ipairs(S.fills) do
        S.fillByAltGuid[fill.altGuid] = fill
    end
    pendingParty, pendingAlts, pendingFills = nil, nil, nil
    S.need = {
        tanks = tonumber(f[1]) or 0,
        healers = tonumber(f[2]) or 0,
        dps = tonumber(f[3]) or 0,
        offline = tonumber(f[4]) or 0,
        allowMemberAlts = f[5] ~= "0",
        isLeader = f[6] ~= "0",
        error = f[7] or "",
    }
    S:Fire("PARTY")
end

handlers.STATE = function(payload)
    local f = S.Split(payload, ",", 15)
    local previous = S.state.phase
    local prevSelfAcc = S.state.selfAccepted
    local prevReadyAcc = S.state.readyAccepted
    S.state = {
        phase = tonumber(f[1]) or 0,
        dungeonId = tonumber(f[2]) or 0,
        filled = tonumber(f[3]) or 0,
        toFill = tonumber(f[4]) or 0,
        random = f[5] == "1",
        heroic = f[6] == "1",
        hasWing = f[7] == "1",
        outside = f[8] == "1",
        tier = tonumber(f[9]) or 0,
        readyAccepted = tonumber(f[10]) or 0,
        readyTotal = tonumber(f[11]) or 1,
        selfAccepted = f[12] == "1",
        isLeader = f[13] ~= "0",
        humanCount = tonumber(f[14]) or 1,
        name = f[15] or "",
    }
    S:Fire("STATE", previous, prevSelfAcc, prevReadyAcc)
end

handlers.READY = function(payload)
    local f = S.Split(payload, ",", 7)
    S:Fire("READY", tonumber(f[1]), tonumber(f[2]) or 0, f[3] == "1", tonumber(f[4]) or 0,
        tonumber(f[5]) or 0, tonumber(f[6]) or 1, f[7] or "")
end

handlers.COMPLETE = function(payload)
    local f = S.Split(payload, ",")
    S:Fire("COMPLETE", {
        dungeonId = tonumber(f[1]), granted = f[2] == "1", firstOfDay = f[3] == "1",
        questId = tonumber(f[4]) or 0, money = tonumber(f[5]) or 0, xp = tonumber(f[6]) or 0,
    })
end

handlers.ERR = function(payload)
    UIErrorsFrame:AddMessage(payload, 1.0, 0.1, 0.1, 1.0)
    S:Fire("ERR", payload)
end

handlers.MSG = function(payload)
    S:Print(payload)
end

local function OnAddonMessage(prefix, message, channel, sender)
    if prefix ~= S.PREFIX or channel ~= "WHISPER" or sender ~= UnitName("player") then
        return
    end
    local colon = message:find(":", 1, true)
    local command = colon and message:sub(1, colon - 1) or message
    local payload = colon and message:sub(colon + 1) or ""
    local handler = handlers[command]
    if handler then
        handler(payload)
    end
end

-- ---------------------------------------------------------------------------------------------------------------
-- Events

local events = CreateFrame("Frame")
events:RegisterEvent("ADDON_LOADED")
events:RegisterEvent("PLAYER_ENTERING_WORLD")
events:RegisterEvent("PARTY_MEMBERS_CHANGED")
events:RegisterEvent("PLAYER_LEVEL_UP")
events:RegisterEvent("CHAT_MSG_ADDON")

local partyRefreshAt
events:SetScript("OnUpdate", function()
    if partyRefreshAt and GetTime() >= partyRefreshAt then
        partyRefreshAt = nil
        S:Send("LIST")
        S:Send("PARTY")
    end
end)

events:SetScript("OnEvent", function(_, event, arg1, arg2, arg3, arg4)
    if event == "ADDON_LOADED" and arg1 == "CompleteRDF" then
        CompleteRDFDB = CompleteRDFDB or {}
        for key, value in pairs(DEFAULTS) do
            if type(value) == "table" then
                if type(CompleteRDFDB[key]) ~= "table" then
                    CompleteRDFDB[key] = {}
                end
                for k, v in pairs(value) do
                    if CompleteRDFDB[key][k] == nil then
                        CompleteRDFDB[key][k] = v
                    end
                end
            elseif CompleteRDFDB[key] == nil then
                CompleteRDFDB[key] = value
            end
        end
        S:ApplyLocale()
        S:Fire("LOADED")
    elseif event == "PLAYER_ENTERING_WORLD" then
        S:RequestAll()
    elseif event == "PARTY_MEMBERS_CHANGED" then
        partyRefreshAt = GetTime() + 1
    elseif event == "PLAYER_LEVEL_UP" then
        S:Send("LIST")
    elseif event == "CHAT_MSG_ADDON" then
        OnAddonMessage(arg1, arg2, arg3, arg4)
    end
end)
