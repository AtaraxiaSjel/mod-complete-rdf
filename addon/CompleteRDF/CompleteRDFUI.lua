-- CompleteRDF window: dungeon list, party/roles, queue buttons, ready popup, reward panel, minimap button.

local S = CompleteRDF

local LIST_ROWS = 13
local ROW_HEIGHT = 18
local PARTY_ROWS = 5
local CLASS_ICONS = "Interface\\Glues\\CharacterCreate\\UI-CharacterCreate-Classes"
local ROLE_ICONS = "Interface\\LFGFrame\\UI-LFG-ICON-ROLES"
local ROLE_KEYS = { [S.ROLE_TANK] = "TANK", [S.ROLE_HEAL] = "HEALER", [S.ROLE_DPS] = "DAMAGER" }
local ROLE_NAMES = { [S.ROLE_AUTO] = "Auto", [S.ROLE_TANK] = "Tank", [S.ROLE_HEAL] = "Healer", [S.ROLE_DPS] = "DPS" }
local KIND_TAGS = { [S.KIND_SELF] = "You", [S.KIND_ALT] = "Alt", [S.KIND_POOL] = "Pool bot", [S.KIND_OTHER] = "Player" }

local frame, scroll, listRows, partyRows, compositionText, statusText, primaryButton, secondaryButton
local modeSpecific, modeRandom, heroicCheck, showLockedCheck
local expansionChecks = {}
local displayList = {}

-- ---------------------------------------------------------------------------------------------------------------
-- Small builders

local function Size(region, width, height)
    region:SetWidth(width)
    region:SetHeight(height)
end

local function CreateCheck(parent, label, x, y, onClick)
    local check = CreateFrame("CheckButton", nil, parent, "UICheckButtonTemplate")
    Size(check, 24, 24)
    check:SetPoint("TOPLEFT", x, y)
    check.text = check:CreateFontString(nil, "OVERLAY", "GameFontHighlightSmall")
    check.text:SetPoint("LEFT", check, "RIGHT", 0, 1)
    check.text:SetText(label)
    check:SetScript("OnClick", onClick)
    return check
end

local function CreateButton(parent, label, width)
    local button = CreateFrame("Button", nil, parent, "UIPanelButtonTemplate")
    Size(button, width, 22)
    button:SetText(label)
    return button
end

local function SetRoleIcon(texture, role)
    if ROLE_KEYS[role] and GetTexCoordsForRole then
        texture:SetTexture(ROLE_ICONS)
        texture:SetTexCoord(GetTexCoordsForRole(ROLE_KEYS[role]))
        texture:Show()
    else
        texture:Hide()
    end
end

local function ClassColor(classId)
    local color = RAID_CLASS_COLORS[S.CLASS_TOKENS[classId] or ""]
    if color then
        return string.format("|cff%02x%02x%02x", color.r * 255, color.g * 255, color.b * 255)
    end
    return "|cffffffff"
end

-- ---------------------------------------------------------------------------------------------------------------
-- Dungeon list

