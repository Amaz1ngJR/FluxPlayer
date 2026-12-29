-- FluxPlayer single-file skin.
-- Edit this file while the player is running; SkinManager atomically reloads valid changes.
local skin = {
    schemaVersion = 1,
    id = "cyberpunk-neon",
    name = "Cyberpunk Neon",
    version = "1.0.0",
    author = "FluxPlayer",
    description = "Default neon drive console with cyan, violet and magenta HUD accents.",
    compatibility = {
        skinApi = 1,
        surfaces = { "home", "opening", "player", "merge", "superResolution", "settings", "subtitle", "toast" },
    },
    roles = {
        background = {
            void = "#030511",
            canvas = "#050816",
            panel = "rgba(5, 10, 26, 0.96)",
            panelRaised = "#0A1230",
            panelTransparent = "rgba(7, 13, 34, 0.88)",
            radialCenter = "#071B31",
            radialMiddle = "#050A18",
            radialOuter = "#02040E",
            localButton = "#061329",
            mergeButton = "#0C0820",
            field = "#030817",
        },
        accent = {
            primary = "#00E8FF",
            primarySoft = "#2DA7FF",
            primaryDim = "#136C8F",
            secondary = "#A855FF",
            tertiary = "#FF3DF2",
        },
        text = {
            primary = "#EAF8FF",
            secondary = "#D0E8F8",
            muted = "#5A7A94",
            disabled = "#3A4E62",
            topStatus = "#3C5870",
            panelDescription = "#91ADCC",
            section = "#53708E",
            fieldHint = "#5A7A94",
            historyTitle = "#D0E8F8",
            historyDisabled = "#8AACC0",
            footer = "#3A5A74",
            separator = "#2A3E54",
            violetDim = "rgba(99, 54, 164, 0.68)",
        },
        state = {
            recording = "#FF3B7A",
            warning = "#FFB84D",
            error = "#FF3B7A",
            success = "#00E8FF",
        },
        line = {
            subtle = "rgba(90, 140, 190, 0.22)",
            primary = "rgba(0, 232, 255, 0.68)",
            secondary = "rgba(168, 85, 255, 0.62)",
            cyanDim = "rgba(19, 108, 143, 0.70)",
            cyanHalf = "rgba(19, 108, 143, 0.50)",
        },
    },
    gradients = {
        primaryRail = { "#00E8FF", "#2DA7FF", "#A855FF", "#FF3DF2" },
        srProgress = { "#00E8FF", "#A855FF" },
        dockEdge = { "rgba(0, 232, 255, 0)", "#00E8FF", "#A855FF", "rgba(255, 61, 242, 0)" },
        panelHeader = { "rgba(0, 232, 255, 0)", "rgba(0, 232, 255, 0.80)", "rgba(168, 85, 255, 0.80)", "rgba(255, 61, 242, 0)" },
        homeRail = { "rgba(0, 232, 255, 0)", "#00E8FF", "#2DA7FF", "#A855FF", "rgba(255, 61, 242, 0)" },
        homeCyanBorder = { "#06EDFF", "#168CD9", "#36428B" },
        homeVioletBorder = { "#6255CD", "#A855FF", "#EC4DE8" },
        homeEnergy = { "rgba(0, 232, 255, 0)", "#00E8FF", "#EAF8FF", "#A855FF", "rgba(168, 85, 255, 0)" },
        homeBridge = { "rgba(0, 232, 255, 0.50)", "rgba(168, 85, 255, 0.50)" },
        homeRailPositions = { 0, 0.18, 0.52, 0.78, 1 },
        homeCyanBorderPositions = { 0, 0.52, 1 },
        homeVioletBorderPositions = { 0, 0.50, 1 },
        homeEnergyPositions = { 0, 0.20, 0.50, 0.80, 1 },
    },
    -- metrics 是 C++ 唯一读取的几何来源（用于 ApplyImGuiStyle 设置 ImGui 全局样式）。
    -- 界面尺寸不放这里：那是皮肤私有的 surfaces.<name> 数据。
    metrics = {
        radius = { panel = 6, popup = 4, button = 3 },
        spacing = { panelPadding = 18, controlGap = 8, rowGap = 4 },
        opacity = { popup = 0.96 },
    },
    surfaces = {
        home = {},
        opening = {},
        player = {
            dockPaddingX = 8,
            dockPaddingY = 4,
            dockRailHeight = 2,
            dockRowGap = 4,
            progressHeadRadius = 5,
            progressGlowRadius = 8,
            progressOuterGlowRadius = 12,
            progressTooltipGap = 5,
            stopButtonW = 60,
            recordIdleButtonW = 60,
            recordActiveButtonW = 70,
            toolButtonW = 60,
            volumeSliderW = 150,
            volumeButtonExtraW = 4,
            toolbarGap = 4,
            toolbarRightMargin = 12,
            downloadButtonW = 72,
            downloadBarW = 120,
            downloadBarGap = 8,
            downloadInfoGap = 6,
            brightnessSliderW = 50,
            brightnessSliderH = 162,
            brightnessPopupGap = 8,
        },
        settings = {
            maxWidth = 952,
            maxHeight = 678,
            overlayAlpha = 0.59,
            navWidth = 196,
            paddingX = 24,
        },
        subtitle = {
            bottomMarginWithUi = 104,
            bottomMarginNoUi = 24,
            widthRatio = 0.85,
            backgroundAlpha = 0.55,
        },
        -- Toast 尺寸：与 C++ ToastManager 的 kToast* 常量保持一致，改这里等于改两处
        toast = {
            width = 400,
            height = 90,
            marginRight = 20,
            marginTop = 20,
            spacing = 10,
            panelAlpha = 0.95,
            borderAlpha = 0.55,
            accentBarWidth = 3,
        },
    },
    -- motion：autoHideDelaySeconds / reloadDebounceMs 由 C++ 消费；
    -- pulseSpeed 是皮肤自己读的（home surface 的呼吸动画），不能省。
    motion = {
        autoHideDelaySeconds = 3.0,
        reloadDebounceMs = 160,
        pulseSpeed = 2.6,
    },
    -- typography：字体文件走 assets.*，这里只列字号（titlePx/bodyPx 经 ui.getSkin 暴露）。
    typography = {
        titlePx = 42,
        bodyPx = 15,
        buttonPx = 14,
    },
    assets = {
        preview = "mockup_player.svg",
    },
}

-- C++ supplies only ui/state/data/action services. This surface owns the complete home composition.
local designW, designH = 1440, 900
local function viewport(w, h)
    local scale = math.min(w / designW, h / designH)
    local ox = (w - designW * scale) * 0.5
    local oy = (h - designH * scale) * 0.5
    local function X(value) return ox + value * scale end
    local function Y(value) return oy + value * scale end
    local function S(value) return value * scale end
    return scale, X, Y, S
end

local function format_clock(raw)
    local seconds = math.max(0, tonumber(raw) or 0)
    local minutes = math.floor(seconds / 60)
    return string.format("%02d:%02d:%02d", math.floor(seconds/3600), minutes%60, math.floor(seconds%60))
end