local function BuildDisplayList()
    wipe(displayList)
    for exp = 0, 2 do
        if CompleteRDFDB.expansions[exp] then
            local entries = {}
            for _, dungeon in ipairs(S.dungeons) do
                if dungeon.exp == exp and S:IsVisible(dungeon) then
                    entries[#entries + 1] = dungeon
                end
            end
            if #entries > 0 then
                displayList[#displayList + 1] = { header = true, exp = exp, count = #entries }
                if not CompleteRDFDB.collapsed[exp] then
                    for _, dungeon in ipairs(entries) do
                        displayList[#displayList + 1] = { dungeon = dungeon }
                    end
                end
            end
        end
    end
end

local function UpdateList()
    if not frame or not frame:IsShown() then
        return
    end

    BuildDisplayList()
    FauxScrollFrame_Update(scroll, #displayList, LIST_ROWS, ROW_HEIGHT)
    local offset = FauxScrollFrame_GetOffset(scroll)
    local idle = S.state.phase == S.PHASE_IDLE

    for i = 1, LIST_ROWS do
        local row = listRows[i]
        local item = displayList[offset + i]
        row.item = item
        if not item then
            row:Hide()
        elseif item.header then
            row.check:Hide()
            row.level:SetText("")
            row.name:SetPoint("LEFT", 4, 0)
            row.name:SetText(string.format("|cffffd100%s %s|r |cff888888(%d)|r",
                CompleteRDFDB.collapsed[item.exp] and "[+]" or "[-]", S.EXPANSIONS[item.exp], item.count))
            row:Show()
        else
            local dungeon = item.dungeon
            local available = dungeon.lock == 0
            row.check:Show()
            row.check:SetChecked(CompleteRDFDB.selected[dungeon.id] and true or false)
            if available and idle and not CompleteRDFDB.random then
                row.check:Enable()
            else
                row.check:Disable()
            end
            row.name:SetPoint("LEFT", 26, 0)
            local color = available and "|cffffffff" or "|cff808080"
            row.name:SetText(color .. dungeon.name .. "|r")
            row.level:SetText(string.format("%s%d-%d|r", color, dungeon.min, dungeon.max))
            row:Show()
        end
    end
end

local function OnListRowClick(row)
    local item = row.item
    if item and item.header then
        CompleteRDFDB.collapsed[item.exp] = not CompleteRDFDB.collapsed[item.exp]
        UpdateList()
    end
end

local function OnListRowEnter(row)
    local item = row.item
    if not item or item.header then
        return
    end
    local dungeon = item.dungeon
    GameTooltip:SetOwner(row, "ANCHOR_RIGHT")
    GameTooltip:SetText(dungeon.name .. (dungeon.heroic and " (Heroic)" or ""))
    GameTooltip:AddLine(string.format("Levels %d-%d (recommended %d)", dungeon.min, dungeon.max, dungeon.target), 1, 1, 1)
    if dungeon.lock ~= 0 then
        GameTooltip:AddLine(S.LOCK_TEXT[dungeon.lock] or ("Locked (" .. dungeon.lock .. ")"), 1, 0.2, 0.2)
    elseif UnitLevel("player") > dungeon.max then
        GameTooltip:AddLine("Scaled up to your level by mod-autobalance", 0.5, 1, 0.5)
    end
    GameTooltip:Show()
end

local function SetAllSelected(value)
    for _, dungeon in ipairs(S.dungeons) do
        if S:IsVisible(dungeon) and dungeon.lock == 0 and not CompleteRDFDB.collapsed[dungeon.exp] then
            CompleteRDFDB.selected[dungeon.id] = value or nil
        end
    end
    UpdateList()
end

-- ---------------------------------------------------------------------------------------------------------------
-- Party

local function SpecName(classId, tab)
    local names = S.SPEC_NAMES[classId]
    return names and names[tab] or ""
end

local function AltLabel(alt)
    return string.format("%s%s|r  %d %s", ClassColor(alt.class), alt.name, alt.level, SpecName(alt.class, alt.tab))
end

local function SetClassIcon(texture, classId)
    local coords = CLASS_ICON_TCOORDS[S.CLASS_TOKENS[classId] or ""]
    if coords then
        texture:SetTexture(CLASS_ICONS)
        texture:SetTexCoord(unpack(coords))
        texture:Show()
    else
        texture:Hide()
    end
end

-- An auto-fill slot: the addclass pool, or one of your offline characters specced for the slot's role.
local function FillMenuInitialize(dropdown)
    local role = dropdown.fillRole
    if not role then
        return
    end
    local current = dropdown.fillAlt

    local info = UIDropDownMenu_CreateInfo()
    info.text = "Addclass pool"
    info.checked = current == nil
    info.func = function()
        if current then
            S:SetFill(role, current.guid, 0)
        end
        CloseDropDownMenus()
    end
    UIDropDownMenu_AddButton(info)

    info = UIDropDownMenu_CreateInfo()
    info.text = "Your characters"
    info.isTitle = true
    info.notCheckable = true
    UIDropDownMenu_AddButton(info)

    local any = false
    for _, alt in ipairs(S.alts) do
        local mine = current and current.guid == alt.guid
        if bit.band(alt.roles, role) ~= 0 and (mine or S.fills[alt.guid] == nil) then
            any = true
            info = UIDropDownMenu_CreateInfo()
            info.text = AltLabel(alt)
            info.checked = mine
            info.func = function()
                if not mine then
                    S:SetFill(role, current and current.guid or 0, alt.guid)
                end
                CloseDropDownMenus()
            end
            UIDropDownMenu_AddButton(info)
        end
    end

    if not any then
        info = UIDropDownMenu_CreateInfo()
        info.text = "No offline character specced for " .. ROLE_NAMES[role]
        info.disabled = true
        info.notCheckable = true
        UIDropDownMenu_AddButton(info)
    end
end

local function RoleMenuInitialize(dropdown)
    if dropdown.fillRole then
        FillMenuInitialize(dropdown)
        return
    end
    local member = dropdown.member
    if not member then
        return
    end
    for _, role in ipairs({ S.ROLE_AUTO, S.ROLE_TANK, S.ROLE_HEAL, S.ROLE_DPS }) do
        if role == S.ROLE_AUTO or bit.band(member.allowed, role) ~= 0 then
            local info = UIDropDownMenu_CreateInfo()
            info.text = ROLE_NAMES[role]
            info.checked = member.chosen == role
            info.func = function()
                S:SetRole(member.guid, role)
                CloseDropDownMenus()
            end
            UIDropDownMenu_AddButton(info)
        end
    end
end

local function UpdateParty()
    if not frame or not frame:IsShown() then
        return
    end

    local idle = S.state.phase == S.PHASE_IDLE
    local missing = {}
    for _ = 1, S.need.tanks do missing[#missing + 1] = S.ROLE_TANK end
    for _ = 1, S.need.healers do missing[#missing + 1] = S.ROLE_HEAL end
    for _ = 1, S.need.dps do missing[#missing + 1] = S.ROLE_DPS end

    local counts = { [S.ROLE_TANK] = 0, [S.ROLE_HEAL] = 0, [S.ROLE_DPS] = 0 }
    local fillIndex = 1

    -- Chosen alts per role, handed out to that role's auto-fill rows in a stable order.
    local chosen = { [S.ROLE_TANK] = {}, [S.ROLE_HEAL] = {}, [S.ROLE_DPS] = {} }
    for guid, role in pairs(S.fills) do
        local alt = S:FindAlt(guid)
        if alt and chosen[role] then
            table.insert(chosen[role], alt)
        end
    end
    for _, list in pairs(chosen) do
        table.sort(list, function(a, b) return a.guid < b.guid end)
    end

    for i = 1, PARTY_ROWS do
        local row = partyRows[i]
        local member = S.party[i]
        row.dropdown.member = member
        row.dropdown.fillRole = nil
        row.dropdown.fillAlt = nil
        if member then
            SetClassIcon(row.icon, member.class)
            row.name:SetText(ClassColor(member.class) .. member.name .. "|r")
            row.info:SetText(string.format("%d  |cff888888%s|r", member.level, KIND_TAGS[member.kind] or ""))
            local shown = member.assigned ~= 0 and member.assigned or member.chosen
            SetRoleIcon(row.role, shown)
            if counts[shown] then
                counts[shown] = counts[shown] + 1
            end
            local text = ROLE_NAMES[member.chosen] or "Auto"
            if member.chosen == S.ROLE_AUTO and member.assigned ~= 0 then
                text = "Auto (" .. (ROLE_NAMES[member.assigned] or "?") .. ")"
            end
            UIDropDownMenu_SetText(row.dropdown, text)
            row.dropdown:Show()
            if idle and member.kind ~= S.KIND_OTHER then
                UIDropDownMenu_EnableDropDown(row.dropdown)
            else
                UIDropDownMenu_DisableDropDown(row.dropdown)
            end
        else
            local role = missing[fillIndex]
            fillIndex = fillIndex + 1
            local alt = role and table.remove(chosen[role], 1)
            SetRoleIcon(row.role, role)

            if not role then
                row.icon:Hide()
                row.name:SetText("")
                row.info:SetText("")
                row.dropdown:Hide()
            else
                row.dropdown.fillRole = role
                row.dropdown.fillAlt = alt
                if alt then
                    SetClassIcon(row.icon, alt.class)
                    row.name:SetText(ClassColor(alt.class) .. alt.name .. "|r")
                    row.info:SetText(string.format("%d %s  |cff888888Your alt|r", alt.level, SpecName(alt.class, alt.tab)))
                    UIDropDownMenu_SetText(row.dropdown, "Your alt")
                else
                    row.icon:Hide()
                    row.name:SetText("|cff888888Auto-fill|r")
                    row.info:SetText(idle and ("|cff888888" .. ROLE_NAMES[role] .. " from the pool|r") or
                        "|cff888888Joining...|r")
                    UIDropDownMenu_SetText(row.dropdown, "Addclass pool")
                end
                row.dropdown:Show()
                if idle then
                    UIDropDownMenu_EnableDropDown(row.dropdown)
                else
                    UIDropDownMenu_DisableDropDown(row.dropdown)
                end
            end
        end
    end

    local function Part(label, have, want)
        local fill = want - have
        if fill <= 0 then
            return label .. " |cff00ff00" .. have .. "/" .. want .. "|r"
        end
        return label .. " |cffffd100" .. have .. "/" .. want .. " (+" .. fill .. " fill)|r"
    end

    if S.need.offline > 0 then
        compositionText:SetText("|cffff3333" .. S.need.offline .. " party member(s) offline - remove them first.|r")
    elseif S.need.error ~= "" then
        compositionText:SetText("|cffff3333" .. S.need.error .. "|r")
    else
        compositionText:SetText(Part("Tank", counts[S.ROLE_TANK], 1) .. "   " .. Part("Healer", counts[S.ROLE_HEAL], 1) ..
            "   " .. Part("DPS", counts[S.ROLE_DPS], 3))
    end
end

-- ---------------------------------------------------------------------------------------------------------------
-- Status and buttons

local function UpdateStatus()
    if not frame then
        return
    end

    local state = S.state
    local name = state.name ~= "" and (state.name .. (state.heroic and " (Heroic)" or "")) or ""
    local phase = state.phase
    local status

    primaryButton:Enable()
    secondaryButton:Hide()

    if phase == S.PHASE_IDLE then
        status = CompleteRDFDB.random and "Random dungeon from your filters."
            or "Tick the dungeons you want, then Find Group."
        primaryButton:SetText("Find Group")
        primaryButton.action = function() S:Queue() end
    elseif phase == S.PHASE_FILLING then
        status = string.format("Adding bots for %s... %d/%d", name, state.filled, state.toFill)
        primaryButton:SetText("Leave Queue")
        primaryButton.action = function() S:Leave() end
    elseif phase == S.PHASE_READY then
        status = "|cff00ff00" .. name .. " is ready!|r"
        primaryButton:SetText("Enter Dungeon")
        primaryButton.action = function() S:Accept() end
        secondaryButton:SetText("Leave Queue")
        secondaryButton.action = function() S:Leave() end
        secondaryButton:Show()
    elseif phase == S.PHASE_ENTERING then
        status = "Entering " .. name .. "..."
        primaryButton:SetText("Entering...")
        primaryButton:Disable()
    elseif phase == S.PHASE_INRUN or phase == S.PHASE_COMPLETE then
        if state.outside then
            status = "|cffffd100Outside " .. name .. "|r - your party is waiting inside"
        else
            status = phase == S.PHASE_COMPLETE and ("|cff00ff00" .. name .. " complete!|r") or ("In " .. name)
        end
        primaryButton:SetText("Leave Dungeon")
        primaryButton.action = function() S:Leave() end
        if not state.outside then
            secondaryButton:SetText("Start Dungeon Clear")
            secondaryButton.action = function() S:StartDungeonClear() end
            secondaryButton:Show()
        end
    else
        status = "Returning..."
        primaryButton:SetText("Returning...")
        primaryButton:Disable()
    end

    statusText:SetText(status)

    local idle = phase == S.PHASE_IDLE
    for _, check in ipairs({ modeSpecific, modeRandom, heroicCheck }) do
        if idle then check:Enable() else check:Disable() end
    end
end

local function RefreshAll()
    if not frame then
        return
    end
    modeSpecific:SetChecked(not CompleteRDFDB.random)
    modeRandom:SetChecked(CompleteRDFDB.random)
    heroicCheck:SetChecked(CompleteRDFDB.heroic)
    showLockedCheck:SetChecked(CompleteRDFDB.showLocked)
    for exp = 0, 2 do
        expansionChecks[exp]:SetChecked(CompleteRDFDB.expansions[exp])
    end
    UpdateList()
    UpdateParty()
    UpdateStatus()
end

-- ---------------------------------------------------------------------------------------------------------------
-- Main frame

local function CreateMainFrame()
    frame = CreateFrame("Frame", "CompleteRDFFrame", UIParent)
    Size(frame, 420, 590)
    frame:SetPoint("CENTER")
    frame:SetFrameStrata("DIALOG")
    frame:SetBackdrop({
        bgFile = "Interface\\DialogFrame\\UI-DialogBox-Background",
        edgeFile = "Interface\\DialogFrame\\UI-DialogBox-Border",
        tile = true, tileSize = 32, edgeSize = 32,
        insets = { left = 11, right = 12, top = 12, bottom = 11 },
    })
    frame:EnableMouse(true)
    frame:SetMovable(true)
    frame:RegisterForDrag("LeftButton")
    frame:SetScript("OnDragStart", frame.StartMoving)
    frame:SetScript("OnDragStop", frame.StopMovingOrSizing)
    frame:SetScript("OnShow", function()
        S:RequestAll()
        RefreshAll()
    end)
    frame:Hide()
    tinsert(UISpecialFrames, "CompleteRDFFrame")

    local title = frame:CreateFontString(nil, "OVERLAY", "GameFontNormalLarge")
    title:SetPoint("TOP", 0, -18)
    title:SetText("Complete RDF")

    local close = CreateFrame("Button", nil, frame, "UIPanelCloseButton")
    close:SetPoint("TOPRIGHT", -6, -6)

    -- Filters
    modeSpecific = CreateCheck(frame, "Specific dungeons", 20, -42, function()
        CompleteRDFDB.random = false
        RefreshAll()
    end)
    modeRandom = CreateCheck(frame, "Random dungeon", 160, -42, function()
        CompleteRDFDB.random = true
        RefreshAll()
    end)
    heroicCheck = CreateCheck(frame, "Heroic", 300, -42, function(self)
        CompleteRDFDB.heroic = self:GetChecked() and true or false
        RefreshAll()
    end)

    local shortNames = { [0] = "Classic", [1] = "TBC", [2] = "WotLK" }
    for exp = 0, 2 do
        expansionChecks[exp] = CreateCheck(frame, shortNames[exp], 20 + exp * 100, -66, function(self)
            CompleteRDFDB.expansions[exp] = self:GetChecked() and true or false
            RefreshAll()
        end)
    end

    showLockedCheck = CreateCheck(frame, "Show unavailable", 20, -90, function(self)
        CompleteRDFDB.showLocked = self:GetChecked() and true or false
        RefreshAll()
    end)

    local selectAll = CreateButton(frame, "All", 50)
    selectAll:SetPoint("TOPRIGHT", -78, -92)
    selectAll:SetScript("OnClick", function() SetAllSelected(true) end)
    local selectNone = CreateButton(frame, "None", 50)
    selectNone:SetPoint("TOPRIGHT", -24, -92)
    selectNone:SetScript("OnClick", function() SetAllSelected(false) end)

    -- Dungeon list
    local listBg = CreateFrame("Frame", nil, frame)
    listBg:SetPoint("TOPLEFT", 18, -118)
    Size(listBg, 384, LIST_ROWS * ROW_HEIGHT + 8)
    listBg:SetBackdrop({
        bgFile = "Interface\\Tooltips\\UI-Tooltip-Background",
        edgeFile = "Interface\\Tooltips\\UI-Tooltip-Border",
        tile = true, tileSize = 16, edgeSize = 12,
        insets = { left = 3, right = 3, top = 3, bottom = 3 },
    })
    listBg:SetBackdropColor(0, 0, 0, 0.6)

    scroll = CreateFrame("ScrollFrame", "CompleteRDFListScroll", listBg, "FauxScrollFrameTemplate")
    scroll:SetPoint("TOPLEFT", 4, -4)
    scroll:SetPoint("BOTTOMRIGHT", -26, 4)
    scroll:SetScript("OnVerticalScroll", function(self, offset)
        FauxScrollFrame_OnVerticalScroll(self, offset, ROW_HEIGHT, UpdateList)
    end)

    listRows = {}
    for i = 1, LIST_ROWS do
        local row = CreateFrame("Button", nil, listBg)
        Size(row, 352, ROW_HEIGHT)
        row:SetPoint("TOPLEFT", 6, -4 - (i - 1) * ROW_HEIGHT)
        row:SetHighlightTexture("Interface\\QuestFrame\\UI-QuestTitleHighlight", "ADD")
        row:SetScript("OnClick", OnListRowClick)
        row:SetScript("OnEnter", OnListRowEnter)
        row:SetScript("OnLeave", function() GameTooltip:Hide() end)

        row.check = CreateFrame("CheckButton", nil, row, "UICheckButtonTemplate")
        Size(row.check, 20, 20)
        row.check:SetPoint("LEFT", 2, 0)
        row.check:SetScript("OnClick", function(self)
            local item = row.item
            if item and item.dungeon then
                CompleteRDFDB.selected[item.dungeon.id] = self:GetChecked() and true or nil
            end
        end)

        row.name = row:CreateFontString(nil, "OVERLAY", "GameFontHighlightSmall")
        row.name:SetPoint("LEFT", 26, 0)
        row.name:SetJustifyH("LEFT")

        row.level = row:CreateFontString(nil, "OVERLAY", "GameFontHighlightSmall")
        row.level:SetPoint("RIGHT", -4, 0)

        listRows[i] = row
    end

    -- Party
    local partyTitle = frame:CreateFontString(nil, "OVERLAY", "GameFontNormal")
    partyTitle:SetPoint("TOPLEFT", 22, -364)
    partyTitle:SetText("Party")

    partyRows = {}
    for i = 1, PARTY_ROWS do
        local row = CreateFrame("Frame", nil, frame)
        Size(row, 384, 22)
        row:SetPoint("TOPLEFT", 18, -382 - (i - 1) * 24)

        row.icon = row:CreateTexture(nil, "ARTWORK")
        Size(row.icon, 18, 18)
        row.icon:SetPoint("LEFT", 4, 0)

        row.role = row:CreateTexture(nil, "ARTWORK")
        Size(row.role, 18, 18)
        row.role:SetPoint("LEFT", 26, 0)

        row.name = row:CreateFontString(nil, "OVERLAY", "GameFontHighlight")
        row.name:SetPoint("LEFT", 50, 0)
        row.name:SetWidth(110)
        row.name:SetJustifyH("LEFT")

        row.info = row:CreateFontString(nil, "OVERLAY", "GameFontHighlightSmall")
        row.info:SetPoint("LEFT", 164, 0)
        row.info:SetJustifyH("LEFT")

        row.dropdown = CreateFrame("Frame", "CompleteRDFRoleDropDown" .. i, row, "UIDropDownMenuTemplate")
        row.dropdown:SetPoint("RIGHT", 14, -2)
        UIDropDownMenu_SetWidth(row.dropdown, 90)
        -- 3.3.5 calls the initializer without the frame, so bind it per row.
        local dropdown = row.dropdown
        UIDropDownMenu_Initialize(dropdown, function() RoleMenuInitialize(dropdown) end)

        partyRows[i] = row
    end

    compositionText = frame:CreateFontString(nil, "OVERLAY", "GameFontHighlightSmall")
    compositionText:SetPoint("TOPLEFT", 22, -506)
    compositionText:SetWidth(376)
    compositionText:SetJustifyH("LEFT")

    statusText = frame:CreateFontString(nil, "OVERLAY", "GameFontNormalSmall")
    statusText:SetPoint("TOPLEFT", 22, -524)
    statusText:SetWidth(376)
    statusText:SetJustifyH("LEFT")

    primaryButton = CreateButton(frame, "Find Group", 150)
    primaryButton:SetPoint("BOTTOMLEFT", 24, 18)
    primaryButton:SetScript("OnClick", function(self) if self.action then self.action() end end)

    secondaryButton = CreateButton(frame, "", 150)
    secondaryButton:SetPoint("BOTTOMRIGHT", -24, 18)
    secondaryButton:SetScript("OnClick", function(self) if self.action then self.action() end end)
    secondaryButton:Hide()
end

function S:Toggle()
    if not frame then
        CreateMainFrame()
    end
    if frame:IsShown() then
        frame:Hide()
    else
        frame:Show()
    end
end

-- ---------------------------------------------------------------------------------------------------------------
-- Ready popup and reward panel

StaticPopupDialogs["COMPLETERDF_READY"] = {
    text = "Your dungeon is ready:\n\n|cffffd100%s|r",
    button1 = "Enter Dungeon",
    button2 = "Leave Queue",
    OnAccept = function() S:Accept() end,
    OnCancel = function(_, _, reason)
        if reason == "clicked" then
            S:Leave()
        end
    end,
    timeout = 0,
    whileDead = 1,
    hideOnEscape = false,
}

local rewardFrame

local function ShowReward(result)
    if not rewardFrame then
        rewardFrame = CreateFrame("Frame", "CompleteRDFRewardFrame", UIParent)
        Size(rewardFrame, 300, 150)
        rewardFrame:SetPoint("TOP", 0, -140)
        rewardFrame:SetFrameStrata("DIALOG")
        rewardFrame:SetBackdrop({
            bgFile = "Interface\\DialogFrame\\UI-DialogBox-Background",
            edgeFile = "Interface\\DialogFrame\\UI-DialogBox-Border",
            tile = true, tileSize = 32, edgeSize = 32,
            insets = { left = 11, right = 12, top = 12, bottom = 11 },
        })
        rewardFrame.title = rewardFrame:CreateFontString(nil, "OVERLAY", "GameFontNormalLarge")
        rewardFrame.title:SetPoint("TOP", 0, -18)
        rewardFrame.title:SetText("Dungeon Complete!")
        rewardFrame.body = rewardFrame:CreateFontString(nil, "OVERLAY", "GameFontHighlight")
        rewardFrame.body:SetPoint("TOP", 0, -44)
        rewardFrame.body:SetWidth(260)
        local leave = CreateButton(rewardFrame, "Leave Dungeon", 120)
        leave:SetPoint("BOTTOMLEFT", 20, 16)
        leave:SetScript("OnClick", function()
            rewardFrame:Hide()
            S:Leave()
        end)
        local stay = CreateButton(rewardFrame, "Stay", 120)
        stay:SetPoint("BOTTOMRIGHT", -20, 16)
        stay:SetScript("OnClick", function() rewardFrame:Hide() end)
    end

    local dungeon = S.dungeonById[result.dungeonId]
    local lines = { dungeon and dungeon.name or S.state.name }
    if result.granted then
        if result.firstOfDay then
            lines[#lines + 1] = "|cff00ff00First run of the day bonus!|r"
        end
        if result.money > 0 then
            lines[#lines + 1] = GetCoinTextureString(result.money)
        end
        if result.xp > 0 then
            lines[#lines + 1] = result.xp .. " experience"
        end
    else
        lines[#lines + 1] = "|cff888888No Dungeon Finder reward for this run.|r"
    end
    rewardFrame.body:SetText(table.concat(lines, "\n"))
    rewardFrame:Show()
end

-- ---------------------------------------------------------------------------------------------------------------
-- Minimap button

local minimapButton

local function PositionMinimapButton()
    local angle = math.rad(CompleteRDFDB.minimapAngle or 200)
    minimapButton:SetPoint("CENTER", Minimap, "CENTER", 80 * math.cos(angle), 80 * math.sin(angle))
end

local function CreateMinimapButton()
    minimapButton = CreateFrame("Button", "CompleteRDFMinimapButton", Minimap)
    Size(minimapButton, 31, 31)
    minimapButton:SetFrameStrata("MEDIUM")
    minimapButton:SetFrameLevel(8)
    minimapButton:SetHighlightTexture("Interface\\Minimap\\UI-Minimap-ZoomButton-Highlight")

    local icon = minimapButton:CreateTexture(nil, "BACKGROUND")
    icon:SetTexture("Interface\\Icons\\INV_Misc_GroupLooking")
    Size(icon, 20, 20)
    icon:SetPoint("TOPLEFT", 7, -5)

    local border = minimapButton:CreateTexture(nil, "OVERLAY")
    border:SetTexture("Interface\\Minimap\\MiniMap-TrackingBorder")
    Size(border, 53, 53)
    border:SetPoint("TOPLEFT")

    minimapButton:RegisterForClicks("LeftButtonUp")
    minimapButton:RegisterForDrag("LeftButton")
    minimapButton:SetScript("OnClick", function() S:Toggle() end)
    minimapButton:SetScript("OnDragStart", function(self)
        self:SetScript("OnUpdate", function()
            local mx, my = Minimap:GetCenter()
            local cx, cy = GetCursorPosition()
            local scale = Minimap:GetEffectiveScale()
            CompleteRDFDB.minimapAngle = math.deg(math.atan2(cy / scale - my, cx / scale - mx))
            self:ClearAllPoints()
            PositionMinimapButton()
        end)
    end)
    minimapButton:SetScript("OnDragStop", function(self) self:SetScript("OnUpdate", nil) end)
    minimapButton:SetScript("OnEnter", function(self)
        GameTooltip:SetOwner(self, "ANCHOR_LEFT")
        GameTooltip:SetText("Complete RDF")
        GameTooltip:AddLine(S.state.phase == S.PHASE_IDLE and "Not queued" or S.state.name, 1, 1, 1)
        GameTooltip:AddLine("Click to open, drag to move.", 0.6, 0.6, 0.6)
        GameTooltip:Show()
    end)
    minimapButton:SetScript("OnLeave", function() GameTooltip:Hide() end)

    PositionMinimapButton()
    if CompleteRDFDB.hideMinimap then
        minimapButton:Hide()
    end
end

-- ---------------------------------------------------------------------------------------------------------------
-- Wiring

S:On("LOADED", CreateMinimapButton)
S:On("LIST", UpdateList)
S:On("PARTY", UpdateParty)

S:On("STATE", function(previous)
    -- STATE alone can move into Ready (a refused teleport, a /reload while ready), so the popup follows it.
    if S.state.phase == S.PHASE_READY and previous ~= S.PHASE_READY then
        StaticPopup_Show("COMPLETERDF_READY", S.state.name .. (S.state.heroic and " (Heroic)" or ""))
    elseif previous == S.PHASE_READY and S.state.phase ~= S.PHASE_READY then
        StaticPopup_Hide("COMPLETERDF_READY")
    end
    UpdateStatus()
    UpdateList()
    UpdateParty()
end)

S:On("READY", function()
    PlaySound("ReadyCheck")
end)

S:On("COMPLETE", function(result)
    PlaySound("LEVELUPSOUND")
    ShowReward(result)
end)

SLASH_COMPLETERDF1 = "/rdf"
SLASH_COMPLETERDF2 = "/completerdf"
SlashCmdList["COMPLETERDF"] = function(message)
    message = (message or ""):lower()
    if message == "minimap" then
        CompleteRDFDB.hideMinimap = not CompleteRDFDB.hideMinimap
        if minimapButton then
            if CompleteRDFDB.hideMinimap then minimapButton:Hide() else minimapButton:Show() end
        end
    elseif message == "leave" then
        S:Leave()
    else
        S:Toggle()
    end
end