-- SVG-space drawing helpers. All geometry and appearance are Lua-owned;
-- sliders submit an invisible hit area separately from their artwork.
-- 设置项的候选项由 C++ 以 "value\tlabel\tvalue\tlabel…" 一行下发。
-- 用制表符而非换行：数据通道是扁平的字符串表，制表符在 Lua 侧最好切。
local function splitTabs(text)
    local out = {}
    for piece in string.gmatch(text or "", "[^\t]+") do out[#out + 1] = piece end
    return out
end

local function optionsFromRow(row)
    local tokens = splitTabs(row.options)
    local opts = {}
    for i = 1, #tokens, 2 do
        local value, label = tokens[i], tokens[i + 1] or tokens[i]
        if value and value ~= "" then opts[#opts + 1] = { value = value, label = label } end
    end
    return opts
end

local function canvas(width, height, X, Y, S, textFont)
    local c, out = {}, {}
    function c.add(kind, x, y, w, h, props)
        props = props or {}
        props.x, props.y, props.width, props.height = X(x), Y(y), S(w), S(h)
        props.absolute = true
        out[#out + 1] = ui[kind](props)
    end
    function c.rect(x, y, w, h, color, alpha, outline, radius, thickness)
        c.add("rect", x, y, w, h, { color = color, opacity = alpha or 1,
            outline = outline or false, rounding = S(radius or 3), thickness = S(thickness or 1) })
    end
    function c.text(value, x, baseline, w, size, color, align)
        local finalSize = S(size)
        c.add("text", x, baseline - size, w, size * 1.25, { content = tostring(value or ""),
            size = finalSize, font = textFont or "body",
            baseline = textFont and S(size) or nil,
            color = color or "textSecondary", textAlign = align or "left", ellipsis = true })
    end
    function c.line(x, y, x2, y2, color, thickness, opacity)
        c.add("line", x, y, math.abs(x2-x), math.abs(y2-y), { x2 = S(x2-x), y2 = S(y2-y),
            color = color, thickness = S(thickness or 1), opacity = opacity or 1 })
    end
    function c.rail(x, y, w, role, thickness)
        c.add("gradientLine", x, y, w, 2, { x2 = S(w), y2 = 0, gradient = role,
            thickness = S(thickness or 2) })
    end
    function c.dot(x, y, r, color, alpha)
        c.rect(x-r, y-r, r*2, r*2, color, alpha, false, r)
    end
    function c.hit(action, payload, x, y, w, h)
        c.add("button", x, y, w, h, { text = "", action = action, payload = payload })
    end
    function c.button(label, action, x, y, w, h, color, payload, alpha, size)
        color = color or "accentPrimary"
        local mouse = ui.getInput()
        local hovered = mouse.x >= X(x) and mouse.x <= X(x+w) and mouse.y >= Y(y) and mouse.y <= Y(y+h)
        c.rect(x, y, w, h, color, hovered and 0.16 or (alpha or 0.04))
        c.rect(x, y, w, h, color, 0.68, true)
        c.text(label, x+3, y+h/2+(size or 12)*0.36, w-6, size or 12, color, "center")
        c.hit(action, payload, x, y, w, h)
    end
    -- action 可选：设置面板里的滑块需要发 configChanged，播放器的 seek/音量则用默认事件
    function c.slider(id, value, min, max, x, y, w, h, color, thin, action)
        local t = max > min and math.max(0, math.min(1, (value-min)/(max-min))) or 0
        c.rect(x, y, w, h, "bgField", 1, false, 2)
        if thin then
            c.line(x+6, y+h/2, x+w-6, y+h/2, "accentPrimaryDim", 2)
            c.line(x+6, y+h/2, x+6+(w-12)*t, y+h/2, color, 2.5)
        else
            c.rect(x, y, w, h, color, 0.4, true, 2)
            c.rect(x, y, w*t, h, color, 0.25, false, 2)
        end
        c.dot(x+(thin and (6+(w-12)*t) or w*t), y+h/2, 5, color)
        c.add("slider", x, y, w, h, { id = id, value = value, min = min, max = max,
                                      invisible = true, action = action })
    end
    function c.finish() return ui.container { layout = "absolute", width = width, height = height, table.unpack(out) } end
    return c
end

-- Two equal cells above a full-width zero-copy indicator.
local badgeWidth = 92
local function pipeline_badges(c, stats, x, y)
    local gap = 4
    local hw = (badgeWidth-gap)/2
    local function badge(left, top, w, label, active, warning)
        local ink = warning and "stateWarning" or active and "accentPrimary" or "#9099A9"
        c.rect(left,top,w,17,ink,active and .12 or .08,false,4)
        c.rect(left,top,w,17,ink,active and .40 or .20,true,4)
        c.add("text",left,top,w,17,{content=ui.tr(label),size=13,color=ink,textAlign="center"})
    end
    local ready = stats.framePresented=="true"
    badge(x,y,hw,ready and (stats.hardware=="true" and "HW D" or "SW D") or "--",
        ready,stats.decodeFallback=="true")
    -- Playback and packet remuxing do not run a video encoder.
    badge(x+hw+gap,y,hw,"HW E",false)
    badge(x,y+19,badgeWidth,"ZERO-COPY",stats.zeroCopy=="true")
end

local statsWidth,statsHeight=360,586
local function overlay_scale(width,height,p,W,H)
    local paired=p.showStats=="true" and p.showMediaInfo=="true"
    return math.min(1,(height-100)/H,(width-(paired and 30 or 20))/(paired and (400+statsWidth) or W))
end

-- Fit controls in logical window units. Secondary actions stay accessible in the
-- overflow panel without shrinking the seek target or the icons.
local function playback_tools(c, p, stats, width, height, inlineBadges)
    local menu = state.get("playbackMenu") or ""
    local mouse = ui.getInput()
    local step = width >= 980 and 44 or width >= 520 and 40 or math.min(36,math.floor((width-12)/5))
    local pad = width >= 520 and 14 or 6
    local h, y = 36, 856
    local transport, tools, overflow = {}, {}, {}
    local muted, fullscreen = p.muted=="true", p.fullscreen=="true"
    local volume = tonumber(p.volume) or 0
    local percent = string.format("%d%%", math.floor(volume*100+.5))
    local recordingV, recordingA = p.recordingVideo=="true", p.recordingAudio=="true"
    local downloading = p.downloading=="true"
    local network = p.network=="true" or downloading
    local dp = math.max(0,math.min(1,tonumber(p.downloadProgress) or 0))
    local playing = p.state=="playing"
    local speed = tonumber(p.speed) or 1
    local qualities = ui.getData("qualities") or {}
    local function add(group, icon, label, action, priority, checked, theme)
        local item = {icon=icon, text=label, action=action, checked=checked, theme=theme,
                      w=step, priority=priority}
        if group then group[#group+1] = item end
        return item
    end
    local function popup(group, icon, label, name, priority)
        local item = add(group,icon,label,"setUiState",priority,menu==name)
        item.menu = name
        return item
    end
    local function caption(label, tip, name, w, priority)
        local item = popup(tools,nil,label,name,priority)
        item.tooltip, item.w = tip, w
    end

    add(transport,"tracks",ui.tr("Tracks [T]"),"toggleTracks",5)
    add(transport,playing and "pause" or "play",ui.tr(playing and "PAUSE" or "PLAY").."  [Space]","togglePlayback")
    add(transport,"stop",ui.tr("STOP"),"stop",6)
    add(transport,"video",ui.tr(recordingV and "Stop recording video" or "REC V"),"toggleVideoRecording",1,recordingV,"stateError")
    add(transport,"audio",ui.tr(recordingA and "Stop recording audio" or "REC A"),"toggleAudioRecording",1,recordingA,"stateError")
    add(tools,"info",ui.tr("INFO").."  [I]","toggleMediaInfo",2,p.showMediaInfo=="true")
    add(tools,"stats",ui.tr("STATS").."  [S]","toggleStats",2,p.showStats=="true")
    if (p.danmaku or "")~="" then
        add(tools,"danmaku",p.danmaku.."  [D]","toggleDanmaku",nil,p.danmakuEnabled=="true","#00AEEC")
    end
    if #qualities>0 then
        local label = p.qualitySwitching=="true" and "..." or (p.quality~="" and p.quality or ui.tr("Quality"))
        local short = label:match("%d+[Pp]") or label:match("%d+[Kk]")
        caption(width<800 and short or label,ui.tr("Quality").."  "..label,"quality",width>=800 and 88 or 62,9)
    end
    caption(string.format("%g×",speed),ui.tr("Speed"),"speed",54,7)
    popup(tools,"brightness",ui.tr("Brightness"),"brightness",4)
    add(tools,"settings",ui.tr("SETTINGS"),"openSettings",8)
    local sound = add(tools,muted and "muted" or "volume",ui.tr(muted and "Unmute" or "Mute").."  [M]  "..percent,"toggleMute",10)
    sound.value = volume
    local slider = {w=width>=980 and 150 or 116, priority=3}
    tools[#tools+1] = slider
    add(tools,fullscreen and "restore" or "fullscreen",ui.tr(fullscreen and "Exit fullscreen" or "Fullscreen").."  [F]","toggleFullscreen")

    local function total(group)
        local w = 0
        for _,v in ipairs(group) do if not v.hidden then w=w+v.w end end
        return w
    end
    local left = pad + (network and step or 0)
    local badgeSpace = inlineBadges and badgeWidth+12 or 0
    local available = width-left-pad-badgeSpace
    -- Smaller priorities move first, and paired buttons move together.
    if total(transport)+total(tools)>available then
        local more = popup(nil, "more",ui.tr("More controls"),"more")
        table.insert(tools,1,more)
        for priority=1,10 do
            for _,group in ipairs({transport,tools}) do
                for _,item in ipairs(group) do
                    if item.priority==priority then
                        item.hidden=true
                        if item~=slider then overflow[#overflow+1]=item end
                    end
                end
            end
            if total(transport)+total(tools)<=available then break end
        end
    end
    local right = width-pad-total(tools)
    local middle = math.floor(math.min((width-total(transport))/2, right-total(transport)-24))
    middle = math.max(left+badgeSpace,middle)
    if inlineBadges then pipeline_badges(c,stats,middle-badgeSpace,y) end
    local function button(item,x,top,w,buttonH)
        local payload
        if item.menu then
            payload={key="playbackMenu",value=menu==item.menu and "" or item.menu}
            item.center = x+w/2
        end
        local activeMenu = item.menu and item.checked
        c.add("button",x+1,top,w-2,buttonH or h,{icon=item.icon,text=activeMenu and item.icon and "" or item.text,
            tooltip=activeMenu and "" or item.tooltip,
            flat=not item.icon,checked=item.checked,theme=item.theme,action=item.action,
            payload=payload,value=item.value,size=17,ellipsis=true})
    end
    local function volumeBar(x,top,w)
        local len = w-50
        local tint = muted and "textMuted" or "accentPrimary"
        c.rect(x+5,top+16,len,4,"linePrimary",.7,false,2)
        if volume>0 then c.rect(x+5,top+16,len*volume,4,tint,1,false,2) end
        c.dot(x+5+len*volume,top+18,5,muted and "textSecondary" or "textPrimary")
        c.add("slider",x+5,top+3,len,30,{id="playerVolume",value=volume,min=0,max=1,invisible=true})
        c.text(percent,x+len+12,top+23,38,14,"textSecondary","center")
    end
    local function row(group,x)
        for _,item in ipairs(group) do
            if not item.hidden then
                if item==slider then volumeBar(x,y,item.w) else button(item,x,y,item.w) end
                x=x+item.w
            end
        end
    end
    row(transport,middle)
    row(tools,right)

    local download
    if network then
        download = downloading and popup(nil,"download",ui.tr("Download"),"download")
            or add(nil,"download",ui.tr("Download"),"download")
        button(download,pad,y,step)
        if downloading then
            c.rect(pad+4,894,step-8,2,"linePrimary")
            c.rect(pad+4,894,(step-8)*dp,2,"accentPrimary")
        end
    end
    local function downloadStatus(x,top,w)
        local label = p.downloadMode=="LIVE" and ui.tr("LIVE SAVE")
                   or (dp<=0 and ui.tr("PROBING") or string.format(ui.tr("%d%% · VOD"),math.floor(dp*100)))
        c.rect(x,top+3,w-80,30,"bgPanelRaised")
        c.rect(x,top+3,(w-80)*dp,30,"accentPrimary",.22)
        c.text(label,x,top+22,w-80,12,"textPrimary","center")
        local paused = p.downloadPaused=="true"
        button(add(nil,paused and "play" or "pause",ui.tr(paused and "Resume download" or "Pause download"),"toggleDownloadPause"),x+w-80,top,40)
        button(add(nil,"cancel",ui.tr("Cancel download"),"cancelDownload"),x+w-40,top,40)
    end
    local downloadSpace = middle-left-badgeSpace
    if downloading and downloadSpace>=194 then
        downloadStatus(left+4,y,184)
        if downloadSpace>=330 then
            c.text(p.downloadRate,left+190,869,downloadSpace-196,12,"accentPrimary")
            c.text(p.downloadDetail,left+190,887,downloadSpace-196,11,"textSecondary")
        end
    end

    if recordingV or recordingA then
        local parts={}
        local function recLabel(prefix, seconds, bytes)
            local t, size=math.floor(tonumber(seconds) or 0),tonumber(bytes) or 0
            local amount=size<1024*1024 and string.format("%.0fKB",size/1024) or string.format("%.1fMB",size/1048576)
            parts[#parts+1]=string.format("%s %02d:%02d %s",prefix,math.floor(t/60),t%60,amount)
        end
        if recordingV then recLabel("V",p.recordingVideoTime,p.recordingVideoSize) end
        if recordingA then recLabel("A",p.recordingAudioTime,p.recordingAudioSize) end
        c.rect(8,784,math.min(width-16,#parts*145+26),26,"bgVoid",.85,false,7)
        c.dot(20,797,4,"stateError")
        c.text(table.concat(parts,"  ·  "),30,801,width-36,12,"textPrimary")
    end
    if menu=="" then return end
    local center
    for _,item in ipairs(tools) do if menu==item.menu then center=item.center end end
    if menu=="download" and downloading then center=download.center end
    if not center then
        -- A resize may move the active control into the overflow panel.
        for _,item in ipairs(overflow) do
            if item.menu==menu then center=tools[1].center end
        end
    end
    local function panel(w,ph)
        local x = math.max(6,math.min(width-w-6,center-w/2))
        -- On short windows let the panel cover the seek strip, never the status row.
        local top = math.min(814-ph,math.max(804-ph,904-height))
        if p.showStats=="true" and (menu=="speed" or menu=="quality" or menu=="brightness") then
            local scale=overlay_scale(width,height,p,statsWidth,statsHeight)
            local edge=width-10-statsWidth*scale
            local left=p.showMediaInfo=="true" and 10+400*overlay_scale(width,height,p,400,1) or 0
            if height-900+top < 6+statsHeight*scale and edge-left >= w+20 then
                x=math.min(x,edge-w-10)
            end
        end
        c.rect(x,top+3,w,ph,"#000000",.23,false,11)
        c.rect(x,top,w,ph,"#0D172B",.97,false,11)
        c.rect(x,top,w,ph,"textSecondary",.16,true,11)
        return x,top
    end
    local function close() state.set("playbackMenu","") end
    local function inside(x,top,w,ph)
        local my = mouse.y-height+900
        return mouse.x>=x and mouse.x<=x+w and my>=top and my<=top+ph
    end
    -- A button action is dispatched after layout, so a new menu can replace
    -- this one on the same click. Keep slider drags inside their panel alive.
    if mouse.clicked then close() end
    if not center then close(); return end
    if menu=="brightness" then
        local len=math.max(32,math.min(114,height-156))
        local x,top=panel(64,len+50)
        if mouse.clicked and inside(x,top,64,len+50) then state.set("playbackMenu",menu) end
        local value=math.max(.25,math.min(2,tonumber(p.brightness) or 1))
        local fill=(value-.25)/1.75*len
        c.rect(x+30,top+16,4,len,"linePrimary",.7,false,2)
        c.rect(x+30,top+16+len-fill,4,fill,"accentPrimary",1,false,2)
        c.dot(x+32,top+16+len-fill,5,"textPrimary")
        c.add("slider",x+12,top+16,40,len,{id="playerBrightness",value=value,min=.25,max=2,vertical=true,invisible=true})
        c.text(string.format("%d%%",math.floor(value*100+.5)),x,top+len+39,64,16,"textPrimary","center")
    elseif menu=="download" then
        local w=math.min(308,width-12)
        local x,top=panel(w,94)
        if mouse.clicked and inside(x,top,w,94) then state.set("playbackMenu",menu) end
        downloadStatus(x+10,top+3,w-20)
        c.text(p.downloadRate,x+12,top+52,w-24,12,"textPrimary")
        c.text(p.downloadDetail,x+12,top+69,w-24,12,"textSecondary")
        local chain="D:"..(p.downloadDecoder or "").."  E:"..(p.downloadEncoder or "").."  ZC:"..(p.downloadZeroCopy or "")
        c.text(chain,x+12,top+86,w-24,11,"textSecondary")
    elseif menu=="more" then
        local cols=math.max(1,math.min(5,math.floor((width-28)/44)))
        local rows=math.ceil(#overflow/cols)
        local w=math.min(width-12,math.max(slider.hidden and 200 or 0,math.min(cols,#overflow)*44)+16)
        local barH=slider.hidden and (height<200 and 28 or 36) or 0
        local inset=height<214 and 2 or 7
        local pitch=math.max(30,math.min(42,math.floor((height-88-barH-2*inset)/rows)))
        local x,top=panel(w,rows*pitch+barH+2*inset)
        for i,item in ipairs(overflow) do
            button(item,x+8+((i-1)%cols)*44,top+inset+math.floor((i-1)/cols)*pitch,44,math.min(h,pitch-1))
        end
        if slider.hidden then
            local barY=top+rows*pitch+inset
            if mouse.clicked and inside(x,barY,w,barH) then state.set("playbackMenu",menu) end
            volumeBar(x+10,barY+(barH-36)/2,w-20)
        end
    elseif menu=="quality" or menu=="speed" then
        local options={}
        if menu=="quality" then
            for _,q in ipairs(qualities) do
                options[#options+1]={label=q.label,active=q.label==p.quality,action="setQuality",payload={index=q.index}}
            end
        else
            for _,v in ipairs({16,8,4,2,1.5,1.25,1,.75,.5}) do
                if v<=(tonumber(p.maxSpeed) or 1) then
                    options[#options+1]={label=string.format("%g×",v),active=math.abs(v-speed)<.01,action="setSpeed",payload={value=tostring(v)}}
                end
            end
        end
        local rows=math.max(1,math.min(#options,math.floor((height-116)/32)))
        local cols=math.ceil(#options/rows)
        -- Fill speed rows left to right so slower rates stay below faster ones
        -- even when the window is too short for a single column.
        if menu=="speed" and cols>1 then rows=math.ceil(#options/cols) end
        local colW=math.min(menu=="quality" and 152 or 88,(width-24)/cols)
        local x,top=panel(colW*cols+12,rows*32+12)
        for i,opt in ipairs(options) do
            local col,row=math.floor((i-1)/rows),(i-1)%rows
            if menu=="speed" then col,row=(i-1)%cols,math.floor((i-1)/cols) end
            local ox=x+6+col*colW
            local oy=top+6+row*32
            if opt.active then
                c.rect(ox,oy,colW,31,"accentPrimary",.10,false,6)
                c.line(ox+8,oy+16,ox+12,oy+20,"accentPrimary",2)
                c.line(ox+12,oy+20,ox+20,oy+11,"accentPrimary",2)
            end
            c.add("button",ox+2,oy,colW-4,31,{text=opt.label,action=opt.action,payload=opt.payload,
                checked=opt.active,flat=true,size=17,ellipsis=true})
        end
    end
end

-- Scale the large overlay panels independently of the playback dock.
local function player_scale(width, height)
    return math.min(1, width/1440, height/900)
end

-- Paired overlays keep a clear gap even on narrow windows.
local function overlay(width,height,p,W,H,right,title,status,action)
    local s=overlay_scale(width,height,p,W,H)
    local function S(v) return v*s end
    local x0=right and width-10-S(W) or 10
    local c=canvas(width,height,function(x) return x0+S(x) end,function(y) return 6+S(y) end,S)
    local text,muted="textPrimary","#B8CAE3"
    local function label(str,x,y,w,size,color,align)
        c.add("text",x,y-12,w,24,{content=str,size=S(size),color=color or text,
            textAlign=align or "left",ellipsis=true})
    end
    c.rect(0,0,W,H,"#070D22",.96,false,6)
    c.rect(0,0,W,43,"bgPanelRaised",1,false,6)
    c.rect(0,0,W,H,right and "accentSecondary" or "accentPrimary",1,true,6,2)
    c.rail(1,43,W-2,"panelHeader",1.5)
    label(ui.tr(title),18,22,210,20)
    label(status,230,22,W-276,15,"accentPrimary","right")
    c.line(W-31,17,W-21,27,muted,1.6); c.line(W-31,27,W-21,17,muted,1.6)
    c.hit(action,nil,W-43,5,36,34)
    return c,label
end

local function media_panel(width,height,p)
    local info=(ui.getData("mediaInfo") or {})[1] or {}
    local function n(key) return tonumber(info[key]) or 0 end
    local function present(v) return v and v~="" end
    local function join(a,b)
        if not present(a) then return b end
        return present(b) and a.." · "..b or a
    end
    local function rate(bps)
        if bps>=1000000 then return string.format("%.2f Mbps",bps/1000000) end
        if bps>0 then return string.format("%.0f kbps",bps/1000) end
    end
    local function bytes(b)
        if b>=1e9 then return string.format("%.2f GB",b/1e9) end
        if b>=1e6 then return string.format("%.1f MB",b/1e6) end
        if b>0 then return string.format("%.1f KB",b/1e3) end
    end
    local function codec(name,profile)
        local names={h264="H.264",hevc="HEVC",h265="HEVC"}
        return join(names[name] or string.upper(name or ""),profile)
    end
    local format=info.format or ""
    if format:find("mp4",1,true) then
        local brand=(info.brand or ""):match("^%S+")
        format=({qt="MOV",M4A="M4A",M4V="M4V"})[brand] or (brand and "MP4" or "MOV / MP4")
    elseif format=="matroska,webm" then
        format=(info.title or ""):lower():match("%.webm$") and "WebM" or "Matroska"
    else
        format=string.upper(format:match("^[^,]+") or "")
    end

    -- Measure only populated rows. A section uses the same header and icon
    -- whether its source is a local container or an independent DASH stream.
    local rows,H={},85
    local function row(key,value,key2,value2)
        if not present(value) then key,value,key2,value2=key2,value2,nil,nil end
        if not present(value) then return end
        rows[#rows+1]={key=key,value=value,key2=key2,value2=value2,y=H+5}
        H=H+25
    end
    local function section(video,key,value)
        rows[#rows+1]={video=video,key=key,value=value or "",y=H+16}
        H=H+38
    end
    local duration=tonumber(p.duration) or 0
    local web=present(info.platform) or present(info.uploader)
    if web then
        row("Uploader",info.uploader,"Published",info.uploadDate)
        row("Views",n("views")>=0 and info.views,"Quality",p.quality)
    end
    if n("width")==0 then
        row("Artist",info.artist)
        row("Album",info.album)
    end
    row("Duration",duration>0 and format_clock(duration),"File size",bytes(n("fileSize")))
    row("Total rate",rate(n("bitrate")),"Sub tracks",n("subtitles")>0 and info.subtitles)
    if n("width")>0 or present(info.videoCodec) then
        local name=codec(info.videoCodec,info.videoProfile)
        if (info.videoCodec=="h264" or info.videoCodec=="hevc") and present(info.level) then
            name=name.."  L"..info.level
        end
        section(true,"Video",name)
        local size=n("width")>0 and info.width.." × "..info.height
        row("Resolution",size,"Aspect",info.aspect)
        row("Frame rate",n("fps")>0 and string.format("%.2f fps",n("fps")),"Bitrate",rate(n("videoRate")))
        local frames=n("frames")>0 and (info.estimatedFrames=="true" and "~" or "")..info.frames
        local gop=n("gop")>0 and n("fps")>0 and string.format("%d (%.2f s)",n("gop"),n("gop")/n("fps"))
        row("GOP",gop,"Frames",frames)
        row("Pixel format",info.pixels,"Bit depth",n("depth")>0 and info.depth.." bit")
        local range=({pc=ui.tr("Full"),tv=ui.tr("Limited")})[info.range]
        local colors={bt709="BT.709",bt2020="BT.2020",bt2020nc="BT.2020 NCL",bt2020c="BT.2020 CL",
            smpte2084="PQ",["arib-std-b67"]="HLG",["iec61966-2-1"]="sRGB"}
        row("Matrix",colors[info.matrix] or info.matrix,"Range",range)
        row("Primaries",colors[info.primaries] or info.primaries,
            "Transfer",colors[info.transfer] or info.transfer)
    end
    if n("audioCount")>0 then
        local track=n("audioNumber")>0 and info.audioNumber.." / "..info.audioCount or ""
        section(false,"Audio",join(track,codec(info.audioCodec,info.audioProfile)))
        local sample=n("sampleRate")>0 and string.format("%g kHz",n("sampleRate")/1000)
        row("Sample rate",sample,"Bitrate",rate(n("audioRate")))
        local layout=({mono=ui.tr("Mono"),stereo=ui.tr("Stereo")})[info.channelLayout] or info.channelLayout
        local channels=n("channels")>0 and info.channels or ""
        if present(layout) and layout~=channels.." channels" then channels=join(channels,layout) end
        row("Channels",channels,"Samples",info.sampleFormat)
        local lang=(info.language or ""):lower()
        local names={zho="Chinese",chi="Chinese",zh="Chinese",eng="English",en="English",
            jpn="Japanese",ja="Japanese",kor="Korean",ko="Korean"}
        row("Language",names[lang] and ui.tr(names[lang]) or (lang~="und" and lang))
    end
    local W=400
    local status=join(info.platform,format)
    local c,label=overlay(width,height,p,W,H+8,false,"Media information",status or "","toggleMediaInfo")
    local muted,accent="#B8CAE3","accentPrimary"
    local title=present(info.title) and info.title or ui.tr("Network stream")
    label(title,18,65,W-36,18)
    local function field(key,value,x,y,w)
        label(ui.tr(key),x,y,79,15,muted)
        label(value,x+78,y,w-78,16,nil,"right")
    end
    for _,r in ipairs(rows) do
        local y=r.y
        if r.video~=nil then
            c.rect(18,y-19,W-36,1,"accentSecondary",.4,false,0)
            if r.video then
                c.rect(19,y-7,18,13,accent,1,true,2,1.6)
                c.line(24,y+9,32,y+9,accent,1.6)
            else
                for i,h in ipairs({3,6,9,5,2}) do
                    local x=16+i*4
                    c.line(x,y-h,x,y+h,accent,1.9)
                end
            end
            label(ui.tr(r.key),47,y,85,18,accent)
            label(r.value,132,y,W-150,17,nil,"right")
        elseif present(r.value2) then
            field(r.key,r.value,18,y,180)
            field(r.key2,r.value2,214,y,168)
        else
            field(r.key,r.value,18,y,W-36)
        end
    end
    return c.finish()
end

-- The graph is the host's network traffic. Media throughput counts only
-- this player's reads, so cached playback can legitimately show zero.
local function stats_panel(width,height,p,stats)
    local history=ui.getData("networkHistory") or {}
    local W,H=statsWidth,statsHeight
    local stateKey=p.state=="playing" and "Playing" or p.state=="paused" and "Paused" or "Stopped"
    local c,label=overlay(width,height,p,W,H,true,"Playback statistics",ui.tr(stateKey),"toggleStats")
    local text,muted="textPrimary","#B8CAE3"
    local orange,blue="#FFAA28","#3295FF"
    local function divider(y) c.rect(18,y,W-36,1,"accentSecondary",.35,false,0) end
    local function speed(bytes)
        if not bytes or bytes<0 then return "--","KB/s" end
        local rate,unit=bytes/1000,"KB/s"
        if rate>=1000 then rate,unit=rate/1000,"MB/s" end
        if rate>=1000 then rate,unit=rate/1000,"GB/s" end
        return string.format(rate<10 and "%.2f" or "%.1f",rate),unit
    end
    local function metric(y,name,value,unit,color)
        label(ui.tr(name),47,y,116,17,muted)
        label(value,164,y,105,21,color,"right")
        label(unit,277,y,65,16,muted,"right")
    end
    label(ui.tr("System network"),18,61,174,16,muted)
    label(ui.tr("30 s · Log scale"),196,61,146,14,muted,"right")
    -- Both directions use bytes/s. log(1 + KB/s) keeps zero on the baseline
    -- and leaves room for smaller transfers after a burst of buffered video.
    local peak=0
    for _,v in ipairs(history) do
        peak=math.max(peak,tonumber(v.up) or 0,tonumber(v.down) or 0)
    end
    local left,right,top,bottom=96,341,86,145
    local ceiling=math.max(10000,peak)
    local span=math.log(1+ceiling/1000)
    local function graphY(bytes)
        return bottom-(bottom-top)*math.log(1+bytes/1000)/span
    end
    local function tick(bytes,caption,offset)
        local y=graphY(bytes)
        label(caption,14,y+(offset or 0),left-22,13,muted,"right")
        c.rect(left,y,right-left,1,"lineSubtle",1,false,0)
    end
    -- On idle links the minimum axis range is not an observed peak.
    local value,unit=speed(ceiling)
    label(ui.tr(ceiling==peak and "Peak" or "Axis limit"),14,top-7,left-22,12,muted,"right")
    tick(ceiling,value.." "..unit,7)
    -- Snap the middle guide to a round rate, then place it on the same scale as the samples.
    local midKB=math.sqrt(1+ceiling/1000)-1
    local step=10^math.floor(math.log(midKB,10))
    midKB=math.floor(midKB/step+.5)*step
    tick(midKB*1000,midKB>=1000 and string.format("%.0f MB/s",midKB/1000)
        or string.format("%.0f KB/s",midKB))
    tick(0,"0")
    local function graph(key,color)
        local px,py
        for i,v in ipairs(history) do
            local rate=tonumber(v[key])
            local x=right-(#history-i)*(right-left)/29
            if rate and rate>=0 then
                local y=graphY(rate)
                if px then c.line(px,py,x,y,color,2.3) end
                px,py=x,y
                if i==#history then c.dot(x,y,2.6,color) end
            else
                px,py=nil,nil
            end
        end
    end
    graph("up",orange); graph("down",blue)
    local latest=history[#history] or {}
    local function arrow(y,dir,color)
        c.line(27,y-8,27,y+8,color,2)
        c.line(20,y,27,y+dir*7,color,2); c.line(27,y+dir*7,34,y,color,2)
    end
    arrow(166,-1,orange); arrow(193,1,blue)
    local up,upUnit=speed(tonumber(latest.up))
    local down,downUnit=speed(tonumber(latest.down))
    metric(166,"Upload now",up,upUnit,orange)
    metric(193,"Receive now",down,downUnit,blue)
    divider(212)
    label("FluxPlayer",18,231,145,16,muted)
    label(ui.tr("100% = 1 core"),164,231,178,14,muted,"right")
    -- Memory chip and CPU activity, aligned with the transfer arrows.
    c.rect(20,249,14,14,text,1,true,3,1.6)
    c.rect(24,253,6,6,text,1,true,1,1.4)
    for i=-1,1 do
        local a=27+i*4
        c.line(a,246,a,249,text,1.5); c.line(a,263,a,266,text,1.5)
        c.line(17,256+i*4,20,256+i*4,text,1.5); c.line(34,256+i*4,37,256+i*4,text,1.5)
    end
    c.line(17,283,22,283,text,1.8); c.line(22,283,25,275,text,1.8)
    c.line(25,275,30,291,text,1.8); c.line(30,291,33,283,text,1.8); c.line(33,283,37,283,text,1.8)
    local memory,cpu=tonumber(stats.memory) or -1,tonumber(stats.cpu) or -1
    metric(256,"Memory (RSS)",memory>=0 and string.format("%.1f",memory/1000000) or "--","MB",text)
    metric(283,"CPU",cpu>=0 and string.format("%.1f",cpu) or "--","%",text)
    divider(302)
    -- The entire machine, independent of the current playback path.
    label(ui.tr("System media engines"),18,321,218,16,muted)
    label(ui.tr("Active time"),239,321,103,14,muted,"right")
    local function engine(x,key,value,color)
        local percent=tonumber(value) or -1
        label(ui.tr(key),x,345,79,16,muted)
        label(percent>=0 and string.format("%.1f%%",percent) or "--",
            x+78,345,74,18,percent>=0 and color or muted,"right")
        c.rect(x,360,152,5,"lineSubtle",1,false,2.5)
        if percent>0 then c.rect(x,360,152*math.min(1,percent/100),5,color,1,false,2.5) end
    end
    engine(18,"Decode",stats.decodeActivity,"accentPrimary")
    engine(190,"Encode",stats.encodeActivity,"#BF86FF")
    divider(378)
    local function pair(y,key,val,x)
        x=x or 18
        local w=x==18 and 158 or 144
        label(ui.tr(key),x,y,68,15,muted)
        label(val,x+66,y,w-66,15,text,"right")
    end
    local rate,unit=speed(tonumber(stats.mediaRate))
    local media=p.network=="true" and (rate.." "..unit) or ui.tr("Local file")
    pair(397,stats.estimated=="true" and "Est. input" or "Media I/O",media)
    pair(397,"Buffered",string.format("%.1f s",(tonumber(p.duration) or 0)*(tonumber(p.bufferedRatio) or 0)),188)
    pair(419,"FPS",string.format("%.1f",tonumber(stats.fps) or 0))
    pair(419,"Dropped",stats.dropped or "0",188)
    pair(441,"Bitrate",string.format("%.2f Mbps",tonumber(stats.bitrate) or 0))
    pair(441,"Queue V/A",(stats.videoQueue or "0").." / "..(stats.audioQueue or "0"),188)
    divider(460)
    local function detail(y,key,value)
        label(ui.tr(key),18,y,90,15,muted)
        label(value,112,y,230,15,text,"right")
    end
    local ready = stats.framePresented=="true"
    local decoder = stats.hardware=="true" and stats.backend
        or ui.tr(stats.decodeFallback=="true" and "Software (fallback)" or "Software decode")
    detail(480,"Decoder",ready and decoder or "--")
    detail(507,"Device",ready and stats.device or "--")
    detail(534,"Zero-copy",ui.tr(stats.zeroCopy=="true" and "Active" or "Inactive"))
    detail(561,"Path",stats.zeroCopy=="true" and stats.path or "--")
    return c.finish()
end

local function playback_layers(width,height,p,stats)
    local layers={layout="absolute",width=width,height=height}
    if height>100 and width>30 then
        if p.showMediaInfo=="true" then layers[#layers+1]=media_panel(width,height,p) end
        if p.showStats=="true" then layers[#layers+1]=stats_panel(width,height,p,stats) end
    end
    return layers
end

local function render_player()
    local width, height = ui.getWindowSize()
    local function identity(v) return v end
    local c = canvas(width,height,identity,function(y) return height-900+y end,identity)
    local p = (ui.getData("player") or {})[1] or {}
    local stats = (ui.getData("statistics") or {})[1] or {}
    local n = function(v) return tonumber(v) or 0 end
    -- Keep a wide grab area around the thin seek track.
    local dockW = width
    c.rect(0, 812, dockW, 88, "#070D22", 0.92, false, 0)
    c.rail(0, 813, dockW, "dockEdge", 2)
    local inlineBadges = width>=1100
    local timeW = width>=520 and 194 or (width>=310 and 128 or 112)
    local timeY = inlineBadges and 821 or 835
    local seekY = inlineBadges and 831 or 825
    local seekX = inlineBadges and 8 or 8+badgeWidth+12
    local seekW = math.max(1,dockW-seekX-(inlineBadges and timeW+16 or 8))
    if not inlineBadges then
        pipeline_badges(c,stats,8,818)
    end
    local progress = math.max(0, math.min(1, n(p.progress)))
    local preview = tonumber(p.seekPreviewProgress) or -1
    local ratio = n(p.seekPreviewRatio)
    if preview >= 0 and ratio > 0 then
        local pw = math.min(240, 135*ratio, dockW-16)
        local px = math.max(8, math.min(dockW-pw-8, seekX+seekW*preview-pw/2))
        c.add("image", px, 792-pw/ratio, pw, pw/ratio, {path="texture:seekPreview"})
        if p.seekPreviewFallback=="true" then
            local w = math.min(180, dockW-16)
            local x = math.max(8, math.min(dockW-w-8, px+(pw-w)/2))
            c.rect(x,772,w,20,"bgPanel",.94,false,4)
            c.add("text",x,772,w,20,{content=ui.tr("Preview: software fallback"),
                size=12,color="stateWarning",textAlign="center"})
        end
    end
    c.rect(seekX, seekY-3, seekW, 6, "lineSubtle", 1, false, 3)
    for _, range in ipairs(ui.getData("cachedRanges") or {}) do
        local left = math.max(progress, tonumber(range.startRatio) or 1)
        local right = math.min(1, tonumber(range.endRatio) or 0)
        if right > left and seekW > 0 then
            c.rect(seekX+seekW*left, seekY-3, seekW*(right-left), 6, "textSecondary", .32, false, 3)
        end
    end
    local buffered = n(p.bufferedRatio)
    if buffered > 0 and progress < 1 then
        -- 短缓存也要露出播放头（半径 5）。
        local cachedW = math.min(seekW*(1-progress), math.max(8, seekW*buffered))
        c.rect(seekX+seekW*progress, seekY-3, cachedW, 6, "textSecondary", .48, false, 3)
    end
    c.add("rectGradient", seekX, seekY-3, seekW*progress, 6, { colorTop = "accentPrimary", colorBottom = "accentSecondary", direction = "horizontal" })
    c.dot(seekX+seekW*progress, seekY, inlineBadges and 12 or 10, "accentPrimary", 0.08)
    c.dot(seekX+seekW*progress, seekY, 8, "accentPrimary", 0.22)
    c.dot(seekX+seekW*progress, seekY, 5, "accentPrimary")
    if preview >= 0 then
        local px = seekX+seekW*preview
        c.rect(px-1, seekY-10, 2, 20, "#FFFFFF", 1, false, 0)
        c.add("text", math.max(0, math.min(dockW-96, px-48)), 796, 96, 16, {
            content = format_clock(preview*n(p.duration)), size = 12, baseline = 12,
            font = "mono", color = "textPrimary", textAlign = "center" })
    end
    local open = state.get("playbackMenu")
    if height>=236 or (open~="more" and open~="download") then
        local grab = inlineBadges and 13 or 10
        c.add("slider", seekX, seekY-grab, seekW, 2*grab, { id = "playerSeek", value = progress, min = 0, max = 1, invisible = true })
    end
    c.add("text", dockW-timeW-8, timeY, timeW, 20, {
        content = (p.seeking == "true" and width>=520 and ui.tr("Seeking...").." " or "")..format_clock(p.current).." / "..format_clock(p.duration),
        size = p.seeking~="true" and width>=520 and 15 or 12, font = "mono", color = "textPrimary", textAlign = "right" })
    playback_tools(c,p,stats,width,height,inlineBadges)
    local layers=playback_layers(width,height,p,stats)
    layers[#layers+1]=c.finish()
    return ui.container(layers)
end


skin.surfaces.subtitle.render = function()
    local width,height=ui.getWindowSize()
    local data=(ui.getData("subtitle") or {})[1] or {}
    local s=player_scale(width,height)
    local c=canvas(width,height,function(x) return (width-1440*s)/2+x*s end,
        function(y) return height-(900-y)*s end,function(v) return v*s end)
    if (data.text or "")~="" then
        local fontScale=math.max(0.5,math.min(4,tonumber(data.fontScale) or 1.4))
        local fontSize=15*fontScale
        local boxHeight=fontSize*1.25+10
        local boxWidth=math.min(1320,math.max(614,614*fontScale))
        local x=(1440-boxWidth)/2
        local bottom=data.controlsVisible=="true" and 900-100/s or 878
        local y=bottom-boxHeight-(tonumber(data.bottomOffset) or 0)
        c.rect(x,y,boxWidth,boxHeight,"bgVoid",0.55)
        c.text(data.text,x,y+5+fontSize,boxWidth,fontSize,"textPrimary","center")
    end
    return c.finish()
end
-- Toast：右上角通知。落位、尺寸与滑入偏移都由 C++ 侧同一套常量算出随数据下发，
-- 皮肤只决定外观（类型配色、色条、字号），换肤因此不会让动画曲线走样。
skin.surfaces.toast.render = function()
    local width,height=ui.getWindowSize()
    local rows=ui.getData("toasts") or {}
    local s=player_scale(width,height)
    local n=function(v) return tonumber(v) or 0 end
    local cfg=skin.surfaces.toast
    local c=canvas(width,height,function(x) return x end,function(y) return y end,
        function(v) return v end)
    local toastW=cfg.width*s
    local toastH=cfg.height*s
    local typeColor={ info="accentSecondary", success="stateSuccess",
                      warning="stateWarning", error="stateError" }
    local y=cfg.marginTop*s
    for _,t in ipairs(rows) do
        local a=math.max(0,math.min(1,n(t.alpha)))
        local role=typeColor[t.type] or "accentSecondary"
        local x=width-toastW-cfg.marginRight*s+n(t.slide)
        c.rect(x,y,toastW,toastH,"bgPanel",cfg.panelAlpha*a,false,8)
        c.rect(x,y,toastW,toastH,role,cfg.borderAlpha*a,true,8,1)
        -- 左侧类型色条：扫视时一眼可辨，不必读文字
        c.rect(x,y,cfg.accentBarWidth,toastH,role,a,false,8)
        c.text(t.icon or "",x+15,y+28,52,13,role)
        c.text(t.title or "",x+70,y+28,toastW-85,13,"textPrimary")
        local ty=y+48
        if (t.content or "")~="" then
            c.text(t.content,x+15,ty+8,toastW-30,12,"textPrimary"); ty=ty+18
        end
        if (t.detail or "")~="" then
            c.text(t.detail,x+15,ty+8,toastW-30,11,"textMuted")
        end
        y=y+toastH+cfg.spacing*s
    end
    return c.finish()
end

-- Settings use logical pixels. Each scrolling viewport has its own local canvas.
local groups={
    {"Basics","general","appearance"},
    {"Media","playback","picture","subtitle","danmaku"},
    {"Tools","capture","panels"},
    {"Advanced","proxy","logging"}
}
local pages={
    general={"General","Startup window geometry and control visibility."},
    appearance={"Appearance","Change the shell without interrupting playback."},
    playback={"Playback","Playback behaviour, audio level and hardware decoding."},
    picture={"Picture","Aspect ratio, deband dither and the quality preset."},
    subtitle={"Subtitles","Subtitle decoding, font scale and custom font path."},
    danmaku={"Danmaku","Use the player button or press D to toggle danmaku."},
    capture={"Capture","Recording directory and screenshot options."},
    panels={"Info panels","Toggle the media info and statistics overlays."},
    proxy={"Proxy","Network proxy used when opening streaming sources."},
    logging={"Logging","Diagnostics controls remain available while media keeps playing."}
}
local cyan,violet,white,muted="accentPrimary","#B599FF","textPrimary","#A2B6D3"
local function identity(v) return v end
local function label(c,str,x,mid,w,size,ink,align,font)
    c.add("text",x,mid-size*.66,w,size*1.32,{content=str,size=size,color=ink or white,
        textAlign=align or "left",font=font or "body",ellipsis=true})
end
local function action(c,name,payload,x,y,w,h,caption,ink)
    ink=ink or cyan
    c.rect(x,y,w,h,ink,.07,false,6)
    c.rect(x,y,w,h,ink,.42,true,6)
    label(c,caption,x+3,y+h/2,w-6,15,ink,"center")
    c.hit(name,payload,x,y,w,h)
end

-- Navigation icons share an 18 px grid and stroke weight.
local function navIcon(c,key,x,y,col)
    local function line(x1,y1,x2,y2) c.line(x+x1,y+y1,x+x2,y+y2,col,1.7) end
    local function box(a,b,w,h,r) c.rect(x+a,y+b,w,h,col,1,true,r or 2,1.6) end
    local function dot(a,b,r) c.dot(x+a,y+b,r,col) end
    if key=="general" then
        for i,z in ipairs({5,13,7}) do
            local h=i*6-3; line(0,h,z-2,h);line(z+2,h,18,h);box(z-2,h-2,4,4,2)
        end
    elseif key=="appearance" then
        box(1,1,16,16,8);line(9,1,9,17)
        for i=1,3 do line(9+i*2,2+i,9+i*2,16-i) end
    elseif key=="playback" then
        box(0,0,18,18,9);line(7,5,13,9);line(13,9,7,13);line(7,13,7,5)
    elseif key=="picture" then
        box(0,2,18,14);dot(5,6,1.4);line(1,14,6,10);line(6,10,9,12);line(9,12,14,7);line(14,7,18,11)
    elseif key=="subtitle" then
        box(0,2,18,14);line(3,8,6,8);line(8,8,15,8);line(3,12,10,12);line(12,12,15,12)
    elseif key=="danmaku" then
        box(0,4,18,13,3);line(5,0,9,4);line(9,4,13,0);line(4,9,14,9);line(4,13,10,13)
    elseif key=="capture" then
        box(0,4,18,13,3);box(6,7,6,6,3);line(5,4,7,1);line(7,1,11,1);line(11,1,13,4)
    elseif key=="panels" then
        box(0,1,18,16);line(6,1,6,17);line(6,7,18,7)
    elseif key=="proxy" then
        box(0,0,18,18,9);box(5,0,8,18,4);line(0,9,18,9)
    elseif key=="logging" then
        box(2,0,14,18);line(5,5,13,5);line(5,9,13,9);line(5,13,10,13)
    end
end

-- Wheel and drag positions are tracked separately for each page.
local function viewportScroll(c,key,x,y,w,h,total,input,draw)
    local limit=math.max(0,total-h)
    local pos=math.min(limit,tonumber(state.get(key)) or 0)
    local thumb=math.min(h,math.max(26,h*h/math.max(1,total)))
    local over=input.x>=x and input.x<x+w and input.y>=y and input.y<y+h
    if limit>0 then
        if over and input.wheel~=0 then pos=pos-(input.wheel or 0)*38 end
        if over and input.clicked and input.x>x+w-11 then
            local d=input.y-y-pos*(h-thumb)/limit
            state.set("dragRegion",key)
            state.set("dragGrab",tostring((d>=0 and d<thumb) and d or thumb/2))
        end
        if input.down and state.get("dragRegion")==key then
            pos=(input.y-y-(tonumber(state.get("dragGrab")) or 0))*limit/math.max(1,h-thumb)
        end
        pos=math.floor(math.max(0,math.min(limit,pos))+.5)
        c.rect(x+w-6,y,3,h,"lineSubtle",.8,false,2)
        c.rect(x+w-7,y+pos*(h-thumb)/limit,5,thumb,over and cyan or "#5374A4",.85,false,3)
    end
    state.set(key,tostring(pos))
    local layer=canvas(w,h,identity,function(v) return v-pos end,identity)
    draw(layer,pos)
    c.add("scroll",x,y,w,h,{id=key,contentHeight=total,layer.finish()})
end

-- Home: 1440 × 900 reference layout in mockup_home.svg. Shared helpers below
-- use logical pixels, including the independent history and compact media scroll areas.
local function over(m,x,y,w,h)
    return m.x>=x and m.x<x+w and m.y>=y and m.y<y+h
end

local function glyph(c,x,y,s,col)
    return function(...)
        local points={...}
        for i=3,#points,2 do
            c.line(x+points[i-2]*s,y+points[i-1]*s,x+points[i]*s,y+points[i+1]*s,col,math.max(1.3,2*math.abs(s)))
        end
    end
end

local function toolIcon(c,icon,x,y,d,ink)
    c.add("button",x-d/2,y-d/2,d,d,{text="",icon=icon,theme=ink,checked=true})
end

local function shell(c,x,y,w,h,s,history,gradient)
    local inset,cut=10*s,29*s
    local accent=history and "#BA72FF" or "#00DDFF"
    local stroke=math.max(1.4,2*s)
    c.add("gradientPanel",x,y,w,h,{color="#091329",gradient=gradient or (history and "homeVioletBorder" or "homeCyanBorder"),
        cut=cut,thickness=stroke,glow=.44})
    c.add("panel",x+inset,y+inset,w-2*inset,h-2*inset,{fill=false,cut=23*s,thickness=1,
        border=history and "#3E3266" or "#154269"})
    for _,sign in ipairs({1,-1}) do
        local a=(sign==1 and x or x+w)+sign*inset
        local b=(sign==1 and y or y+h)+sign*inset
        glyph(c,a,b,sign*s,gradient and sign<0 and violet or accent)(0,77,0,23,23,0,129,0)
    end
end

local function wordmark(c,cx,logoY,d)
    c.add("image",cx-d/2,logoY-d/2,d,d,{path=ui.getAssetPath("logo.png"),rounding=.28*d})
    local function letters(word,first)
        for i=1,#word do
            c.add("text",first+(i-1)*d*.345,logoY-d*.4,d*.345,d*.8,
                {content=word:sub(i,i),color=white,textAlign="center",font="display",size=d*.61})
        end
    end
    letters("FLUX",cx-d*2.18)
    letters("PLAYER",cx+d*.8)
end

local function brand(c,width,height,s,left,right,top,input,small)
    local cx=width/2
    c.add("radialGradient",0,0,width,height,{cx=.42,cy=.22,radiusRatio=.65,
        colorCenter="#09213B",colorMiddle="#070F24",colorOuter="#030511",middleStop=.54})
    c.rail(0,1,width,"homeRail",2)
    c.rail(0,height-2,width,"homeRail",2)
    if not small then
        for _,side in ipairs({1,-1}) do
            local x=side==1 and 0 or width
            local col=side==1 and "#116889" or "#623B98"
            -- Leave the top corners clear when Settings shares the logo row.
            for edge=height<460 and -1 or 1,-1,-2 do
                local base=edge==1 and 0 or height
                local a,b=x+side*27*s,base+edge*28*s
                c.line(a,b+edge*40*s,a,b,col,1.5)
                c.line(a,b,a+side*72*s,b,col,1.5)
                c.line(a+side*72*s,b,a+side*89*s,b+edge*17*s,col,1.5)
                c.line(a+side*89*s,b+edge*17*s,a+side*145*s,b+edge*17*s,col,1.5)
                c.line(a,b,a+side*34*s,b,side==1 and cyan or violet,1.5)
            end
        end
        local ly=height<460 and top/2 or top-88*s
        local ink="#147BA1"
        glyph(c,cx,ly,s,ink)(-441,15,-280,15,-265,0,-215,0)
        glyph(c,cx,ly,s,ink)(-394,25,-271,25,-256,10,-237,10)
        glyph(c,cx,ly,s,"#6942B7")(441,15,330,15,315,0,265,0)
        glyph(c,cx,ly,s,"#6942B7")(394,25,321,25,306,10,287,10)
        c.dot(cx-441*s,ly+15*s,3*s,cyan)
        c.dot(cx+441*s,ly+15*s,3*s,violet)
        if height>=460 then
            local ver="By Amaz1ng · v"..app.version
            label(c,ver,cx-166*s,ly+60*s,332*s,math.max(13,17*s),muted,"center","mono")
            local foot=height-top+116*s
            c.rect(left,foot,cx-241*s-left,1,"#136C8F",.66,false,0)
            c.rect(cx+241*s,foot,right-cx-241*s,1,"#623B98",.66,false,0)
            label(c,"MP4  MKV  MOV  FLV  WebM   /   RTSP  RTMP  HTTP  HLS",cx-255*s,foot,510*s,
                math.max(11,15*s),"#7995BA","center","mono")
        end
    end
    local logoY=(small or height<460) and top/2 or top-88*s
    local d=small and math.min(34,width/9) or 80*s
    wordmark(c,cx,logoY,d)
    local bw=small and 34 or math.max(74,118*s)
    local bh=small and 34 or math.max(29,46*s)
    local x,y=right-bw,(small or height<460) and logoY-bh/2 or top-65*s-bh/2
    local hovered=over(input,x,y,bw,bh)
    c.rect(x,y,bw,bh,hovered and "#102746" or "#0D1A34",1,false,7)
    c.rect(x,y,bw,bh,hovered and cyan or "#384E79",1,true,7)
    toolIcon(c,"settings",x+(small and bw/2 or bw*.25),y+bh/2,math.min(30,bh*.74),"#60E9FF")
    if not small then
        label(c,ui.tr("Settings"),x+bw*.4,y+bh/2,bw*.59,math.max(14,20*s),white,"center")
    end
    c.hit("openSettings",nil,x,y,bw,bh)
end

local function dropZone(c,x,y,w,h,s,hover)
    local radius=math.max(5,11*s)
    c.rect(x,y,w,h,hover and "#0B3352" or "#09223F",1,false,radius)
    local pitch=math.max(12,24*s)
    for i=1,math.floor((w/2-radius)/pitch) do
        for _,side in ipairs({1,-1}) do
            c.rect(x+w/2+side*i*pitch,y+1,1,h-2,"#46C8FA",.09,false,0)
        end
    end
    for i=1,math.floor((h-radius)/pitch) do
        c.rect(x+1,y+i*pitch,w-2,1,"#46C8FA",.08,false,0)
    end
    local border=hover and cyan or "#24DFFF"
    c.rect(x,y,w,h,border,hover and .9 or .23,true,radius,1.4)
    if not hover then
        local function dashes(length,horizontal)
            local count=math.max(1,math.floor(length/math.max(7,13*s)))
            local step=(length-2*radius)/count
            for i=0,count-1 do
                local pos=radius+step*(i+.22)
                for _,side in ipairs({0,1}) do
                    if horizontal then c.rect(x+pos,y+side*h-.5,step*.56,1.4,border,.7,false,0)
                    else c.rect(x+side*w-.5,y+pos,1.4,step*.56,border,.7,false,0) end
                end
            end
        end
        dashes(w,true)
        dashes(h,false)
    end
    local cx,cy=x+w/2,y+h*.33
    local z=math.min(s,h/172)
    local outline=glyph(c,cx,cy,z,"#56EFFF")
    outline(-33,19,-33,-20,-29,-24,-10,-24,-3,-17,25,-17,29,-13,29,-6)
    c.rect(cx-24*z,cy-10*z,46*z,5*z,"#89F6FF",1,false,2*z)
    c.add("rectGradient",cx-27*z,cy-6*z,56*z,30*z,{colorTop="#1BA1C0",colorBottom="#116699",rounding=3*z})
    for i=0,5 do
        c.line(cx+(-26-i)*z,cy+(-5+5*i)*z,cx+(-26-i)*z,cy+5*i*z,"#177DA9",2*z)
        c.line(cx+(35-i)*z,cy+(-5+5*i)*z,cx+(35-i)*z,cy+5*i*z,"#177DA9",2*z)
    end
    outline(-32,20,-26,-4,-22,-7,33,-7,36,-4,29,21,25,25,-28,25,-32,20)
    toolIcon(c,"play",cx+3*z,cy+9*z,22*z,"#C4FDFF")
    label(c,ui.tr("Open local file"),x,y+h*.64,w,math.max(18,33*s),"#38EAFF","center")
    label(c,ui.tr("or drop media here"),x,y+h*.83,w,math.max(13,20*s),muted,"center")
    c.hit("openLocalFile",nil,x,y,w,h)
end
local function hardwareInfo(c,x,y,w,h,s)
    local data=(ui.getData("hardware") or {})[1] or {}
    local compact=w<375
    local font=math.max(13,23*s)
    local title=math.max(17,31*s)
    local cy=y+h*.2
    local z=math.max(.59,s)
    local edge=math.max(1.2,2*s)
    local cx=x+13*z
    c.rect(x,y,w,1,"#263C5E",1,false,0)
    c.rect(cx-10*z,cy-10*z,20*z,20*z,cyan,1,true,3*z,edge)
    c.rect(cx-4*z,cy-4*z,8*z,8*z,cyan,1,true,z,edge)
    for _,i in ipairs({-1,1}) do
        for _,j in ipairs({-1,1}) do
            c.line(cx+i*5*z,cy+j*10*z,cx+i*5*z,cy+j*14*z,cyan,edge)
            c.line(cx+i*10*z,cy+j*5*z,cx+i*14*z,cy+j*5*z,cyan,edge)
        end
    end
    label(c,ui.tr("Hardware info"),x+41*z,cy,w*.55,title,white)
    local tier=ui.tr(data.tierLabel or "Unknown")
    local tierW=(utf8.len(tier) or #tier)*font*(#tier>utf8.len(tier) and .69 or .38)
    local green="#60EAC2"
    for i=0,2 do
        c.rect(x+w-tierW-(32-7*i)*z,cy+(1-5*i)*z,4*z,(7+5*i)*z,green,1,false,z)
    end
    label(c,tier,x+w*.5,cy,w*.5,font,green,"right")
    local stride=w*.523
    local captionW=compact and 51 or math.min(w*.26,106*z)
    local function item(idx,line,name,value,active)
        local left=x+idx*stride
        local mid=y+h*(.43+line*.225)
        local start=left+captionW
        label(c,ui.tr(name),left,mid,captionW-2,font,muted)
        if active~=nil then
            c.dot(start+4*z,mid,4*z,active and green or "#637693")
            start=start+17*z
        end
        label(c,value,start,mid,w-stride-(start-left),font,active==false and muted or white)
    end
    local dec=data.enabled=="enabled"
    local enc=data.encoder and data.encoder~=""
    item(0,0,"GPU",data.gpu or ui.tr("Unknown"))
    item(1,0,"Backend",ui.tr(data.backend or "Unknown"))
    item(0,1,"Decoding",dec and data.decoder or ui.tr("Disabled"),dec)
    item(1,1,"Encoding",enc and data.encoder or ui.tr("Unavailable"),enc)
    local mid=y+h*.88
    local speedX=x+captionW
    local spacing=math.max(71,130*z)
    label(c,ui.tr("Max speed"),x,mid,captionW,font,muted)
    for i,res in ipairs({"1080p","4K"}) do
        local start=speedX+(i-1)*spacing
        local offset=(i==1 and 2.55 or 1.4)*font
        label(c,res,start,mid,offset,font,white)
        local speed=(i==1 and data.speed1080 or data.speed4k) or "-"
        label(c,speed.."×",start+offset,mid,font*2.2,font,i==1 and cyan or violet)
    end
    c.rect(speedX+spacing-14*z,mid-7*z,1,15*z,"#355078",1,false,0)
end

local function mediaPanel(c,x,y,w,h,s,input)
    local z=math.max(.6,s)
    local top=y+h*.089
    local stroke=math.max(1.3,2*s)
    c.rect(x,top-10*z,26*z,20*z,cyan,1,true,4*z,stroke)
    toolIcon(c,"play",x+13*z,top,13*z,cyan)
    label(c,ui.tr("Media source"),x+41*z,top,w-41*z,math.max(17,31*s),white)
    local dropY=y+h*.143
    local dropH=h*.303
    dropZone(c,x,dropY,w,dropH,s,over(input,x,dropY,w,dropH))

    local fieldY=y+h*.477
    local fieldH=math.max(26,h*.089)
    local fieldMid=fieldY+fieldH/2
    local gap=13*z
    local playW=math.max(67,121*s)
    local fieldW=w-gap-playW
    local playX=x+w-playW
    local radius=8*z
    local hover=over(input,x,fieldY,fieldW,fieldH)
    c.rect(x,fieldY,fieldW,fieldH,"#060F22",1,false,radius)
    c.rect(x,fieldY,fieldW,fieldH,hover and cyan or "#35527C",1,true,radius,1.4)
    local link=glyph(c,x+29*z,fieldMid,z,"#79A6CC")
    link(-4,-4,1,-9,5,-10,9,-8,10,-4,9,0,5,4)
    link(4,4,-1,9,-5,10,-9,8,-10,4,-9,0,-5,-4)
    link(-5,5,5,-5)
    local url=state.get("url") or ""
    c.add("input",x+46*z,fieldY+2,fieldW-50*z,fieldH-4,{id="url",stateKey="url",value=url,
        placeholder=ui.tr("Paste a video link or stream URL"),size=math.max(13,20*s),rounding=radius,
        background="#060F22",borderOpacity=0,textColor=white})
    local hot=over(input,playX,fieldY,playW,fieldH)
    c.add("rectGradient",playX,fieldY,playW,fieldH,{colorTop=hot and "#91FAFF" or "#4AF4FF",
        colorBottom=hot and "#1CE0FF" or "#00C9FB",direction="horizontal",rounding=radius})
    toolIcon(c,"play",playX+playW*.27,fieldMid,22*z,"#03182D")
    label(c,ui.tr("Play"),playX+playW*.38,fieldMid,playW*.48,math.max(15,23*s),"#03182D","center")
    c.hit("playUrl",{url=url},playX,fieldY,playW,fieldH)

    local toolY,toolH=y+h*.599,h*.109
    local bw=(w-18*z)/2
    for i,name in ipairs({"Merge / Trim",w<375 and "Upscale video" or "Video super resolution"}) do
        local merge=i==1
        local left=merge and x or x+w-bw
        local hovered=over(input,left,toolY,bw,toolH)
        local color=merge and "#68CAFF" or "#C398FF"
        c.rect(left,toolY,bw,toolH,hovered and "#102746" or (merge and "#0F2241" or "#1B1B40"),1,false,radius)
        c.rect(left,toolY,bw,toolH,hovered and cyan or (merge and "#36588A" or "#594593"),1,true,radius)
        local mid=toolY+toolH/2
        local caption=ui.tr(name)
        local fs=math.max(14,25*s)
        if merge then fs=math.min(fs,(bw-42*z)/7) end
        local textW=math.min(bw-76*z,utf8.len(caption)*fs*(#caption>utf8.len(caption) and .7 or .34))
        local iconX=left+(bw-textW)/2-18*z
        local line=glyph(c,iconX,mid,z,color)
        if merge then
            line(-14,-10,-8,-10,-5,-8,0,-1,3,0,14,0)
            line(-14,10,-8,10,-5,8,0,1,3,0)
            line(9,-5,14,0,9,5)
        else
            line(-13,-5,-13,-12,-6,-12)
            line(6,-12,13,-12,13,-5)
            line(13,5,13,12,6,12)
            line(-6,12,-13,12,-13,5)
            line(0,-9,2,-2,9,0,2,2,0,9,-2,2,-9,0,-2,-2,0,-9)
        end
        label(c,caption,left+38*z,mid,bw-38*z,fs,white,"center")
        c.hit(merge and "openMerge" or "openSuperResolution",nil,left,toolY,bw,toolH)
    end
    hardwareInfo(c,x,y+h*.755,w,h*.302,s)
end

-- History uses a fixed minimum row height so narrow windows scroll instead of shrinking text.
local function renderHistory(c,x,y,w,h,s,history,input)
    local function S(v) return s*v end
    local compact=w<245
    local head=math.max(32,S(55))
    local mid=y+head/2-1
    local titleSize=math.max(17,S(31))
    local itemSize=math.max(13,S(21))
    local accent="#C69AFF"
    local confirm=state.get("clearHistoryPending")=="yes"
    if input.clicked or #history==0 then state.set("clearHistoryPending","") end

    if confirm and #history>0 then
        local bw=math.min(84,(w-12)/2)
        if w>285 then label(c,ui.tr("Clear history?"),x+5,mid,w-2*bw-15,itemSize,white) end
        action(c,"setUiState",{key="clearHistoryPending",value=""},x+w-2*bw-8,mid-13,bw,26,ui.tr("Cancel"),muted)
        action(c,"clearHistory",nil,x+w-bw,mid-13,bw,26,ui.tr(compact and "Clear history?" or "Clear"),"stateError")
    else
        local pad=compact and 3 or math.max(35,53*s)
        if not compact then
            local z=math.max(.68,s)
            local cx=x+11*s+14*z
            c.rect(cx-12*z,mid-12*z,24*z,24*z,accent,1,true,12*z,2*z)
            local hand=glyph(c,cx,mid,z,accent)
            hand(0,-6,0,1,5,4)
            hand(-14,-8,-14,-1,-7,-1)
        end
        local caption=ui.tr("Watch history")
        local captionW=utf8.len(caption)*titleSize*(#caption>utf8.len(caption) and .74 or .36)
        label(c,caption,x+pad,mid,w-pad-57,titleSize,white)
        if not compact then
            label(c,tostring(#history),x+pad+captionW+6,mid,43,itemSize,accent,"left","mono")
        end
        if #history>0 then
            local right=x+w-math.max(6,S(21))
            local hover=input.x>right-72 and input.x<right+4 and input.y>=y and input.y<y+head
            local ink=hover and "stateError" or muted
            label(c,ui.tr("Clear"),right-50,mid,50,itemSize,ink,"right")
            if not compact then
                local dx=right-math.max(40,52*s)
                c.rect(dx-5,mid-4,10,11,ink,1,true,1,1.4)
                c.line(dx-7,mid-5,dx+7,mid-5,ink,1.4)
                c.line(dx-2,mid-8,dx+2,mid-8,ink,1.4)
            end
            c.hit("setUiState",{key="clearHistoryPending",value="yes"},right-64,y,68,head)
        end
    end
    c.rect(x,y+head,w,1,accent,.28,false,0)
    local top=y+head+math.max(4,S(9))
    local listH=h-(top-y)
    if #history==0 then
        navIcon(c,"playback",x+w/2-9,top+listH*.42-9,accent)
        label(c,ui.tr("No history yet"),x,top+listH*.42+26,w,itemSize,muted,"center")
        return
    end
    local rowH=math.min(math.max(92,111*s),listH/math.max(1,math.min(5,math.floor(listH/62))))
    local right=w-math.max(11,23*s)
    local ph=math.floor(math.min(rowH*.78,w*.174))
    local pw=math.floor(ph*16/9)
    local inset=math.max(5,S(11))
    local tx=pw+inset+math.max(7,S(19))
    if not input.down then state.set("dragRegion","") end
    viewportScroll(c,"historyScroll",x,top,w,listH,#history*rowH,input,function(layer,pos)
        for i,e in ipairs(history) do
            local ry=(i-1)*rowH
            if ry+rowH>pos and ry<pos+listH then
                local center=ry+rowH/2
                local py=math.floor(center-ph/2)
                local hover=input.x>=x and input.x<x+right and input.y>=top and input.y<top+listH
                    and math.abs(input.y-top+pos-center)<rowH/2
                if hover then
                    layer.rect(0,ry+1,right,rowH-2,"#1A2449",1,false,7)
                    layer.rect(0,ry+1,right,rowH-2,accent,.48,true,7)
                end
                layer.rect(inset,py,pw,ph,"#142745",1,false,5)
                local hasImage=e.thumbnail and e.thumbnail~=""
                if hasImage then
                    layer.add("image",inset,py,pw,ph,{path=e.thumbnail,rounding=5})
                end
                if hover or not hasImage then
                    local cx=inset+pw/2
                    local cy=center-(compact and 0 or 3)
                    local color=hover and white or "#789BC8"
                    local radius=math.min(ph*.30,math.max(13,19*s))
                    if hover then
                        layer.dot(cx,cy,radius,"bgVoid",.76)
                        layer.rect(cx-radius,cy-radius,radius*2,radius*2,white,.82,true,radius,1)
                    end
                    toolIcon(layer,"play",cx,cy,1.22*radius,color)
                end
                local duration=e.duration or "--:--"
                if not compact and duration~="--:--" then
                    local dw=math.min(pw-4,#duration*itemSize*.5+8)
                    local dh=itemSize+3
                    layer.rect(inset+pw-3-dw,py+ph-dh-5,dw,dh,"bgVoid",.85,false,3)
                    label(layer,duration,inset+pw-3-dw,py+ph-dh/2-5,dw,itemSize-1,white,"center")
                end
                local progress=math.min(1,tonumber(e.progress) or 0)
                if progress>0 then
                    layer.rect(inset+1,py+ph-3,pw-2,3,"#354361",1,false,1)
                    layer.rect(inset+1,py+ph-3,(pw-2)*progress,3,cyan,1,false,1)
                end
                local bili=(e.source or ""):lower()=="bilibili"
                local source=bili and ui.tr("Bilibili") or e.source=="local" and ui.tr("Local video") or
                    (e.source=="stream" and ui.tr("Network stream") or e.source)
                local title=e.title~="" and e.title or e.path
                local space=right-tx-5
                local hasPosition=e.position and e.position~=""
                local offset=math.min(rowH*.245,27*s+3)
                label(layer,title,tx,center-offset,space-(hover and 21 or 0),math.max(16,S(26)),white)
                local shift=0
                if not compact then
                    local z=math.max(.68,s)
                    local ink=bili and "#FF85AE" or muted
                    local line=glyph(layer,tx,center,z,ink)
                    if bili then
                        layer.rect(tx+z,center-5*z,16*z,12*z,ink,1,true,3*z,1.5*z)
                        line(6,-8,9,-5,12,-8)
                        line(6,0,6,2)
                        line(12,0,12,2)
                    else
                        line(1,-6,7,-6,9,-4,17,-4,17,6,1,6,1,-6)
                        line(1,-2,17,-2)
                    end
                    shift=27*z
                end
                label(layer,source,tx+shift,center,space-shift,itemSize,muted)
                local watched=hasPosition and (ui.tr("Watched").." "..e.position) or duration
                label(layer,watched,tx,center+offset,space,itemSize,muted)
                layer.hit("replayHistory",{path=e.path},0,ry,right-(hover and 25 or 0),rowH)
                if hover then
                    local dx,dy=right-13,center-offset
                    local ink=input.x>x+right-26 and "stateError" or white
                    layer.line(dx-5,dy-5,dx+5,dy+5,ink,1.7)
                    layer.line(dx+5,dy-5,dx-5,dy+5,ink,1.7)
                    layer.hit("removeHistory",{id=e.id},right-25,dy-13,25,26)
                end
                if not hover and i<#history then layer.rect(4,ry+rowH-1,right-8,1,"lineSubtle",1,false,0) end
            end
        end
    end)
end

local function render_home()
    local width,height=ui.getWindowSize()
    local input=ui.getInput()
    local c=canvas(width,height,identity,identity,identity)
    if width<240 or height<150 then return c.finish() end
    local small=width<610 or height<350
    local s=math.min(1.6,width/1440,height/900)
    local side=small and 9 or math.max((width-1410*s)/2,(width<820 and 32 or 76)*s)
    local top=small and 46 or (height<460 and 134 or 150)*s
    local bottom=small and 8 or (height<460 and 29 or 72)*s
    local h=math.min(height-top-bottom,math.max(420,820*s))
    if not small then top=top+(height-top-bottom-h)/2 end
    brand(c,width,height,s,side,width-side,top,input,small)
    if not input.down then state.set("dragRegion","") end
    local history=ui.getData("history") or {}
    if small then
        -- One panel at a time; all actions are reachable even at the 320 × 240 minimum.
        local w=width-side*2
        local showHistory=state.get("homeTab")=="history"
        for i,key in ipairs({"media","history"}) do
            local on=(i==2)==showHistory
            local bw=(w-6)/2
            action(c,"setUiState",{key="homeTab",value=key},side+(i-1)*(bw+6),top,bw,28,
                ui.tr(i==1 and "Media source" or "Watch history"),on and cyan or muted)
        end
        local y=top+34
        local remaining=height-bottom-y
        shell(c,side,y,w,remaining,.4,showHistory)
        if showHistory then
            renderHistory(c,side+10,y+7,w-20,remaining-17,.55,history,input)
        else
            local total=math.max(336,math.min(remaining-20,w))
            local scale=math.min(w/690,total/678)
            viewportScroll(c,"mediaScroll",side+9,y+9,w-18,remaining-18,total,input,function(layer,pos)
                mediaPanel(layer,5,0,w-40,total*.9,scale,{x=input.x-side-9,y=input.y-y-9+pos})
            end)
        end
    else
        local gap=40*s
        local leftW=(width-2*side-gap)*690/1248
        local rx=side+leftW+gap
        local rightW=width-side-rx
        local center=top+h/2
        shell(c,side,top,leftW,h,s,false)
        shell(c,rx,top,rightW,h,s,true)
        c.rail(rx-gap,center,gap,"homeRail",2)
        c.dot(rx-gap,center,3*s,"#40AFFF")
        c.dot(rx,center,3*s,"#A670FF")
        mediaPanel(c,side+41*s,top,leftW-82*s,h*608/678,s,input)
        renderHistory(c,rx+30*s,top+27*s,rightW-52*s,h-60*s,s,history,input)
    end
    return c.finish()
end

-- Merge editor and queue share the same three panels (mockup_merge*.svg).
local function mergeTime(seconds,precise)
    local ms=math.max(0,math.floor(seconds*1000+.5))
    local clock=string.format("%02d:%02d",ms//60000,ms//1000%60)
    if precise then return clock..string.format(".%03d",ms%1000) end
    return clock
end

local function mergeIcon(c,x,y,s,col)
    local line=glyph(c,x,y,s,col or cyan)
    line(-15,-10,-9,-10,-6,-9,0,-1,4,0,15,0)
    line(9,-6,15,0,9,6)
    glyph(c,x,y,s,col or violet)(-15,10,-9,10,-6,9,0,2)
end

local function mergeImage(c,src,x,y,w,h,ratio)
    c.rect(x,y,w,h,"#03081A",1,false,6)
    if not src or src=="" then return end
    local pw=math.min(w,h*ratio)
    local ph=pw/ratio
    c.add("image",x+(w-pw)/2,y+(h-ph)/2,pw,ph,{path=src,rounding=5})
end

local function mergeHeader(c,m,x,y,w)
    local s=m.s
    local z=math.max(.65,s)
    if w>=760 then
        for _,side in ipairs({-1,1}) do
            local col=side<0 and "#187DA4" or "#7744BF"
            local line=glyph(c,x+w/2,y,s,col)
            line(side*159,-4,side*216,-4,side*228,8,side*370,8)
            line(side*186,5,side*207,5,side*219,17,side*318,17)
            c.dot(x+w/2+side*370*s,y+8*s,3*s,side<0 and cyan or violet)
        end
    end
    local showTitle=w>440
    if showTitle then
        mergeIcon(c,x+w/2-128*z,y,z*1.14)
        label(c,ui.tr("Merge / Trim"),x+w/2-104*z,y,254*z,34*z,white,"center")
    end
    if m.running then
        c.dot(x+8,y,5*z,"#55ECC0")
        label(c,ui.tr(m.d.probing=="true" and "Probing clips" or m.single and "Exporting" or "Merging"),x+21,y,150*z,21*z,"#55ECC0")
    else
        local bw=math.max(104,142*s)
        local bh=math.max(28,42*s)
        c.rect(x,y-bh/2,bw,bh,"#0D1A34",1,false,7)
        c.rect(x,y-bh/2,bw,bh,over(m.mouse,x,y-bh/2,bw,bh) and cyan or "#354A70",1,true,7)
        local line=glyph(c,x+28*z,y,z,cyan)
        line(0,-7,-7,0,0,7);line(-7,0,10,0)
        label(c,ui.tr("BACK HOME"),x+48*z,y,bw-51*z,20*z,white)
        c.hit("mergeBack",nil,x,y-bh/2,bw,bh)
    end
    local bytes=m.bytes
    local size=bytes>=1073741824 and string.format("%.2f GB",bytes/1073741824)
        or bytes>0 and string.format("%.1f MB",bytes/1048576) or ""
    local count=m.single and ui.tr("1 clip") or string.format(ui.tr("%d clips"),#m.clips)
    local space=math.min(225*z,showTitle and w/2-160*z or w-112)
    if space<210*z then size="" end
    label(c,count..(size~="" and "   ·   "..size or ""),x+w-space,y,space,20*z,muted,"right")
end

local function mergeQueue(c,m,x,y,w,h)
    local s,input=m.s,m.mouse
    local z=math.max(.74,s)
    local head=math.max(43,73*s)
    local mid=y+head*.57
    local pad=math.max(14,30*s)
    local lx=x+pad
    local right=x+w-pad
    for i=-1,1 do
        c.dot(lx,mid+i*7*z,1.7*z,cyan)
        c.rect(lx+6*z,mid+i*7*z-1,16*z,2,cyan)
    end
    label(c,ui.tr(m.queueTitle),lx+34*z,mid,w*.41,26*z,white)
    if m.running then
        label(c,string.format(ui.tr("Done %d / %d"),m.done,#m.clips),right-140*z,mid,140*z,19*z,muted,"right")
    else
        local clear=state.get("mergeConfirm")=="yes" and #m.clips>0
        if input.clicked or #m.clips==0 then state.set("mergeConfirm","") end
        local bw=math.max(85,125*s)
        local bh=math.max(26,36*s)
        action(c,clear and "setUiState" or "mergeAddFiles",clear and {key="mergeConfirm",value=""} or nil,
            right-60*z-bw,mid-bh/2,bw,bh,ui.tr(clear and "Cancel" or "+ Add files"),clear and muted or cyan)
        label(c,ui.tr(clear and "Confirm" or "Clear"),right-60*z,mid,60*z,18*z,clear and "stateError" or muted,"right")
        if #m.clips>0 then
            c.hit(clear and "mergeClear" or "setUiState",{key="mergeConfirm",value="yes"},right-54*z,mid-15,58*z,30)
        end
    end
    c.rect(lx,y+head,right-lx,1,"#2A405F")
    local top=y+head+math.max(4,7*s)
    local height=h-head-math.max(18,24*s)
    if #m.clips==0 then
        c.rect(lx,top+8,right-lx,height-22,"#0A213C",1,false,8)
        c.rect(lx,top+8,right-lx,height-22,cyan,.34,true,8)
        label(c,ui.tr("Drop videos here or click to add"),lx,top+height/2-4,right-lx,22*z,cyan,"center")
        c.hit("mergeAddFiles",nil,lx,top+8,right-lx,height-22)
        return
    end
    local row=height/math.max(1,math.min(5,math.floor(height/50)))
    local left=lx-6*z
    local ww=right-left+10*z
    local key="mergeScroll"
    local drag=tonumber(state.get("mergeDrag"))
    local pos=tonumber(state.get(key)) or 0
    local follow=m.running and m.focus or m.selected
    local marker=(m.running and "m" or "e")..tostring(follow)
    if state.get("mergeFocus")~=marker and follow and not drag then
        state.set("mergeFocus",marker)
        pos=math.max(follow*row-height,math.min(pos,(follow-1)*row))
    end
    if drag and input.down and input.x>=left and input.x<=right then
        if input.y<top+12 then pos=pos-5 elseif input.y>top+height-12 then pos=pos+5 end
    end
    state.set(key,tostring(math.max(0,pos)))
    viewportScroll(c,key,left,top,ww,height,#m.clips*row,input,function(layer,offset)
        local rw=ww-19*z
        local target=math.floor((input.y-top+offset)/row)+1
        local overList=over(input,left,top,rw,height)
        for i=math.floor(offset/row)+1,math.min(#m.clips,math.ceil((offset+height)/row)) do
            local e=m.clips[i]
            local ry=(i-1)*row
            local cy=ry+row/2
            local hover=overList and target==i
            local active=i==m.focus
            local ink=active and cyan or muted
            if active or hover then
                layer.rect(1,ry+2,rw-2,row-4,active and "#0C2946" or "#10223C",1,false,7)
                layer.rect(1,ry+2,rw-2,row-4,cyan,active and .9 or .26,true,7)
            elseif m.focus~=i+1 then layer.rect(6,ry+row-1,rw-12,1,"#203451") end
            local idx=(m.running and 15 or 39)*z
            if not m.running then
                for j=-1,1 do
                    layer.dot(16*z,cy+j*6*z,1.6*z,"#6782A2")
                    layer.dot(22*z,cy+j*6*z,1.6*z,"#6782A2")
                end
            end
            label(layer,string.format("%02d",i),idx,cy,30*z,18*z,ink,"left","mono")
            local px=idx+33*z
            local pw=math.min(row*1.31,ww*.217)
            local ph=pw*9/16
            mergeImage(layer,e.poster,px,cy-ph/2,pw,ph,e.ratio)
            local stamp=e.length>0 and mergeTime(e.length) or "--:--"
            local tw=math.min(pw,math.max(39,54*s))
            local th=math.max(13,20*s)
            layer.rect(px+pw-tw,cy+ph/2-th,tw,th,"#030B1E",.9,false,3)
            label(layer,stamp,px+pw-tw,cy+ph/2-th/2,tw,math.max(11,14*s),white,"center","mono")
            local tx=px+pw+14*z
            local space=rw-tx-(m.running and 87 or 41)*z
            local badge=not m.running and e.trimmed
            local meta=e.error~="" and ui.tr("Cannot read clip") or e.width=="0" and ui.tr("Reading…")
                or e.resolution.."  ·  "..e.codec
            label(layer,e.name,tx,cy-13*z,space-(badge and 68*z or 0),22*z,active and cyan or white)
            label(layer,meta,tx,cy+13*z,space,18*z,e.error~="" and "stateError" or muted)
            if m.running then
                local col=e.stage=="done" and "#55ECC0" or e.stage=="active" and cyan or muted
                local caption=e.stage=="done" and "Done" or e.stage=="active" and "Processing" or "Waiting"
                label(layer,ui.tr(caption),rw-90*z,cy,78*z,18*z,col,"right")
                if e.stage=="active" then layer.rect(px,cy+ph/2-2,pw*e.fraction,2,cyan) end
            else
                if badge then
                    layer.rect(tx+space-65*z,cy-26*z,65*z,24*z,"#312951",1,false,4)
                    label(layer,ui.tr("Trimmed"),tx+space-65*z,cy-14*z,65*z,16*z,violet,"center")
                end
                local dx=rw-22*z
                local cross=glyph(layer,dx,cy,z,hover and input.x>left+rw-36*z and "stateError" or muted)
                cross(-5,-5,5,5);cross(-5,5,5,-5)
                layer.hit("mergeRemove",{index=tostring(i)},rw-36*z,cy-15*z,36*z,30*z)
                if hover and input.clicked and input.x<left+rw-36*z then
                    state.set("mergeDrag",tostring(i))
                    events.emit("mergeSelect",{index=tostring(i)})
                elseif hover and drag and drag~=i then
                    layer.rect(4,ry+(drag<i and row-3 or 0),rw-8,3,cyan)
                end
            end
        end
        if drag and not input.down and not m.running and overList and drag~=target and target<=#m.clips then
            events.emit("mergeMove",{index=tostring(drag),to=tostring(target)})
        end
    end)
    if not input.down then state.set("mergeDrag","") end
end

local function mergeTimeline(c,m,e,x,y,w,h)
    local z=math.max(.7,m.s)
    local total=tonumber(e.durationSec)
    if total<=0 then return end
    local a,b=tonumber(e.startSec)/total,tonumber(e.endSec)/total
    local left,right=x+w*a,x+w*b
    local input=m.mouse
    local key=state.get("mergeTrim")
    if input.clicked and over(input,x-7,y-6,w+14,h+12) then
        key=input.x<(left+right)/2 and "mergeIn" or "mergeOut"
        state.set("mergeTrim",key)
    end
    if input.down and (key=="mergeIn" or key=="mergeOut") then
        local value=math.min(1,math.max(0,(input.x-x)/w))*total
        if input.clicked or state.get("mergeTrimX")~=tostring(input.x) then
            state.set("mergeTrimX",tostring(input.x))
            events.emit("widgetChanged",{id=key,value=tostring(value)})
        end
    elseif not input.down then state.set("mergeTrim","") end
    local marks=w>340 and 4 or 2
    for i=0,marks do
        local align=i==0 and "left" or i==marks and "right" or "center"
        local tick=mergeTime(total*i/marks,total<4)
        local center=x+i*w/marks
        label(c,tick,center-(i==0 and 0 or i==marks and 74 or 37),y-27*z,74,16*z,muted,align,"mono")
    end
    for i=0,48 do c.rect(x+w*i/48,y-(i%4==0 and 14 or 10)*z,1,i%4==0 and 7*z or 3*z,"#536786") end
    local frames=ui.getData("mergeFrames") or {}
    c.rect(x,y,w,h,"#152947")
    for i,frame in ipairs(frames) do
        if frame.texture~="" then c.add("image",x+(i-1)*w/10,y,w/10,h,{path=frame.texture}) end
    end
    c.rect(x,y,w*a,h,"bgVoid",.72,false,0)
    c.rect(right,y,x+w-right,h,"bgVoid",.72,false,0)
    for _,yy in ipairs({y,y+h-2}) do
        c.add("rectGradient",left,yy,right-left,2,{colorTop="#39EAFF",colorBottom="#CA85FF",direction="horizontal"})
    end
    for _,xx in ipairs({left,right}) do
        c.rect(xx-8*z,y-4*z,16*z,h+8*z,xx==left and cyan or violet,1,false,4*z)
        for _,d in ipairs({-2,2}) do c.rect(xx+d*z,y+h/2-6*z,1,12*z,"#09203C") end
    end
end


local function mergeDetail(c,m,x,y,w,h)
    local z=h<310 and .7 or math.max(.72,m.s)
    local d=m.d
    local e=m.clips[m.focus]
    local tight=h<310
    local heading=y+(tight and 29*z or 41*z)
    local pad=30*m.s
    x=x+pad;w=w-2*pad
    c.rect(x,heading-9*z,24*z,18*z,violet,1,true,4,1.7)
    toolIcon(c,"play",x+12*z,heading,14*z,violet)
    local title=m.running and (m.done==#m.clips and "Finalizing" or "Current clip") or "Trim clip"
    label(c,ui.tr(title),x+35*z,heading,w*.43,25*z,white)
    if e then
        local name=string.format("%02d / %02d    %s",m.focus,#m.clips,e.name)
        label(c,name,x+w*.48,heading,w*.52,19*z,muted,"right")
    end
    local py=y+(tight and 56*z or 71*z)
    local ph=h*(tight and .47 or .52)
    local gap=math.max(10,24*m.s)
    local pw=math.min(w*.69,w-gap-137*z)
    if not e then
        c.rect(x,py,w,h-101*z,"#050D20",1,false,8)
        toolIcon(c,"play",x+w/2,y+h*.48,38*z,"#57708F")
        label(c,ui.tr("Select a clip"),x,y+h*.48+38*z,w,23*z,muted,"center")
        return
    end
    local tx=x+pw+gap
    local tw=w-pw-gap
    local ready=not m.running and d.previewReady=="true"
    local src=ready and "texture:mergePreview" or e.poster
    mergeImage(c,src,x,py,pw,ph,ready and tonumber(d.previewWidth)/tonumber(d.previewHeight) or e.ratio)
    c.rect(x,py,pw,ph,"#525584",1,true,6)
    if src=="" then
        label(c,ui.tr(d.previewDecoding=="true" and "Reading…" or "Preview unavailable"),x,py+ph/2,pw,18*z,muted,"center")
    elseif not m.running or e.stage=="active" then
        local edge=d.previewEdge=="OUT"
        local tag=m.running and "Processing" or edge and "Out preview" or "In preview"
        local ink=m.running and "#55ECC0" or edge and violet or cyan
        c.rect(x+9*z,py+10*z,114*z,29*z,"#071229",.94,false,5)
        c.dot(x+23*z,py+24*z,4*z,ink)
        label(c,ui.tr(tag),x+35*z,py+24*z,85*z,17*z,ink)
    end
    if m.running then
        local ratio=e.fraction
        label(c,ui.tr("Clip progress"),tx,py+17*z,tw,18*z,muted)
        label(c,mergeTime(e.elapsed).." / "..mergeTime(e.length),tx,py+ph*.20,tw,17*z,cyan,"left","mono")
        c.rect(tx,py+ph*.31,tw,5*z,"#22334F")
        if ratio>0 then c.rect(tx,py+ph*.31,tw*ratio,5*z,cyan) end
        label(c,ui.tr("Resolution"),tx,py+ph*.46,tw,18*z,muted)
        label(c,e.resolution,tx,py+ph*.58,tw,20*z,white,"left","mono")
        label(c,ui.tr("Source codec"),tx,py+ph*.76,tw,18*z,muted)
        label(c,e.codec,tx,py+ph*.88,tw,20*z,white)
        local progress=tonumber(d.progress)
        local bar=y+h*.82
        label(c,ui.tr("Overall progress"),x,bar-30*z,w*.6,26*z,white)
        label(c,string.format("%.1f%%",progress*100),x+w*.5,bar-40*z,w*.5,52*z,cyan,"right","mono")
        c.rect(x,bar,w,11*z,"#233455",1,false,6)
        if progress>0 then c.add("rectGradient",x,bar,w*progress,11*z,
            {colorTop="#01E4FF",colorBottom="#C776FF",direction="horizontal",rounding=6}) end
        local elapsed=tonumber(d.elapsed)
        local speed=elapsed>.2 and tonumber(d.processed)/elapsed or 0
        local values={mergeTime(elapsed),speed>0 and string.format("%.1f×",speed) or "--",
            speed>0 and mergeTime((tonumber(d.total)-tonumber(d.processed))/speed) or "--:--"}
        for i,name in ipairs({"Elapsed","Rate","Time left"}) do
            local align=({"left","center","right"})[i]
            label(c,ui.tr(name).."  "..values[i],x+(i-1)*w/3,y+h*.919,w/3,19*z,white,align)
        end
    else
        for i,edge in ipairs({"startSec","endSec"}) do
            local yy=py+(i-1)*ph*.29
            local col=i==1 and cyan or violet
            c.rect(tx,yy,tw,ph*.25,col,.07,false,6)
            c.rect(tx,yy,tw,ph*.25,col,.26,true,6)
            label(c,ui.tr(i==1 and "In point" or "Out point"),tx+13*z,yy+ph*.074,tw-16*z,17*z,col)
            label(c,mergeTime(tonumber(e[edge]),true),tx+13*z,yy+ph*.17,tw-16*z,21*z,white,"left","mono")
            c.hit("mergePreviewEdge",{edge=edge},tx,yy,tw,ph*.25)
        end
        label(c,ui.tr("Kept"),tx,py+ph*.63,tw*.44,17*z,muted)
        label(c,mergeTime(e.length,true),tx+tw*.4,py+ph*.63,tw*.6,16*z,white,"right","mono")
        c.rect(tx,py+ph*.72,tw,1,"#283854")
        action(c,"mergeReset",nil,tx,py+ph*.8,tw*.43,ph*.18,ui.tr("RESET"),muted)
        action(c,"mergeDuplicate",nil,tx+tw*.48,py+ph*.8,tw*.52,ph*.18,ui.tr("Duplicate"),white)
        mergeTimeline(c,m,e,x,y+h*.774,w,h*.092)
        label(c,ui.tr("Drag handles to trim"),x,y+h*.922,w*.51,18*z,muted)
        label(c,ui.tr("Original").."  "..mergeTime(tonumber(e.durationSec),true),x+w*.51,y+h*.922,w*.49,18*z,muted,"right")
    end
end

local function mergeCombo(c,key,value,opts,x,y,w,h,s)
    c.add("combo",x,y,w,h,{id=key,action="mergeOption",value=value,options=opts,chevron=true,
        background="#091328",border="#344C72",textColor=white,size=math.max(13,20*s),rounding=6})
end

local function mergeSettings(c,m,x,y,w,h)
    local d=m.d
    local s=m.s
    local z=math.max(.7,s)
    local narrow=w<670
    local original=d.resolutionMode=="original"
    local custom=not original and d.firstClip~="true"
    local explicit=m.trimmed or custom or (not original and m.codecMismatch)
    local mode=m.running and (d.probing=="true" and "Reading…" or d.transcoded=="true" and "Transcode · MP4" or "Stream copy · MKV")
        or (explicit and "Transcode · MP4" or "Auto · MKV / MP4")
    local titleY=y+(narrow and 21 or h*.42)
    navIcon(c,"general",x,titleY-9,cyan)
    label(c,ui.tr(m.running and "Pipeline" or "Output settings"),x+math.max(26,34*z),titleY,170*z,24*z,white)
    if narrow then
        label(c,ui.tr(mode),x+w*.53,titleY,w*.47,17*z,muted,"right")
    else
        label(c,ui.tr(mode),x,y+h*.75,w*.15,17*z,muted)
    end
    if m.running then
        local hw=d.transcoded=="true" and d.probing~="true"
        local function codec(name)
            return hw and name~="" and name or "—"
        end
        local columns={
            {"Backend",hw and (d.hwDeviceType~="" and d.hwDeviceType or "CPU") or "—"},
            {"Decode",codec(d.decoderName),hw and d.hwDecoding=="true"},
            {"Encode",codec(d.encoderName),hw and d.hwEncoding=="true"},
            {"Zero-copy",ui.tr(d.zeroCopy=="true" and "Enabled" or "Inactive"),hw and d.zeroCopy=="true"}}
        for i,v in ipairs(columns) do
            local base=narrow and x+((i-1)%2)*w*.5 or x+w*({.16,.37,.63,.864})[i]
            local yy=narrow and y+56+math.floor((i-1)/2)*55 or y+h*.36
            local span=narrow and w*.48 or w*({.17,.22,.20,.135})[i]
            local col=v[3] and "#55ECC0" or muted
            if not narrow then c.rect(base-24*s,yy-5*z,1,h*.43,"#304361") end
            if i>1 then c.dot(base+5*z,yy,5*z,col) end
            label(c,ui.tr(v[1]),base+(i>1 and 18*z or 0),yy,span,20*z,col)
            label(c,v[2],base,yy+(narrow and 22 or h*.30),span,19*z,(v[3] or i==1) and white or muted)
        end
        return
    end
    local first=m.clips[1]
    local firstName=ui.tr("Match first")
    if first and first.width~="0" and not narrow then firstName=firstName.."  "..first.resolution end
    local function option(value,caption) return {value=value,label=caption} end
    local function formatOptions(video)
        return {option("source",ui.tr("Match source")),option(video and "h264" or "aac",video and "H.264" or "AAC"),
                option(video and "hevc" or "pcm",video and "HEVC" or "PCM")}
    end
    local fields={
        {"Resolution","mergeResolution",original and "original" or custom and "custom" or "first",
            {option("first",firstName),option("original",ui.tr("Keep Original")),option("custom",ui.tr("Custom"))}},
        {"Video codec","videoCodec",d.videoCodec,formatOptions(true)},
        {"Audio codec","audioCodec",d.audioCodec,formatOptions(false)}}
    local bh=narrow and 29 or math.max(23,(custom and 34 or 42)*s)
    local mid=narrow and y+74 or y+h*((custom or original) and .44 or .60)
    for i,f in ipairs(fields) do
        local fx=narrow and x+((i-1)%2)*(w+10)/2 or x+w*({.148,.39,.574})[i]
        local fw=narrow and (w-10)/2 or w*(i==1 and .216 or .153)
        local cy=mid+(narrow and i==3 and 59 or 0)
        label(c,ui.tr(f[1]),fx,cy-bh/2-14*z,fw,18*z,muted)
        if original and i>1 then
            label(c,ui.tr("Automatic"),fx,cy,fw,18*z,muted)
        else mergeCombo(c,f[2],f[3],f[4],fx,cy-bh/2,fw,bh,s) end
    end
    local hx=narrow and x+(w+10)/2 or x+w*.765
    local hy=narrow and mid+59 or mid
    local hw=math.min(x+w-hx,176*z)
    local on=d.hardwareEncode=="true"
    local sw=46*z
    local chip=not narrow and hw>=160*z
    if chip then
        local left=hx+9*z
        c.rect(left-8*z,hy-8*z,16*z,16*z,cyan,1,true,2,1.6)
        c.rect(left-3*z,hy-3*z,6*z,6*z,cyan,1,true,1)
        for _,a in ipairs({-1,1}) do
            for _,b in ipairs({-1,1}) do
                c.line(left+8*a*z,hy+4*b*z,left+12*a*z,hy+4*b*z,cyan,1.5)
                c.line(left+4*b*z,hy+8*a*z,left+4*b*z,hy+12*a*z,cyan,1.5)
            end
        end
    end
    local offset=chip and 31*z or 0
    label(c,ui.tr("HW encode"),hx+offset,hy,hw-sw-6-offset,20*z,white)
    c.rect(hx+hw-sw,hy-12*z,sw,24*z,on and cyan or "#344667",1,false,12*z)
    c.dot(hx+hw-(on and 12 or 34)*z,hy,9*z,white)
    c.hit("mergeOption",{key="hardwareEncode",value=on and "false" or "true"},hx,hy-16,hw,32)
    if custom then
        local yy=narrow and y+174 or y+h-17*z
        local stride=math.min(w/3,196*z)
        for i,f in ipairs({{"Width","mergeWidth",d.customWidth},{"Height","mergeHeight",d.customHeight},{"GOP","mergeGop",d.customGop}}) do
            local left=x+(narrow and 0 or w*.148)+(i-1)*stride
            local textW=math.min(stride*.42,65*z)
            label(c,ui.tr(f[1]),left,yy,textW,16*z,muted)
            c.add("numberInput",left+textW,yy-11,stride-textW-7,22,{id=f[2],value=tonumber(f[3]),size=14,
                min=i==3 and 1 or 2,max=i==3 and 10000 or 16384,background="#091328",border="#344C72",textColor=white,rounding=4})
        end
    elseif original and not m.single then
        label(c,ui.tr("Mixed resolutions may be incompatible with other players."),x+(narrow and 0 or .145*w),
            narrow and y+172 or y+h-11*z,w*.85,15*z,"stateWarning")
    end
end


local function mergeFooter(c,m,x,y,w,h)
    local s=m.s
    local z=math.max(.73,s)
    local narrow=w<670
    local bw=math.min(w*.49,243*z)
    local bh=math.min(h*.66,55*z)
    local mid=y+h*.5
    c.rect(x,y,w,1,"#263B58")
    local clock=glyph(c,x,mid,z,cyan)
    c.rect(x+z,mid-10*z,20*z,20*z,cyan,1,true,10*z,1.6)
    clock(11,-5,11,0,15,2)
    label(c,ui.tr(m.single and "Clip length" or "Merged length").."   "..mergeTime(m.duration,m.duration%1>.001),x+31*z,mid,(narrow and w-bw-34*z or w*.184),19*z,white)
    local dx=narrow and x or x+w*.224
    local dy=narrow and y-18 or mid
    if not narrow then c.rect(dx-40*z,mid-16*z,1,32*z,"#374A68") end
    local folder=glyph(c,dx,dy,z,muted)
    folder(0,-9,8,-9,12,-5,22,-5,22,9,0,9,0,-9)
    folder(1,-2,21,-2)
    label(c,ui.tr("Output folder").."    "..m.d.outputDir,dx+30*z,dy,(narrow and w or w-bw-w*.224)-39*z,18*z,muted)
    local bx=x+w-bw
    local cancel=m.d.cancelling=="true"
    local enabled=m.running and not cancel or not m.running and #m.clips>0
    local hover=over(m.mouse,bx,mid-bh/2,bw,bh)
    if m.running then
        c.rect(bx,mid-bh/2,bw,bh,hover and "#461B37" or "#26172F",1,false,7)
        c.rect(bx,mid-bh/2,bw,bh,"#9B506B",1,true,7)
        c.rect(bx+bw*.18,mid-7*z,14*z,14*z,"#FF91AB",1,false,3)
        label(c,ui.tr(cancel and "Cancelling…" or m.single and "Cancel export" or "Cancel merge"),bx+bw*.26,mid,bw*.68,21*z,"#FF98AC","center")
    else
        c.add("rectGradient",bx,mid-bh/2,bw,bh,{colorTop=enabled and (hover and "#94FAFF" or "#4AF4FF") or "#405675",
            colorBottom=enabled and "#00C9FB" or "#273A5B",direction="horizontal",rounding=8})
        local ink=enabled and "#03182A" or muted
        mergeIcon(c,bx+bw*.22,mid,z*.8,ink)
        label(c,ui.tr(m.single and "Export clip" or "Start merge"),bx+bw*.3,mid,bw*.62,23*z,ink,"center")
    end
    if enabled then c.hit(m.running and "mergeCancel" or "mergeStart",nil,bx,mid-bh/2,bw,bh) end
end

local function mergeModel(d,clips)
    local m={d=d,clips=clips,running=d.phase=="merging",duration=0,bytes=0,done=0,mouse=ui.getInput()}
    m.single=#clips==1
    m.queueTitle=m.running and (m.single and "Export queue" or "Merge queue") or "Clip list"
    for i,e in ipairs(clips) do
        e.length=math.max(0,tonumber(e.endSec)-tonumber(e.startSec))
        e.trimmed=tonumber(e.startSec)>0 or tonumber(e.endSec)<tonumber(e.durationSec)
        e.ratio=tonumber(e.width)>0 and tonumber(e.width)/math.max(1,tonumber(e.height)) or 16/9
        e.elapsed=math.min(tonumber(e.processed),e.length)
        e.fraction=e.length>0 and e.elapsed/e.length or 0
        if e.selected=="true" then m.selected=i end
        if e.stage=="done" then m.done=m.done+1 end
        if e.stage=="active" and not m.focus then m.focus=i end
        m.duration=m.duration+e.length
        m.bytes=m.bytes+tonumber(e.bytes)
        m.trimmed=m.trimmed or e.trimmed
        m.codecMismatch=m.codecMismatch or e.resolution~=clips[1].resolution or e.codec~=clips[1].codec
            or (d.videoCodec=="hevc" and e.codec~="HEVC") or (d.videoCodec=="h264" and e.codec~="H.264")
    end
    if m.running then
        m.focus=m.focus or math.min(#clips,m.done+1)
        if tonumber(d.total)>0 then m.duration=tonumber(d.total) end
    else m.focus=m.selected end
    return m
end

local function toolBackdrop(c,width,height,s,small)
    c.add("radialGradient",0,0,width,height,{cx=.42,cy=.22,radiusRatio=.65,
        colorCenter="#09213B",colorMiddle="#070F24",colorOuter="#030511",middleStop=.54})
    c.rail(0,1,width,"homeRail",2);c.rail(0,height-2,width,"homeRail",2)
    if not small then
        for _,side in ipairs({-1,1}) do
            local origin=side==1 and 0 or width
            local color=side==1 and "#116889" or "#623B98"
            for _,edge in ipairs({1,-1}) do
                local yy=edge==1 and 22*s or height-22*s
                local xx=origin+side*27*s
                c.line(xx,yy,xx,yy+edge*43*s,color,1.4)
                c.line(xx,yy,xx+side*72*s,yy,color,1.4)
                c.line(xx,yy,xx+side*34*s,yy,side==1 and cyan or violet,1.4)
                c.line(xx+side*72*s,yy,xx+side*83*s,yy+edge*11*s,color,1.4)
                c.line(xx+side*83*s,yy+edge*11*s,xx+side*145*s,yy+edge*11*s,color,1.4)
            end
        end
    end
end

local function fileSizeLabel(bytes)
    local n=tonumber(bytes) or 0
    if n<=0 then return "—" end
    local unit=1
    while n>=1024 and unit<4 do n=n/1024;unit=unit+1 end
    return string.format("%.1f %s",n,({"B","KB","MB","GB"})[unit])
end

-- Opening uses the original source label throughout resolution and probing.
local function openingStages(c,x,y,span,z,steps,current,cancelling)
    local gap=span/(#steps-1)
    local complete="#55ECC0"
    c.line(x,y,x+span,y,"#314567",2*z)
    if current>1 then c.line(x,y,x+(current-1)*gap,y,complete,2*z) end
    for i,name in ipairs(steps) do
        local a=x+(i-1)*gap
        local done=i<current or current==#steps
        local active=i==current and not cancelling
        local col=done and complete or active and cyan or muted
        if done then
            c.dot(a,y,10*z,col)
            glyph(c,a,y,z,"#07152D")(-5,0,-1,4,6,-4)
        elseif active then
            c.dot(a,y,15*z,"#0B314D");c.dot(a,y,8*z,cyan)
        else
            c.dot(a,y,8*z,"#526789");c.dot(a,y,5.5*z,"#0A142B")
        end
        local w=math.min(gap-4,160*z)
        label(c,ui.tr(name),a-w/2,y+32*z,w,math.max(14,24*z),col,"center")
    end
end

local function openingFooter(c,d,control,cx,y,w,z)
    local enabled=control.enabled=="true"
    local pending=control.pending=="true"
    local bw,bh=math.min(w,math.max(148,196*z)),math.max(30,46*z)
    local bx,by=cx-bw/2,y-bh/2
    local side=(w-bw)/2-6
    local fs=math.max(14,23*z)
    if side>=75 then
        local left,right=cx-w/2,cx+w/2
        local network=d.network=="true"
        local kind=network and (d.needsExtract=="true" and "Network video" or "Network stream") or "Local file"
        local icons=side>=145*z
        if icons then
            local a,b=left+12*z,right-117*z
            local line=glyph(c,a,y,z,cyan)
            if network then
                c.rect(a-10*z,y-10*z,20*z,20*z,cyan,1,true,10*z,1.6*z)
                c.rect(a-4*z,y-10*z,8*z,20*z,cyan,1,true,4*z,1.6*z)
                line(-10,0,10,0)
            else
                line(-11,-9,-4,-9,0,-5,11,-5,11,8,-11,8,-11,-9);line(-11,-1,11,-1)
            end
            c.rect(b-10*z,y-10*z,20*z,20*z,violet,1,true,10*z,1.8*z)
            glyph(c,b,y,z,violet)(0,-5,0,0,4,3)
        end
        local inset=icons and 34*z or 0
        label(c,ui.tr(kind),left+inset,y,side-inset,fs,muted)
        local elapsed=tonumber(d.elapsed) or 0
        local time=elapsed<60 and string.format("%.1f s",elapsed) or mergeTime(elapsed)
        if icons then label(c,ui.tr("Time"),right-98*z,y,49*z,fs,muted) end
        label(c,time,right-72*z,y,72*z,math.max(12,18*z),elapsed>=3 and white or muted,"right","mono")
    end
    if not enabled then return end
    local hot=not pending and over(ui.getInput(),bx,by,bw,bh)
    c.rect(bx,by,bw,bh,hot and "#102746" or "#102039",1,false,8*z)
    c.rect(bx,by,bw,bh,hot and cyan or "#395579",1,true,8*z,1.3*z)
    if pending then
        label(c,ui.tr("Cancelling…"),bx,y,bw,fs,muted,"center")
        return
    end
    local k=bw/196
    local pen=glyph(c,bx+27*k,y,k,cyan)
    pen(0,-7,-7,0,0,7);pen(-7,0,10,0)
    local caption=ui.tr("Cancel & return")
    label(c,caption,bx+40*k,y,101*k,(utf8.len(caption)>8 and 17 or 23)*k,white,"center")
    c.rect(bx+143*k,y-12*k,34*k,24*k,"#09152B",1,false,4*k)
    c.rect(bx+143*k,y-12*k,34*k,24*k,"#435B7D",1,true,4*k)
    label(c,"Esc",bx+143*k,y,34*k,math.max(11,13*k),muted,"center","mono")
    c.hit("cancelOpening",nil,bx,by,bw,bh)
end

skin.surfaces.opening.render = function()
    local width,height=ui.getWindowSize()
    local c=canvas(width,height,identity,identity,identity)
    local d=(ui.getData("opening") or {})[1] or {}
    local control=(ui.getData("openingCancel") or {})[1] or {}
    local web=d.needsExtract=="true"
    local direct=d.network=="true" and not web
    local ready=d.phase=="READY"
    local resolving=d.phase=="RESOLVING SOURCE..."
    local pending=control.pending=="true"
    local steps=web and {"Resolve source","Open media","READY"} or {direct and "Connect" or "Open media","READY"}
    local current=ready and #steps or resolving and 1 or #steps-1
    local heading=pending and "Cancelling…" or ready and "READY" or resolving and "Resolving video source"
        or direct and "Connecting to stream" or "Opening media"
    local cx,cy=width/2,height/2
    local s=math.min(1.4,math.max(.86,math.min(width/1440,height/900)),(width-24)/680,(height-20)/448)
    local compact=s<.7
    local z=math.max(.65,s)
    local w=compact and math.min(500,width-16) or 680*s
    local h=compact and math.min(310,height-14) or 448*s
    local left,top=cx-w/2,cy-h/2
    local inner=w-2*(compact and 20 or 57*s)
    toolBackdrop(c,width,height,z,compact or left<64)
    if w<160 or h<110 then return c.finish() end
    if left>130 then
        for _,side in ipairs({-1,1}) do
            local x=cx+side*w/2
            local col=side<0 and cyan or violet
            local length=math.min(290*s,left-32)
            c.line(x,cy,x+side*length*.29,cy,col,1.3,.5)
            c.line(x+side*length*.29,cy,x+side*length*.37,cy-side*24*s,col,1.3,.42)
            c.line(x+side*length*.37,cy-side*24*s,x+side*length,cy-side*24*s,col,1.3,.19)
            c.line(x+side*length*.16,cy-side*15*s,x+side*length*.25,cy-side*15*s,col,1.2,.32)
            c.line(x+side*length*.25,cy-side*15*s,x+side*length*.33,cy-side*37*s,col,1.2,.24)
            c.line(x+side*length*.33,cy-side*37*s,x+side*length*.65,cy-side*37*s,col,1.2,.14)
        end
    end
    shell(c,left,top,w,h,math.min(z,h/220),false,"primaryRail")
    if left>130 then c.dot(left,cy,3.5*s,cyan);c.dot(left+w,cy,3.5*s,violet) end
    local brandY=top+h*.16
    if h>=245 then
        if not compact then
            glyph(c,cx,brandY,s,"#147BA1")(-272,6,-191,6,-181,-4,-153,-4)
            glyph(c,cx,brandY,s,"#147BA1")(-251,14,-185,14,-175,4,-163,4)
            glyph(c,cx,brandY,s,"#784ABB")(272,6,231,6,221,-4,193,-4)
            glyph(c,cx,brandY,s,"#784ABB")(251,14,225,14,215,4,203,4)
            c.dot(cx-272*s,brandY+6*s,2.5*s,cyan);c.dot(cx+272*s,brandY+6*s,2.5*s,violet)
        end
        wordmark(c,cx,brandY,math.min(60*z,w/6))
    end
    local headY=top+h*(h<245 and .18 or .32)
    local sourceY=top+h*(h<245 and .37 or .435)
    label(c,ui.tr(heading),cx-inner/2,headY,inner,math.min(inner/8,46*z),ready and "#55ECC0" or white,"center")
    local source=d.mediaPath or ""
    local size=tonumber(d.fileBytes) or 0
    if size>0 then source=source.."  ·  "..fileSizeLabel(size) end
    local font=math.max(13,20*z)
    local bili=d.bilibili=="true"
    local offset=bili and 34*z or 0
    local tw=bili and math.min(inner-offset,#source*font*.51) or inner
    local tx=cx+(offset-tw)/2
    if bili then
        local iconX=tx-23*z
        local pen=glyph(c,iconX,sourceY,z,"#FF85AE")
        c.rect(iconX-11*z,sourceY-6*z,22*z,16*z,"#FF85AE",1,true,4*z,1.8*z)
        pen(-5,-11,0,-6,5,-11);pen(-4,0,-4,4);pen(4,0,4,4)
    end
    label(c,source,tx,sourceY,tw+2,font,muted,"center","mono")
    local bar=top+h*.525
    local bh=math.max(4,7*z)
    c.rect(cx-inner/2,bar-bh/2,inner,bh,ready and "#55ECC0" or "#203452",1,false,bh/2)
    -- The resolver has no numerical progress. Clip the moving light to the track.
    if not ready and not pending then
        local beam=canvas(inner,bh,identity,identity,identity)
        local x=inner*(.267+.417*math.sin((tonumber(d.elapsed) or 0)*math.pi/1.85))
        local colors={"#203452","#00E8FF","#81DCFF","#9B73FF","#203452"}
        local segment=inner*.466/4
        for i=1,4 do
            beam.add("rectGradient",x+(i-1)*segment,0,segment,bh,
                {colorTop=colors[i],colorBottom=colors[i+1],direction="horizontal"})
        end
        c.add("scroll",cx-inner/2,bar-bh/2,inner,bh,{id="openingActivity",contentHeight=bh,beam.finish()})
    end
    if h>=215 then
        local span=inner*(web and .665 or .46)
        openingStages(c,cx-span/2,top+h*.63,span,z,steps,current,pending)
        c.line(cx-inner/2,top+h*.785,cx+inner/2,top+h*.785,"#253959",1.5)
    end
    openingFooter(c,d,control,cx,top+h*(h>=215 and .877 or .76),inner,z)
    return c.finish()
end

local function render_merge()
    local width,height=ui.getWindowSize()
    local c=canvas(width,height,identity,identity,identity)
    local d=(ui.getData("merge") or {})[1]
    if not d or width<240 or height<150 then return c.finish() end
    local m=mergeModel(d,ui.getData("mergeClips") or {})
    local small=width<820 or height<520
    local s=small and math.max(.54,math.min(.85,width/680)) or math.min(1.6,width/1440,height/900)
    m.s=s
    if #m.clips==0 then
        state.set("mergeDrag","");state.set("mergeFocus","")
        state.set("mergeConfirm","")
    end
    if not m.mouse.down then state.set("dragRegion","");state.set("mergeTrim","") end
    toolBackdrop(c,width,height,s,small)
    if d.phase=="done" or d.phase=="failed" then
        local done=d.phase=="done"
        local w,h=math.min(660,width-20),math.min(280,height-16)
        local x,y=(width-w)/2,(height-h)/2
        shell(c,x,y,w,h,.6,true)
        local title=done and "MERGE COMPLETE" or "MERGE FAILED"
        if m.single then title=done and "Export complete" or "Export failed" end
        label(c,ui.tr(title),x,y+h*.2,w,29,done and "#55ECC0" or "stateError","center")
        label(c,done and d.resultPath or d.error,x+20,y+h*.4,w-40,18,white,"center")
        label(c,d.resultHint,x+20,y+h*.55,w-40,16,muted,"center")
        action(c,"mergeAgain",nil,x+22,y+h*.72,w*.56-28,36,ui.tr(m.single and "Back to editor" or "MERGE AGAIN"),cyan)
        action(c,"mergeBack",nil,x+w*.56,y+h*.72,w*.44-22,36,ui.tr("BACK HOME"),muted)
        return c.finish()
    end
    local side=small and 9 or math.max(28*s,(width-1312*s)/2)
    local w=width-2*side
    local y=small and 44 or math.max(108*s,(height-742*s)/2-21*s)
    mergeHeader(c,m,side,small and 22 or y-47*s,w)
    if small then
        local tab=state.get("mergeTab") or "clips"
        if state.get("mergePhase")~=d.phase then tab=m.running and "detail" or "clips";state.set("mergeTab",tab) end
        local tabs={{"clips",m.queueTitle},{"detail",m.running and "Progress" or "Trim clip"},
                    {"output",m.running and "Pipeline" or "Output settings"}}
        for i,v in ipairs(tabs) do
            action(c,"setUiState",{key="mergeTab",value=v[1]},side+(i-1)*(w+6)/3,y,(w-12)/3,27,
                ui.tr(v[2]),tab==v[1] and cyan or muted)
        end
        y=y+33
        local h=height-y-8
        shell(c,side,y,w,h,.37,tab~="clips")
        if tab=="clips" then mergeQueue(c,m,side,y,w,h)
        else
            local output=tab=="output"
            local custom=d.resolutionMode=="original" or d.firstClip~="true"
            local settingsH=m.running and 161 or custom and 195 or 152
            local total=output and settingsH or math.max(250,math.min(h-20,435,w*.68))
            local viewH=h-20-(output and 82 or 0)

            if output and viewH<80 then viewH=h-20;total=total+82 end
            viewportScroll(c,"mergeView"..tab,side+9,y+10,w-18,viewH,total,m.mouse,function(layer,pos)
                if output then
                    mergeSettings(layer,m,6,0,w-40,settingsH)
                    if h<182 then mergeFooter(layer,m,6,total-54,w-40,54) end
                else
                    local input=m.mouse
                    m.mouse={x=input.x-side-9,y=input.y-y-10+pos,clicked=input.clicked and over(input,side+9,y+10,w-29,viewH),down=input.down}
                    mergeDetail(layer,m,0,0,w-27,total)
                end
            end)
            if output and h>=182 then mergeFooter(c,m,side+14,y+h-63,w-28,54) end
        end
    else
        local gap=24*s
        local left=550*s
        local right=side+left+gap
        local h=504*s
        shell(c,side,y,left,h,s,false)
        shell(c,right,y,w-left-gap,h,s,true)
        c.rail(right-gap,y+h/2,gap,"homeRail",2)
        c.dot(right-gap,y+h/2,3*s,cyan);c.dot(right,y+h/2,3*s,violet)
        mergeQueue(c,m,side,y,left,h)
        mergeDetail(c,m,right,y,w-left-gap,h)
        local by=y+526*s
        shell(c,side,by,w,216*s,s,false,"primaryRail")
        mergeSettings(c,m,side+31*s,by+9*s,w-62*s,104*s)
        mergeFooter(c,m,side+31*s,by+113*s,w-62*s,88*s)
    end
    state.set("mergePhase",d.phase)
    if d.error~="" and not m.running then
        c.rect(side,height-27,w,25,"#15132A")
        label(c,ui.tr(d.error),side,height-15,w,16,"stateError","center")
    end
    return c.finish()
end


local function preview(c,page,y,w,values)
    local h=page=="subtitle" and 78 or 96
    c.rect(0,y,w,h,"#091A34",1,false,8)
    c.rect(0,y,w,h,"#5277AD",.46,true,8)
    for i=1,7 do c.rect(i*w/8,y+1,1,h-2,"lineSubtle",.32,false,0) end
    for i=1,3 do c.rect(1,y+i*h/4,w-2,1,"lineSubtle",.32,false,0) end
    if page=="subtitle" then
        local sz=math.min(34,16*tonumber(values.subtitleFontScale))
        c.rect(8,y+h/2-sz*.7,w-16,sz*1.4,"bgVoid",.72,false,6)
        label(c,ui.tr("Subtitle preview"),12,y+h/2,w-24,sz,white,"center","subtitle")
    else
        local size=math.max(11,17*tonumber(values.danmakuFontScale)/100)
        local area=tonumber(values.danmakuArea)/100
        local rows=math.max(1,math.floor((h-5)*area/(size+4)))
        local speed=tonumber(values.danmakuSpeed)
        local density=tonumber(values.danmakuDensity)
        local samples={"FluxPlayer",ui.tr("Danmaku preview"),"1080P",ui.tr("What a view!")}
        local colors={white,cyan,white,violet}
        local now=ui.getTime()
        local view=canvas(w-4,h-4,identity,identity,identity)
        for i=1,rows*(density+1) do
            local k=(i-1)%4+1
            local length=math.max(120,10*size)
            local x=w-(w+length)*((now*(.6+.2*speed)/7+(i-1)*.37+.48)%1)
            view.add("text",x,((i-1)%rows)*(size+4),length,size+3,{content=samples[k],color=colors[k],
                size=size,textAlign="left",opacity=tonumber(values.danmakuOpacity)/100})
        end
        c.add("scroll",2,y+2,w-4,h-4,{id="previewMask",view.finish()})
        if area<1 then c.rect(1,y+area*h,w-2,1,cyan,.65,false,0) end
    end
end

local function skinTile(c,r,x,y,w,active)
    local minimal=r.id=="minimal-lua"
    local tint=minimal and "#31D7C8" or cyan
    local accent=minimal and "#FFB84D" or violet
    local bg=minimal and "#071A21" or "#0B1330"
    c.rect(x,y,w,92,bg,1,false,8)
    c.rect(x,y,w,92,active and cyan or "#34496B",1,true,8,active and 1.7 or 1)
    local sz=math.min(55,w*.34)
    if r.id=="cyberpunk-neon" or minimal then
        c.rect(x+11,y+11,sz,25,tint,.16,false,3)
        c.rect(x+w-11-sz,y+11,sz,25,accent,.16,false,3)
        for i=0,2 do
            c.rect(x+16,y+16+6*i,sz*.55,2,tint,.72,false,1)
            c.rect(x+w-6-sz,y+16+6*i,sz*.6,2,accent,.72,false,1)
        end
        c.rect(x+11,y+50,w-22,3,"lineSubtle",1,false,2)
        c.rect(x+11,y+50,(w-22)*.58,3,tint,1,false,2)
        c.dot(x+11+(w-22)*.58,y+51,3.5,accent)
    else
        label(c,r.source or "",x+12,y+34,w-24,14,muted)
    end
    local name=(r.displayName and r.displayName~="") and r.displayName or r.id
    if r.valid=="false" then
        label(c,name.."   ·   "..ui.tr("Unavailable"),x+12,y+72,w-24,15,"stateError")
        return
    end
    label(c,name,x+12,y+72,w-36,15,active and cyan or white)
    if active then
        c.line(x+w-26,y+72,x+w-22,y+76,cyan,2);c.line(x+w-22,y+76,x+w-14,y+67,cyan,2)
    else c.hit("configChanged",{key="skinId",value=r.id},x,y,w,92) end
end

local function slider(c,r,x,y,w)
    local lo,hi,val=tonumber(r.min),tonumber(r.max),tonumber(r.value)
    local key=r.key
    local value
    if key=="danmakuSpeed" then
        value=ui.tr(({"Very slow","Slow","Medium","Fast","Very fast"})[val])
    elseif r.group=="danmaku" then value=r.value.."%"
    elseif key=="volume" or key=="subtitleFontScale" then value=string.format("%.0f%%",val*100)
    elseif key=="targetPeakNits" then value=string.format("%.0f nit",val)
    elseif key=="colorTemperature" then value=string.format("%.0f K",val)
    else value=string.format("%.2f",val) end
    local width=math.max(20,w-86)
    local fill=width*math.max(0,math.min(1,(val-lo)/(hi-lo)))
    c.rect(x+7,y-2.5,width,5,"#263C5F",1,false,3)
    if fill>0 then c.rect(x+7,y-2.5,fill,5,cyan,1,false,3) end
    if key=="danmakuArea" or key=="danmakuSpeed" then
        for i=0,4 do c.dot(x+7+width*i/4,y,2,white) end
    end
    c.dot(x+7+fill,y,10,cyan,.15); c.dot(x+7+fill,y,6.5,white)
    c.add("slider",x+7,y-16,width,32,{id=key,action="configChanged",value=val,min=lo,max=hi,invisible=true})
    label(c,value,x+width+16,y,w-width-16,15,cyan,"right")
end

local function field(c,r,x,mid,w)
    local key=r.key
    if r.type=="bool" then
        local on=r.value=="true"
        local left=x+w-44
        c.rect(left,mid-12,44,24,on and cyan or "#344667",1,false,12)
        c.dot(left+(on and 32 or 12),mid,8,on and "#06162D" or "#CCDAED")
        c.hit("configChanged",{key=key,value=on and "false" or "true"},left-6,mid-18,50,36)
    elseif key=="danmakuDensity" then
        local opts=optionsFromRow(r)
        local stride=w/#opts
        c.rect(x,mid-17,w,34,"#111F3B",1,false,7)
        for i,opt in ipairs(opts) do
            local left=x+(i-1)*stride
            local active=opt.value==r.value
            if active then
                c.rect(left+2,mid-15,stride-4,30,cyan,.15,false,6)
                c.rect(left+2,mid-15,stride-4,30,cyan,.75,true,6)
            end
            label(c,opt.label,left,mid,stride,15,active and cyan or muted,"center")
            c.hit("configChanged",{key=key,value=opt.value},left,mid-17,stride,34)
        end
    elseif r.type=="number" then slider(c,r,x,mid,w)
    else
        local props={id=key,action="configChanged",value=r.value,
            background="#101E38",border="#354D70",textColor=white,size=16,rounding=6}
        if r.type=="option" then
            props.options=optionsFromRow(r)
            props.chevron=true
            c.add("combo",x,mid-17,w,34,props)
        elseif r.type=="int" then
            props.value=tonumber(r.value);props.min=tonumber(r.min);props.max=tonumber(r.max)
            c.add("numberInput",x,mid-17,w,34,props)
        else
            if r.pathKind=="file" or r.pathKind=="dir" then
                w=w-78
                action(c,"browsePath",{key=key},x+w+8,mid-17,70,34,ui.tr("Browse"))
            end
            c.add("input",x,mid-17,w,34,props)
        end
    end
end

-- Show the actual startup proportions and overlay switches at a glance.
local function windowPreview(c,y,w,page,values)
    local general=page=="general"
    local width,height=tonumber(values.windowWidth) or 960,tonumber(values.windowHeight) or 600
    local ratio=general and width/height or 16/9
    local pw=math.min(w*.4,104*ratio)
    local ph=pw/ratio
    local px,py=w*.26-pw/2,y+65-ph/2
    c.rect(0,y,w,130,"#0C1A35",1,false,8)
    c.rect(0,y,w,130,"#354D70",.75,true,8)
    for i=1,11 do c.rect(w*i/24,y+1,1,128,"lineSubtle",.45,false,0) end
    for i=1,5 do c.rect(1,y+130*i/6,w*.5,1,"lineSubtle",.45,false,0) end
    c.rect(px,py,pw,ph,"#050C21",1,false,4)
    c.rect(px,py,pw,ph,cyan,.84,true,4,1.4)
    if math.min(pw,ph)>37 then
        local cx,cy=px+pw/2,py+ph/2
        c.line(cx-4,cy-6,cx+6,cy,cyan,1.5)
        c.line(cx+6,cy,cx-4,cy+6,cyan,1.5)
        c.line(cx-4,cy+6,cx-4,cy-6,cyan,1.5)
        if values.uiVisible~="false" then
            c.rect(px+5,py+ph-10,pw-10,6,"#1D3057",1,false,2)
            c.rect(px+5,py+ph-10,(pw-10)*.4,2,violet,1,false,1)
        end
        for i,key in ipairs({"showMediaInfo","showStats"}) do
            if values[key]=="true" then
                local lx=i==1 and px+5 or px+pw*.73-5
                local col=i==1 and cyan or violet
                c.rect(lx,py+5,pw*.27,ph*.55,col,.18,false,2)
                c.rect(lx,py+5,pw*.27,ph*.55,col,1,true,2)
                for j=1,4 do c.rect(lx+4,py+5+j*8,pw*.27-10,2,col,.7,false,1) end
            end
        end
    end
    local tx=w*.53
    if general then
        label(c,ui.tr("Startup window"),tx,y+35,w-tx-10,16,muted)
        label(c,width.." × "..height,tx,y+66,w-tx-10,24,white)
        local a,b=width,height
        while b~=0 do a,b=b,a%b end
        label(c,string.format("%d : %d",width/a,height/a),tx,y+97,w-tx-10,17,cyan)
    else
        label(c,ui.tr("Media information").."   [I]",tx,y+49,w-tx-10,17,values.showMediaInfo=="true" and cyan or muted)
        label(c,ui.tr("Playback statistics").."   [S]",tx,y+81,w-tx-10,17,values.showStats=="true" and violet or muted)
    end
end

local function settingsBody(c,page,x,y,w,h,status,input)
    local all=ui.getData("settings") or {}
    local values,sections,order={},{},{}
    for _,r in ipairs(all) do
        if r.group==page and r.key~="skinId" then
            local group=r.section or ""
            if page=="picture" and r.key=="picturePreset" then group="Preset" end
            if page=="playback" and (r.key=="frameInterpolation" or r.key=="hwaccel") then group="Video" end
            if not sections[group] then
                sections[group]={}
                order[#order+1]=group
            end
            table.insert(sections[group],r)
            values[r.key]=r.value
        end
    end
    local narrow=w<460
    local tight=h<457
    local rows,total={},4
    local function add(height,draw)
        rows[#rows+1]={y=total,h=height,draw=draw}
        total=total+height
    end
    local function section(name)
        add(tight and 25 or 37,function(layer,top,height)
            label(layer,ui.tr(name),0,top+height*.5,w,15,violet)
        end)
    end
    if (page=="general" or page=="panels") and w>380 and h>=340 then
        add(144,function(layer,top) windowPreview(layer,top+6,w,page,values) end)
    elseif page=="appearance" then
        local skins=ui.getData("skins") or {}
        local cur=skins[1] or {}
        local choices={}
        for _,r in ipairs(skins) do
            if r.current~="true" then choices[#choices+1]=r end
        end
        if #choices==0 then choices[1]=cur end
        local columns=w>390 and 2 or 1
        local thumbW=(w-(columns-1)*12)/columns
        add(math.ceil(#choices/columns)*104,function(layer,top)
            for i,r in ipairs(choices) do
                skinTile(layer,r,((i-1)%columns)*(thumbW+12),top+4+math.floor((i-1)/columns)*104,thumbW,r.id==cur.id)
            end
        end)
        local skinState=cur.error or ""
        add(32,function(layer,top)
            local version=(cur.displayName or "").."   v"..(cur.version or "").."   ·   "..(cur.source or "")..
                "   ·   "..string.format(ui.tr("Load %s"),cur.generation or "0")
            label(layer,skinState~="" and skinState or version,0,top+13,w,14,skinState~="" and "stateError" or muted)
        end)
        local stack=w<390
        add(stack and 128 or 48,function(layer,top)
            local bw=stack and w or (w-16)/3
            local dx,dy=stack and 0 or bw+8,stack and 40 or 0
            action(layer,"skinReload",nil,0,top+4,bw,32,ui.tr("Reload skin"))
            action(layer,"skinRestoreDefault",nil,dx,top+4+dy,bw,32,ui.tr("Default skin"),muted)
            action(layer,"openSkinsFolder",nil,2*dx,top+4+2*dy,bw,32,ui.tr("Skins folder"),muted)
        end)
    elseif page=="danmaku" or page=="subtitle" then
        add(page=="subtitle" and 92 or 110,function(layer,top) preview(layer,page,top+5,w,values) end)
    end
    local titles={["PICTURE / GEOMETRY"]="Aspect & scaling",["PICTURE / HDR"]="HDR",
        ["PICTURE / COLOR"]="Color",["APPEARANCE / SKINS"]="Skin",INTERFACE="Interface",
        AUDIO="Audio",RECORDING="Recording",SCREENSHOT="Screenshots"}
    for _,key in ipairs(order) do
        if #order>1 and key~="PLAYBACK" then section(titles[key] or key) end
        for _,r in ipairs(sections[key]) do
            local stacked=r.type~="bool" and r.type~="action" and (narrow or r.type=="text")
            local hint=r.hint or ""
            if r.key=="hwaccel" then
                local current=status.framePresented~="true" and ui.tr("Waiting for the first frame")
                    or status.device~="" and status.device and (status.device.." · "..status.backend)
                    or ui.tr(status.decodeFallback=="true" and "Software (fallback)" or "Software decode")
                hint=ui.tr("Next video or task")
                if status.playingVideo=="true" then hint=ui.tr("In use").."  "..current.."    /    "..hint end
            elseif r.key=="uiVisible" then hint=ui.tr("Applied on next launch.")
            elseif r.key=="playbackSpeed" then hint=ui.tr("Next video")
            elseif r.key=="picturePreset" then hint=""
            elseif r.key=="subtitleFontPath" then hint=ui.tr("TTF, TTC or OTF. Restart to apply.")
            elseif r.key=="pictureReset" then hint=""
            elseif r.restart=="true" and hint=="" then hint=ui.tr("Requires restart.") end
            local title=r.label
            if r.key=="uiLanguage" then title=ui.tr("Interface language") end
            if r.key=="showMediaInfo" then title=title.."   ·   I" end
            if r.key=="showStats" then title=title.."   ·   S" end
            local base=stacked and 76 or (tight and 42 or 54)
            local hintW=w-(r.type=="bool" and 62 or 0)
            local hintH=0
            if hint~="" then
                local chars=utf8.len(hint) or #hint
                local pixels=chars*8+(#hint-chars)*3
                hintH=math.max(1,math.ceil(pixels/math.max(60,hintW-18)))*15+4
            end
            add(base+hintH,function(layer,top,rh)
                local mid=top+(stacked and 16 or base/2)-(hint~="" and (stacked and 0 or 3) or 0)
                if r.type=="action" then
                    action(layer,"configChanged",{key=r.key,value="1"},0,top+8,math.min(210,w),34,title,muted)
                else
                    local fieldW=stacked and w or (r.type=="bool" and 52 or
                        math.floor(w*(r.type=="number" and .58 or r.type=="int" and .31 or .46)))
                    local labelW=stacked and w or w-fieldW-12
                    label(layer,title,0,mid,labelW,narrow and 17 or 18,white)
                    field(layer,r,w-fieldW,stacked and top+51 or mid,fieldW)
                    if hint~="" then
                        layer.add("text",0,stacked and top+72 or mid+14,hintW,hintH,
                            {content=hint,size=14,textAlign="left",color=muted,wrap=true})
                    end
                end
                layer.rect(0,top+rh-1,w,1,"lineSubtle",.78,false,0)
            end)
        end
    end
    viewportScroll(c,"settingsScroll_"..page,x,y,w+16,h,total+6,input,function(layer,pos)
        for _,r in ipairs(rows) do
            if r.y+r.h>pos and r.y<pos+h then r.draw(layer,r.y,r.h) end
        end
    end)
end

skin.surfaces.settings.render=function()
    local width,height=ui.getWindowSize()
    local input=ui.getInput()
    local status=(ui.getData("settingsStatus") or {})[1] or {}
    local cfg=skin.surfaces.settings
    local c=canvas(width,height,identity,identity,identity)
    if width<160 or height<128 then return c.finish() end
    local small=width<700 or height<460
    local margin=small and 6 or 18
    local w=math.min(cfg.maxWidth,width-margin*2)
    local h=math.min(cfg.maxHeight,height-margin*2)
    local x,y=math.floor((width-w)/2),math.floor((height-h)/2)
    local nav=small and 0 or (w<820 and 164 or cfg.navWidth)
    local pad=small and 14 or cfg.paddingX
    local head=small and 48 or 62
    local foot=small and 44 or 56
    local page=state.get("settingsPage")
    if not pages[page] then page="general" end
    if status.opening=="true" or state.get("resetPending")~=page then state.set("resetPending","") end
    if not input.down then state.set("dragRegion","") end
    local bodyY=y+head
    local bodyH=h-head-foot
    local right=x+w-pad
    local contentX=x+nav+pad
    local contentW=right-contentX
    local mid=y+head/2

    c.rect(0,0,width,height,"bgVoid",cfg.overlayAlpha,false,0)
    c.rect(x,y,w,h,"#080F24",.99,false,11)
    c.rect(x,y,w,head,"#0C1833",1,false,11)
    c.rect(x,y+head-12,w,12,"#0C1833",1,false,0)
    c.rect(x,y,w,h,cyan,.13,true,11,5)
    c.rect(x,y,w,h,"#4CA5EF",.84,true,11,1.5)
    c.rail(x+1,bodyY,w-2,"panelHeader",2)
    c.add("button",x+pad-3,mid-15,30,30,{icon="settings",theme=cyan,checked=true,text=""})
    if not small or w>440 then label(c,ui.tr("Settings"),x+pad+36,mid,136,small and 19 or 23) end
    local closeX=right-9
    c.line(closeX-6,mid-6,closeX+6,mid+6,muted,2)
    c.line(closeX-6,mid+6,closeX+6,mid-6,muted,2)
    c.hit("closeSettings",nil,closeX-17,mid-17,34,34)

    if small then
        local opts={}
        for _,group in ipairs(groups) do
            for i=2,#group do
                local id=group[i]
                opts[#opts+1]={value=id,label=ui.tr(pages[id][1])}
            end
        end
        local start=w>440 and x+162 or x+pad+34
        c.add("combo",start,mid-16,math.min(222,closeX-start-22),32,
            {id="settingsPage",value=page,action="setUiState",options=opts,chevron=true,
             background="#102240",border="#36537A",textColor=white,size=16,rounding=6})
    else
        c.rect(x+1,bodyY+1,nav-1,bodyH-1,"#09142A",1,false,0)
        c.rect(x+nav,bodyY+1,1,bodyH-1,"lineSubtle",1,false,0)
        local groupH=bodyH>=480 and 30 or 24
        local navH=math.min(42,math.max(32,math.floor((bodyH-4*groupH-16)/10)))
        viewportScroll(c,"settingsNav",x+1,bodyY+2,nav-1,bodyH-4,10*navH+4*groupH+12,input,
            function(layer)
                local top=4
                for _,group in ipairs(groups) do
                    label(layer,ui.tr(group[1]),22,top+groupH*.53,nav-40,15,"#93ACD2")
                    top=top+groupH
                    for i=2,#group do
                        local id=group[i]
                        local active=page==id
                        local ink=active and cyan or "#C2D2ED"
                        if active then
                            layer.rect(11,top+1,nav-24,navH-2,cyan,.11,false,6)
                            layer.rect(11,top+7,3,navH-14,cyan,1,false,2)
                        end
                        navIcon(layer,id,25,top+navH/2-9,ink)
                        label(layer,ui.tr(pages[id][1]),55,top+navH/2,nav-72,18,ink)
                        layer.hit("setUiState",{key="settingsPage",value=id},11,top+1,nav-24,navH-2)
                        top=top+navH
                    end
                end
            end)
        label(c,ui.tr(pages[page][1]),contentX,bodyY+24,contentW,22)
        label(c,ui.tr(pages[page][2]),contentX,bodyY+49,contentW,15,muted)
        c.rect(contentX,bodyY+68,contentW,1,"lineSubtle",1,false,0)
    end
    local dy=small and 6 or 71
    settingsBody(c,page,contentX,bodyY+dy,contentW-4,bodyH-dy-6,status,input)

    local bottom=y+h-foot
    c.rect(x+1,bottom,w-2,1,"accentSecondary",.38,false,0)
    local fy=bottom+foot/2
    local pending=state.get("resetPending")==page
    if pending then
        if w>430 then label(c,ui.tr("Reset this page?"),x+pad,fy,w-268,16,white) end
        local bw=math.min(108,(w-pad*2-10)/2)
        action(c,"setUiState",{key="resetPending",value=""},right-bw*2-10,fy-16,bw,32,ui.tr("Cancel"),muted)
        action(c,"resetSettingsPage",{group=page},right-bw,fy-16,bw,32,ui.tr("Reset"),"stateWarning")
        if input.clicked then state.set("resetPending","") end
    else
        local message=({saved="Saved",error="Save failed",reset="Defaults restored"})[status.feedback] or "Auto-save"
        local color=status.feedback=="error" and "stateError" or "#62E6C7"
        local bw=w<430 and 102 or 166
        local sx=x+pad
        if status.feedback=="error" then
            c.line(sx+7,fy-7,sx+7,fy+1,color,2)
            c.dot(sx+7,fy+6,1.6,color)
        else
            c.line(sx,fy,sx+5,fy+5,color,2)
            c.line(sx+5,fy+5,sx+14,fy-5,color,2)
        end
        label(c,ui.tr(message),sx+24,fy,math.max(1,w-2*pad-bw-33),15,color)
        action(c,"setUiState",{key="resetPending",value=page},right-bw,fy-16,bw,32,
            ui.tr(w<430 and "Reset" or "Reset this page"),muted)
    end
    return c.finish()
end

-- Super resolution. Panels use the local coordinates of mockup_super_resolution*.svg.
local srGreen,srRed,srLine="#51EDC1","#FF91AB","#263955"
local function srPanel(root,m,x,y,w,h,s)
    local scale=function(v) return v*s end
    local c=canvas(w*s,h*s,scale,scale,scale)
    c.s=s
    c.mouse={x=(m.mouse.x-x)/s,y=(m.mouse.y-y)/s,clicked=m.mouse.clicked,down=m.mouse.down}
    function c.write(a,b,width,str,size,ink,align,font)
        local fs=math.max(12,size*s*(font=="mono" and 1 or 1.08))
        c.add("text",a,b-fs*.66/s,width,fs*1.32/s,{content=str,size=fs,font=font or "body",
            color=ink or white,ellipsis=true,textAlign=align or "left"})
    end
    function c.key(a,b,width,height,caption,name,payload,color,selected,primary)
        local hover=name and over(c.mouse,a,b,width,height)
        local ink=color or white
        if primary then
            c.add("rectGradient",a,b,width,height,{colorTop=hover and "#94FAFF" or "#4AF4FF",
                colorBottom="#00C9FB",direction="horizontal",rounding=8*s})
            ink="#03182D"
        else
            c.rect(a,b,width,height,selected and ink or "#0D1B35",selected and (hover and .23 or .13) or 1,false,8)
            c.rect(a,b,width,height,selected and ink or hover and cyan or "#355277",1,true,8,1.25)
        end
        local icon=name=="srStart" or name=="srPlayResult" or name=="srCancel" or name=="srAgain" or
                   name=="srOpenFolder" or name=="srBack"
        local offset=icon and 30 or 0
        local size=primary and 27 or 22
        if icon then
            local chars=utf8.len(caption)
            local tw=math.min(width-42,chars*size*(#caption>chars and .7 or .34))
            local ix,iy=a+(width-tw)/2-15,b+height/2
            local pen=glyph(c,ix,iy,1,name=="srBack" and cyan or ink)
            if name=="srPlayResult" then toolIcon(c,"play",ix,iy,22,ink)
            elseif name=="srStart" then
                pen(-2,-11,1,-3,9,0,1,3,-2,11,-5,3,-13,0,-5,-3,-2,-11)
                pen(7,-12,7,-6);pen(4,-9,10,-9)
            elseif name=="srCancel" then c.rect(ix-7,iy-7,14,14,ink,1,false,3)
            elseif name=="srAgain" then
                pen(-9,-8,-9,-1,-2,-1);pen(-9,-1,-6,-7,0,-9,6,-7,9,-2,9,3,5,8,-2,9,-7,6)
            elseif name=="srOpenFolder" then
                pen(-11,-9,-4,-9,0,-5,11,-5,11,8,-11,8,-11,-9);pen(-11,-1,11,-1)
            else pen(0,-7,-7,0,0,7);pen(-7,0,10,0) end
        end
        c.write(a+offset+4,b+height/2,width-offset-8,caption,size,ink,"center")
        if name then c.hit(name,payload,a,b,width,height) end
    end
    function c.mount()
        root.add("scroll",x,y,w*s,h*s,{contentHeight=h*s,c.finish()})
    end
    return c
end

local function srArrow(c,x,y)
    glyph(c,x,y,1,"#819AC0")(-10,0,9,0,3,-6,9,0,3,6)
end

local function srSettings(c,m)
    local d,t=m.d,c.write
    navIcon(c,"general",3,36,violet)
    t(38,44,530,ui.tr("Enhancement settings"),26)
    local function combo(x,y,w,id,value,options)
        c.add("combo",x,y,w,44,{id="sr"..id,action="srSet"..id,value=value,options=options,
            chevron=true,background="#091529",border="#355277",textColor=white,size=math.max(12,c.s*22),rounding=7*c.s})
    end
    t(0,96,106,ui.tr("Model"),20)
    local models={{value="4",label=ui.tr("Built-in").."   general-x4v3 · 4×"}}
    if d.modelSource=="external" then models[2]={value="external",label=d.modelName} end
    combo(109,74,323,"Model",models[2] and "external" or "4",models)
    c.key(446,74,138,44,ui.tr("Import ONNX"),"srChooseModel")
    c.line(0,139,584,139,srLine,1.4)
    t(0,167,230,ui.tr("Output resolution"),21)
    t(234,167,350,ui.tr("Keep aspect ratio, pad if needed"),18,muted,"right")
    local modes={{"source","Source size"},{"native","Native model size"},{"720p","720p"},
                 {"1080p","1080p"},{"4k","4K · 3840 × 2160"},{"custom","Custom"}}
    for i,pair in ipairs(modes) do
        local selected=d.resolutionMode==pair[1]
        c.key((i-1)%3*198,192+((i-1)//3)*53,188,42,ui.tr(pair[2]),"srSetResolution",
              {value=pair[1]},selected and cyan or white,selected)
    end
    c.rect(0,306,584,70,"#050F20",.8,false,7)
    if d.resolutionMode=="custom" then
        for i,f in ipairs({"Width","Height"}) do
            local x=(i-1)*292
            t(x+18,341,102,ui.tr(f),20,muted)
            c.add("numberInput",x+120,319,152,44,{id="sr"..f,action="srSet"..f,value=tonumber(d["custom"..f]),
                min=2,max=8192,background="#0D1B35",border="#355277",textColor=white,rounding=6*c.s,size=20*c.s})
        end
    else
        local stages={{ui.tr("Source frame"),m.size,white},{ui.tr("AI upscale").." "..m.factor,m.intermediate,violet},
                      {ui.tr("Final output"),m.output,cyan}}
        for i,stage in ipairs(stages) do
            local x=(i-1)*197
            t(x,326,190,stage[1],18,muted,"center")
            t(x,353,190,stage[2],20,stage[3],"center","mono")
            if i<3 then srArrow(c,x+194,341) end
        end
    end
    t(0,410,282,ui.tr("Inference device"),20,muted)
    t(302,410,282,ui.tr("Audio processing"),20,muted)
    combo(0,430,282,"Device",d.device,{{value="auto",label=ui.tr(d.autoDeviceLabel)},{value="cpu",label=ui.tr("CPU (slow)")}})
    combo(302,430,282,"Audio",d.audioMode,{{value="copy",label=ui.tr("Keep original audio")},{value="aac",label=ui.tr("Convert to AAC / MP4")}})
    local on=d.hardwareEncode=="true"
    local col=on and cyan or muted
    c.rect(3,500,18,18,col,1,true,3,2);c.rect(8,505,8,8,col,1,true,1,2)
    for _,n in ipairs({8,16}) do
        c.line(n,497,n,500,col,2);c.line(n,518,n,521,col,2)
        c.line(0,501+n,3,501+n,col,2);c.line(21,501+n,24,501+n,col,2)
    end
    t(37,509,174,ui.tr("Hardware Encoding"),20)
    t(215,509,305,on and ui.tr("H.264 · Software fallback") or "H.264 · libx264 · CRF 18",18,muted,"right")
    c.rect(533,496,51,26,on and cyan or "#41516E",1,false,13)
    c.dot(on and 571 or 546,509,10,"#F2FCFF")
    c.hit("srSetHardwareEncode",{value=tostring(not on)},0,487,584,44)
end

local function srGraphs(c)
    local samples=ui.getData("srSamples") or {}
    c.line(287,473,287,517,srLine,1.5)
    for i,key in ipairs({"cpu","memory"}) do
        local x=i==1 and 0 or 317
        local ink=i==1 and cyan or violet
        local value=tonumber((samples[#samples] or {})[key]) or -1
        c.write(x,478,110,ui.tr(i==1 and "CPU usage" or "Memory"),18,muted)
        c.write(x,506,110,value<0 and "—" or i==1 and string.format("%.1f%%",value) or fileSizeLabel(value),23,ink,"left","mono")
        local peak=i==1 and 100 or 1
        for _,row in ipairs(samples) do peak=math.max(peak,tonumber(row[key])) end
        local a,b=x+113,i==1 and 256 or 574
        for k=0,2 do c.line(a,474+19*k,b,474+19*k,srLine,1.4) end
        local prev
        for k,row in ipairs(samples) do
            local v=tonumber(row[key])
            local px=b-(#samples-k)*(b-a)/29
            local py=512-36*v/peak
            if v>=0 then
                if prev then c.line(prev[1],prev[2],px,py,ink,2) end
                if k==#samples then c.dot(px,py,3,ink) end
                prev={px,py}
            else prev=nil end
        end
    end
end

local function srViewer(c,m,x,y,w,h,expanded)
    local d,t,input=m.d,c.write,c.mouse
    local live=m.running and d.liveReady=="true"
    local comparing=not m.running and d.comparisonReady=="true"
    local split=tonumber(state.get("srSplit")) or .5
    local bar=y+h+28
    local duration,ts=tonumber(d.seconds),tonumber(d.position)
    local start,span=x+74,w-180
    if duration>=3600 then start,span=x+108,w-248 end
    local aspect=tonumber(d.width)*tonumber(d.sourceSar)/math.max(1,tonumber(d.height))
    local outer=m.done and comparing and tonumber(d.outputAspect) or aspect
    if not outer or outer<=0 then outer=w/h end
    local pw=math.min(w,h*outer)
    local ph=pw/outer
    local dx,dy=x+(w-pw)/2,y+(h-ph)/2
    local contentW=aspect>0 and math.min(pw,ph*aspect) or pw
    local contentX=x+(w-contentW)/2
    if input.clicked and not m.running then
        if comparing and over(input,x,y,w,h) then state.set("srDrag","divider")
        elseif duration>0 and over(input,start-9,bar-18,span+18,36) then state.set("srDrag","seek") end
    end
    if input.down and not m.running then
        if state.get("srDrag")=="divider" then
            split=math.max(.04,math.min(.96,(input.x-contentX)/contentW))
            state.set("srSplit",tostring(split))
        elseif state.get("srDrag")=="seek" then
            local target=math.max(0,math.min(1,(input.x-start)/span))*duration
            if math.abs(target-ts)>.0001 then events.emit("srSeek",{value=tostring(target)}) end
            ts=target
        end
    end
    c.rect(x,y,w,h,"#03091A",1,false,10)
    if live or d.previewReady=="true" then
        local path=live and "texture:srLive" or comparing and "texture:srEnhanced" or "texture:srPreview"
        c.add("image",dx,dy,pw,ph,{path=path,rounding=8*c.s})
        if comparing then
            -- Clip the original without stretching either frame. For padded exports,
            -- fit it inside the output canvas using the same display aspect ratio.
            local left=canvas(w*c.s,h*c.s,identity,identity,identity)
            local contentH=contentW/aspect
            local mid=contentX+contentW*split
            left.rect((dx-x)*c.s,(dy-y)*c.s,pw*c.s,ph*c.s,"#000000",1,false,8*c.s)
            left.add("image",(contentX-x)*c.s,(h-contentH)*c.s/2,contentW*c.s,contentH*c.s,{path="texture:srPreview",rounding=8*c.s})
            c.add("scroll",x,y,mid-x,h,{id="srWipe",contentHeight=h*c.s,left.finish()})
            c.line(mid,dy,mid,dy+ph,"#F4FCFF",2)
            c.dot(mid,y+h/2,18,"#F4FCFF")
            for _,sign in ipairs({-1,1}) do glyph(c,mid,y+h/2,sign,"#0A2142")(3,-6,9,0,3,6) end
        end
        local function tag(xx,ww,str,ink)
            c.rect(xx,y+14,ww,32,"#060F25",.95,false,6)
            t(xx+3,y+30,ww-6,str,18,ink,"center")
        end
        tag(x+14,m.running and 190 or 105,live and ui.tr("Enhancing").." · "..m.output or ui.tr("Source frame"),live and srGreen or cyan)
        if comparing then tag(x+w-136,122,ui.tr("AI enhanced"),violet) end
    elseif not m.running and d.path=="" then
        local hot=over(input,x,y,w,h)
        c.rect(x+18,y+18,w-36,h-36,cyan,hot and .09 or .025,false,8)
        local line=glyph(c,x+w/2,y+h/2-36,1.5,cyan)
        line(-15,0,15,0);line(0,-15,0,15)
        t(x,y+h/2+24,w,ui.tr("Drop a video here or click to select"),24,hot and cyan or white,"center")
        t(x,y+h/2+62,w,"MP4   ·   MKV   ·   MOV   ·   AVI   ·   WebM   ·   M4V   ·   TS",16,muted,"center")
        c.hit("srChooseFile",nil,x,y,w,h)
    elseif m.running then
        t(x,y+h/2,w,ui.tr("Waiting for the first frame"),21,muted,"center")
    end
    if not m.running and d.path~="" and (d.comparing=="true" or d.previewError~="" or d.previewReady~="true") then
        local problem=d.previewError~="" or (d.error~="" and d.previewReady~="true")
        local message=problem and ui.tr("Preview unavailable · View diagnostics") or
            ui.tr((m.done or d.previewReady~="true") and "Reading frame…" or "Enhancing frame…")
        c.rect(x+12,y+h-50,w-24,38,"#061027",.9,false,6)
        t(x+16,y+h-31,w-32,message,18,problem and srRed or cyan,"center")
        if problem then c.hit("srDetails",nil,x,y+h-55,w,55) end
    end
    c.rect(x,y,w,h,"#435578",1,true,10,1.2)
    if m.running then
        t(x,bar,w*.48,ui.tr("Source progress"),20,muted)
        t(x+w*.48,bar,w*.52,mergeTime(tonumber(d.sourceSeconds)).." / "..m.duration,20,white,"right","mono")
        return
    end
    t(x,bar,start-x-6,mergeTime(ts),19,white,"left","mono")
    t(start+span+4,bar,x+w-39-start-span,m.duration,18,muted,"center","mono")
    c.rect(start,bar-2,span,4,"#2F496D",1,false,2)
    local length=duration>0 and math.min(1,ts/duration)*span or 0
    if length>0 then c.add("rectGradient",start,bar-2,length,4,{colorTop=cyan,colorBottom=violet,direction="horizontal"}) end
    if duration>0 then c.dot(start+length,bar,6,white) end
    local col=over(input,x+w-35,bar-18,36,36) and cyan or muted
    for _,i in ipairs({-1,1}) do
        for _,j in ipairs({-1,1}) do
            local a,b=x+w-13+i*10,bar+j*10
            local sign=expanded and -1 or 1
            if expanded then a,b=a-i*6,b-j*6 end
            c.line(a,b,a-sign*i*6,b,col,2);c.line(a,b,a,b-sign*j*6,col,2)
        end
    end
    if expanded or d.previewReady=="true" then
        c.hit("setUiState",{key="srExpanded",value=expanded and "" or "yes"},x+w-35,bar-19,38,38)
    end
end

local function srLeft(c,m,w)
    local d,t=m.d,c.write
    if m.running then navIcon(c,"picture",2,36,cyan)
    else
        local pen=glyph(c,12,44,1,cyan)
        pen(-4,-9,-10,-9,-10,9,-4,9);pen(4,-9,10,-9,10,9,4,9)
        pen(0,-13,0,13);pen(-10,0,-4,0);pen(4,0,10,0)
    end
    t(37,44,165,ui.tr(m.leftTitle),27)
    if m.running or m.done then t(235,44,w-235,d.fileName,20,muted,"right")
    else
        t(204,44,w-339,d.path~="" and d.fileName or "",19,muted)
        c.key(w-117,24,117,39,ui.tr(d.path~="" and "Replace" or "Choose video"),"srChooseFile")
    end
    srViewer(c,m,0,m.done and 70 or 76,w,m.done and 432 or 324)
    if m.done then return end
    c.line(0,455,w,455,srLine,1.5)
    if m.running then srGraphs(c);return end
    local info={{0,178,"Source resolution",m.size},{185,112,"Frame rate",m.fps},
                {305,138,"Video codec",m.codec},{453,123,"File size",fileSizeLabel(d.sourceBytes)}}
    for _,row in ipairs(info) do
        t(row[1],480,row[2],ui.tr(row[3]),18,muted)
        t(row[1],510,row[2],row[4],22)
    end
end

local function srProgress(c,m)
    local d,t=m.d,c.write
    glyph(c,12,44,1,violet)(-12,0,-6,0,-3,-10,2,10,6,-3,9,0,12,0)
    t(37,44,280,ui.tr("Processing progress"),26)
    t(320,44,264,(d.modelSource=="builtin" and "general-x4v3" or d.modelName).." · "..m.factor,19,muted,"right")
    local step=({loading=2,processing=3,finalizing=4})[d.phase] or 1
    local progress=math.max(0,math.min(.999,tonumber(d.progress)))
    if d.phase=="cancelling" then
        t(0,120,584,ui.tr("Cancelling..."),23,srRed,"center")
    else
        c.line(54,106,528,106,srLine,3)
        if step>1 then c.line(54,106,54+158*(step-1),106,cyan,3) end
        for i,title in ipairs({"Check video","Load model","Enhance & encode","Save file"}) do
            local x=54+(i-1)*158
            local col=i<step and cyan or i==step and violet or muted
            if i==step then c.dot(x,106,17,"#35265E") end
            c.dot(x,106,i<step and 12 or 9,i>step and "#495A7A" or col)
            if i<step then glyph(c,x,106,.88,"#051827")(-7,0,-2,5,7,-5) end
            t(x-78,141,156,ui.tr(title),19,col,"center")
        end
    end
    t(0,203,295,ui.tr("Overall progress"),24)
    t(296,193,288,string.format("%.1f%%",100*progress),56,cyan,"right","mono")
    c.rect(0,234,584,13,srLine,1,false,6)
    if progress>0 then c.add("rectGradient",0,234,584*progress,13,
        {colorTop=cyan,colorBottom=violet,direction="horizontal",rounding=6*c.s}) end
    local elapsed=m.elapsed
    local total=tonumber(d.sourceFrames)
    local estimated=total<=0
    if estimated then total=math.floor(tonumber(d.taskDuration)*tonumber(d.rate)+.5) end
    local function metric(x,y,w,key,value,ink)
        t(x,y,w,ui.tr(key),18,muted)
        t(x,y+31,w,value,26,ink,"left","mono")
    end
    metric(0,283,224,"Frames processed",d.frames..(total>0 and total>=m.frames and (estimated and " / ~" or " / ")..total or ""))
    metric(232,283,190,"Processing speed",m.speed)
    metric(434,283,150,"Real-time rate",elapsed>0 and string.format("%.3f×",tonumber(d.sourceSeconds)/elapsed) or "—")
    metric(0,367,220,"Elapsed time",mergeTime(elapsed))
    metric(232,367,193,"Time remaining",progress>0 and m.frames>=3 and mergeTime(math.ceil(elapsed*(1-progress)/progress)) or "—",cyan)
    if d.phase=="audio_preflight" then metric(434,367,150,"Audio check",mergeTime(tonumber(d.audioCheckedSeconds))) end
    c.line(0,433,584,433,srLine,1.4)
    local function status(x,w,key,on,value)
        c.dot(x+5,472,5,on and srGreen or "#5E708C")
        t(x+20,472,w-20,ui.tr(key),19,on and srGreen or muted)
        t(x,507,w,on and value or ui.tr("Inactive"),20,on and white or muted)
    end
    local device=d.actualDevice:match("^%S+")
    status(0,160,"Inference device",device~=nil,device=="CoreML" and "Core ML" or device)
    status(165,145,"HW decode",d.hwDecoding=="true",m.codec)
    status(315,139,"HW encode",d.hwEncoding=="true","H.264")
    status(460,124,"Zero-copy",false)
end

local function srResult(c,m)
    local d,t=m.d,c.write
    c.dot(26,68,26,"#103136")
    glyph(c,26,68,1.4,srGreen)(-9,0,-2,6,10,-7)
    t(71,68,230,ui.tr("Upscale complete"),32)
    t(301,68,79,"100%",24,srGreen,"right","mono")
    t(0,126,218,d.fileName,21)
    t(218,126,162,m.duration.." · "..m.fps,19,muted,"right")
    c.line(0,155,380,155,srLine,1.5)
    for i,row in ipairs({{"Resolution",m.size,m.output},{"File size",fileSizeLabel(d.sourceBytes),fileSizeLabel(d.bytes)}}) do
        local y=185+(i-1)*79
        t(0,y,380,ui.tr(row[1]),18,muted)
        t(0,y+34,170,row[2],20,muted,"left","mono")
        srArrow(c,188,y+34)
        t(205,y+34,175,row[3],20,cyan,"right","mono")
    end
    c.line(0,332,380,332,srLine,1.5)
    for i,row in ipairs({{"Elapsed time",mergeTime(m.elapsed)},{"Average speed",m.speed},
                         {"Completed frames",d.frames},{"Video / audio","H.264"..m.audio}}) do
        local y=329+43*i
        t(0,y,188,ui.tr(row[1]),20,muted)
        t(189,y,191,row[2],21,white,"right")
    end
end

local function srFooter(c,m)
    local d,t=m.d,c.write
    local limit=m.done and 633 or 944
    local pen=glyph(c,12,47,1,cyan)
    pen(-11,-9,-4,-9,0,-5,11,-5,11,8,-11,8,-11,-9);pen(-11,-1,11,-1)
    t(37,46,117,ui.tr(m.done and "Saved to" or "Output folder"),23)
    t(159,46,limit-159,d.outputDir,19,muted,"left","mono")
    if m.done then
        t(0,94,limit,d.outputFile,20,white,"left","mono")
        t(0,127,m.notice and 445 or limit,m.notice or ui.tr("Original retained"),18,m.notice and srRed or muted)
        c.key(642,53,170,58,ui.tr("PROCESS AGAIN"),"srAgain")
        c.key(828,53,185,58,ui.tr("Open folder"),"srOpenFolder",nil,violet,true)
        c.key(1029,53,219,58,ui.tr("Play output"),"srPlayResult",nil,cyan,true,true)
    else
        c.line(0,76,944,76,srLine,1.5)
        if m.running then
            t(0,115,430,m.output.." · H.264 · "..m.audioLabel,21)
            t(441,115,500,ui.tr("Cancel removes temporary files, keeping the original"),18,muted)
            c.key(1002,33,246,53,ui.tr(d.phase=="cancelling" and "Cancelling..." or "CANCEL TASK"),
                  "srCancel",nil,srRed,true)
        else
            t(0,115,125,ui.tr("Expected output"),19,muted)
            t(134,115,370,m.plan,21)
            if not m.notice then t(510,115,434,ui.tr("Main video and default audio only"),18,muted) end
            local ready=d.canStart=="true"
            c.key(1002,m.notice and 33 or 51,246,63,ui.tr("Start upscale"),ready and "srStart" or nil,nil,
                ready and cyan or muted,ready,ready)
            if m.notice then t(0,143,985,m.notice,17,ready and "stateWarning" or srRed) end
        end
    end
    if m.running or m.notice then
        local x=m.done and 448 or 1002
        t(x,126,200+(m.done and 0 or 46),ui.tr("Diagnostics"),19,muted,"center")
        c.hit("srDetails",nil,x,107,200+(m.done and 0 or 46),38)
    end
end

local function srModel(d)
    local m={d=d,mouse=ui.getInput(),running=d.running=="true",done=d.phase=="done",elapsed=tonumber(d.elapsed),
             frames=tonumber(d.frames),duration=tonumber(d.seconds)>0 and mergeTime(tonumber(d.seconds)) or "—"}
    m.leftTitle=m.running and "Current frame" or m.done and "Compare results" or "Frame comparison"
    m.rightTitle=m.running and "Processing progress" or m.done and "Upscale complete" or "Enhancement settings"
    m.speed=m.elapsed>0 and m.frames>0 and string.format("%.1f fps",m.frames/m.elapsed) or "—"
    m.fps=tonumber(d.rate)>0 and string.format("%.4g fps",tonumber(d.rate)) or "—"
    m.codec=({h264="H.264",hevc="H.265",mpeg4="MPEG-4",[""]="—"})[d.sourceCodec] or d.sourceCodec:upper()
    m.factor=d.scale=="0" and "" or d.scale.."×"
    m.size=d.width~="0" and d.width.." × "..d.height or "—"
    m.intermediate=d.scale=="0" and "—" or d.intermediateSize
    m.output=d.outputSize=="Pending model inference" and "—" or d.outputSize
    m.audio=d.sourceAudio~="" and (" / "..(d.audioMode=="aac" and "AAC" or d.sourceAudio:upper())) or ""
    m.audioLabel=ui.tr(d.sourceAudio=="" and "Video only" or d.audioMode=="copy" and "Keep original audio" or "AAC")
    local container=d.audioMode=="aac" or d.sourceAudio=="" or d.sourceAudio=="aac"
    m.plan=d.width=="0" and "—" or ((d.resolutionMode=="4k" and "4K" or m.output).." · H.264"..m.audio..
        (container and " · MP4" or " · MP4 / MKV"))
    if m.done then
        m.notice=d.operationError~="" and ui.tr(d.operationError) or d.taskError~="" and ui.tr(d.taskError) or nil
    elseif not m.running then
        m.notice=d.runtimeReady~="true" and ui.tr("ONNX Runtime is unavailable") or d.error~="" and ui.tr(d.error) or nil
    end
    return m
end

local function srCompact(root,m,width,height)
    local d=m.d
    local right=state.get("srTab")=="right"
    local wide=m.done and not right
    local w=right and (m.done and 380 or 584) or wide and 768 or 576
    local s=math.min((width-38)/w,math.max(.66,math.min(.98,(height-143)/554)))
    local viewH=math.max(20,height-135)
    if not m.running then action(root,"srBack",nil,9,8,84,29,ui.tr("BACK HOME"),muted) end
    label(root,ui.tr("Video super resolution"),97,23,width-194,21,white,"center")
    action(root,"srDetails",nil,width-93,8,84,29,ui.tr("Diagnostics"),muted)
    for i,tab in ipairs({m.leftTitle,m.rightTitle}) do
        action(root,"setUiState",{key="srTab",value=i==1 and "left" or "right"},9+(i-1)*(width-12)/2,45,
            (width-24)/2,29,ui.tr(tab),(right==(i==2)) and cyan or muted)
    end
    shell(root,8,80,width-16,viewH,.55,right)
    viewportScroll(root,"srBody",14,84,width-28,viewH-8,554*s,m.mouse,function(layer,pos)
        local x=(width-28-w*s)/2
        local y=math.max(0,(viewH-8-554*s)/2)-pos
        local c=srPanel(layer,m,x,y,w,554,s)
        c.mouse.x,c.mouse.y=c.mouse.x-14/s,c.mouse.y-84/s
        c.mouse.clicked=m.mouse.clicked and over(m.mouse,14,84,width-28,viewH-8)
        if not right then srLeft(c,m,w) elseif m.done then srResult(c,m) else srSettings(c,m) end
        c.mount()
    end)
    local y=height-44
    if m.done then
        for i,row in ipairs({{"srAgain","PROCESS AGAIN"},{"srOpenFolder","Open folder"},{"srPlayResult","Play output"}}) do
            action(root,row[1],nil,9+(i-1)*(width-12)/3,y,(width-30)/3,34,ui.tr(row[2]),i==3 and cyan or muted)
        end
    else
        label(root,m.notice or (m.running and m.output or m.plan).." · "..d.outputDir,10,y+17,width-156,15,m.notice and srRed or muted)
        if m.running then action(root,"srCancel",nil,width-135,y,126,34,ui.tr("CANCEL TASK"),srRed)
        elseif d.canStart=="true" then action(root,"srStart",nil,width-135,y,126,34,ui.tr("Start upscale"))
        else label(root,ui.tr("Start upscale"),width-135,y+17,126,16,"textMuted","center") end
    end
end

local function render_super_resolution()
    local width,height=ui.getWindowSize()
    local root=canvas(width,height,identity,identity,identity)
    local d=(ui.getData("superResolution") or {})[1]
    if not d or width<240 or height<150 then return root.finish() end
    local m=srModel(d)
    local small=width<870 or height<540
    local s=math.min(1.6,width/1440,height/900)
    local x,y=(width-1440*s)/2,(height-900*s)/2
    if not m.mouse.down then state.set("srDrag","");state.set("dragRegion","") end
    if d.path=="" or m.running then state.set("srExpanded","") end
    if state.get("srPath")~=d.path then
        state.set("srPath",d.path);state.set("srSplit","0.5");state.set("srDrag","")
    end
    local phase=m.running and "working" or d.phase
    if state.get("srPhase")~=phase then
        if d.phase=="idle" or m.done or m.running then
            state.set("srTab",m.running and "right" or "left");state.set("srBody","0")
        end
        state.set("srPhase",phase)
    end
    toolBackdrop(root,width,height,s,small)
    if d.phase=="failed" or d.phase=="cancelled" then
        local w,h=math.min(690,width-20),math.min(300,height-16)
        local a,b=(width-w)/2,(height-h)/2
        local failed=d.phase=="failed"
        shell(root,a,b,w,h,.65,true)
        label(root,ui.tr(failed and "Upscale failed" or "CANCELLED"),a,b+h*.22,w,28,failed and srRed or muted,"center")
        label(root,d.taskError~="" and ui.tr(d.taskError) or ui.tr("Original retained"),a+18,b+h*.44,w-36,17,white,"center")
        action(root,"srDetails",nil,a+w*.3,b+h*.53,w*.4,30,ui.tr("Diagnostics"),muted)
        action(root,"srAgain",nil,a+22,b+h*.74,w*.56-28,36,ui.tr("EDIT AND RETRY"))
        action(root,"srBack",nil,a+w*.56,b+h*.74,w*.44-22,36,ui.tr("BACK HOME"),muted)
    elseif state.get("srExpanded")=="yes" then
        local z=math.max(.6,math.min(1.4,width/900))
        local c=srPanel(root,m,0,0,width/z,height/z,z)
        srViewer(c,m,16,16,width/z-32,height/z-80,true)
        c.mount()
    elseif small then srCompact(root,m,width,height)
    else
        local function panel(a,b,w,h,history,gradient)
            shell(root,x+s*a,y+s*b,s*w,s*h,s*.82,history,gradient)
        end
        local function section(a,b,w,h)
            return srPanel(root,m,x+a*s,y+b*s,w,h,s)
        end
        local top=section(0,0,1440,108)
        for _,sign in ipairs({-1,1}) do
            local pen=glyph(top,720,60,1,sign<0 and "#187DA4" or "#7744BF")
            pen(sign*159,-4,sign*216,-4,sign*228,8,sign*370,8)
            pen(sign*186,5,sign*207,5,sign*219,17,sign*318,17)
            top.dot(720+sign*370,68,3,sign<0 and cyan or violet)
            for _,v in ipairs({-1,1}) do
                local a,b=596+17*sign,60+17*v
                glyph(top,a,b,1.3,sign<0 and cyan or violet)(-10*sign,0,0,0,0,-10*v)
            end
        end
        local title=ui.tr("Video super resolution")
        top.write(624,60,248,title,utf8.len(title)>10 and 30 or 46,white,"center")
        top.write(1110,64,264,ui.tr(m.running and "Offline  ·  Settings locked" or m.done and "Offline  ·  Complete" or "Offline  ·  Single video"),19,muted,"right")
        glyph(top,596,60,1.2,violet)(0,-9,3,-3,9,0,3,3,0,9,-3,3,-9,0,-3,-3,0,-9)
        if m.running then
            top.dot(73,64,5,srGreen);top.write(90,64,230,ui.tr("Processing"),21,srGreen)
        else
            top.key(64,43,142,42,ui.tr("BACK HOME"),"srBack")
        end
        top.mount()
        local right=m.done and 920 or 728
        panel(64,108,right-88,554,false)
        panel(right,108,1376-right,554,true)
        root.rail(x+(right-24)*s,y+385*s,24*s,"primaryRail",2*s)
        root.dot(x+(right-24)*s,y+385*s,3*s,cyan)
        root.dot(x+right*s,y+385*s,3*s,violet)
        panel(64,684,1312,166,false,"primaryRail")
        local w=m.done and 768 or 576
        local left=section(96,108,w,554)
        srLeft(left,m,w);left.mount()
        local detail=section(m.done and 964 or 760,108,m.done and 380 or 584,554)
        if m.running then srProgress(detail,m) elseif m.done then srResult(detail,m) else srSettings(detail,m) end
        detail.mount()
        local footer=section(96,684,1248,166)
        srFooter(footer,m);footer.mount()
    end
    return root.finish()
end
skin.surfaces.superResolution = { render = render_super_resolution }

skin.surfaces.home.render = render_home
skin.surfaces.player = skin.surfaces.player or {}
skin.surfaces.player.render = render_player
skin.surfaces.statistics = { render = function()
    local width,height=ui.getWindowSize()
    local p=(ui.getData("player") or {})[1] or {}
    local stats=p.showStats=="true" and (ui.getData("statistics") or {})[1] or {}
    return ui.container(playback_layers(width,height,p,stats))
end }
skin.surfaces.merge = skin.surfaces.merge or {}
skin.surfaces.merge.render = render_merge
-- toast / opening / settings 的 render 都已在上面就地赋值，这里不再重复登记。
return skin
