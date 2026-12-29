-- Single-file FluxPlayer skin.
local skin = {
    schemaVersion = 1,
    id = "minimal-lua",
    name = "Minimal Lua",
    version = "1.0.0",
    author = "FluxPlayer",
    description = "Lua-driven minimal HomeScreen example.",
    compatibility = {
        skinApi = 1,
        surfaces = { "home", "opening", "player", "merge", "superResolution", "settings", "subtitle", "toast" },
    },
    roles = {
        background = {
            void = "#071018",
            canvas = "#0A1722",
            panel = "#0D2230",
            panelRaised = "#123142",
            panelTransparent = "rgba(13,34,48,0.92)",
            radialCenter = "#071018",
            radialMiddle = "#0A1722",
            radialOuter = "#071018",
            localButton = "#0D2230",
            mergeButton = "#123142",
            field = "#071018",
        },
        accent = {
            primary = "#31D7C8",
            primarySoft = "#68EADD",
            primaryDim = "#176B66",
            secondary = "#FFB84D",
            tertiary = "#FF6B6B",
        },
        text = {
            primary = "#F2FBFA",
            secondary = "#B8D7D4",
            muted = "#769996",
            disabled = "#405B59",
            topStatus = "#769996",
            panelDescription = "#B8D7D4",
            section = "#769996",
            fieldHint = "#769996",
            historyTitle = "#F2FBFA",
            historyDisabled = "#B8D7D4",
            footer = "#769996",
            separator = "#405B59",
            violetDim = "rgba(255,184,77,0.68)",
        },
        state = {
            recording = "#FF6B6B",
            warning = "#FFB84D",
            error = "#FF6B6B",
            success = "#31D7C8",
        },
        line = {
            subtle = "rgba(118,153,150,0.25)",
            primary = "rgba(49,215,200,0.72)",
            secondary = "rgba(255,184,77,0.68)",
            cyanDim = "rgba(49,215,200,0.70)",
            cyanHalf = "rgba(49,215,200,0.50)",
        },
    },
    gradients = {
        primaryRail = { "#31D7C8", "#68EADD" },
        dockEdge = { "rgba(49,215,200,0)", "#31D7C8", "#FFB84D", "rgba(255,184,77,0)" },
        panelHeader = { "rgba(49,215,200,0)", "#31D7C8", "#FFB84D", "rgba(255,184,77,0)" },
        homeRail = { "rgba(49,215,200,0)", "#31D7C8", "#FFB84D", "rgba(255,184,77,0)" },
        homeCyanBorder = { "#31D7C8", "rgba(49,215,200,0.50)", "rgba(49,215,200,0.12)" },
        homeVioletBorder = { "rgba(255,184,77,0.16)", "rgba(255,184,77,0.65)", "#FF6B6B" },
        homeEnergy = { "rgba(49,215,200,0)", "#31D7C8", "#F2FBFA", "#FFB84D", "rgba(255,184,77,0)" },
        homeBridge = { "rgba(49,215,200,0.50)", "rgba(255,184,77,0.50)" },
    },
    -- metrics 是 C++ 唯一读取的几何来源（用于 ApplyImGuiStyle 设置 ImGui 全局样式）。
    -- 界面尺寸不放这里：那是皮肤私有的 surfaces.<name> 数据。
    metrics = {
        radius = { panel = 8, popup = 5, button = 5 },
        spacing = { panelPadding = 18, controlGap = 8, rowGap = 5 },
        opacity = { popup = 0.97 },
    },
    surfaces = {
        home = {
            cardPaddingX = 32,
            cardPaddingY = 28,
            panelTopRailHeight = 4,
            panelBottomRailHeight = 3,
            innerBorderInset = 6,
            cornerLength = 24,
            cornerThickness = 2.5,
            titleToActionGap = 18,
            localButtonW = 320,
            localButtonH = 48,
            sectionGap = 12,
            separatorWidthRatio = 0.6,
            separatorOffsetY = 4,
            separatorAfterGap = 5,
            urlLabelGap = 4,
            urlButtonW = 90,
            urlRowGap = 8,
            urlFramePaddingX = 14,
            urlFramePaddingY = 10,
            errorGap = 8,
            footerBottomGap = 4,
            loginModalW = 440,
            loginButtonH = 30,
            loginStoredButtonW = 140,
            loginRetryButtonW = 110,
            loginOpenButtonW = 120,
            loginChoiceButtonW = 150,
            gridHorizonRatio = 0.42,
            gridRows = 16,
            gridColumns = 18,
            scanlineStep = 3,
            screenTopRailHeight = 3,
            screenBottomRailHeight = 2,
            particleCount = 60,
            particleRadius = 1.2,
            titleAreaH = 176,
            panelGapRatio = 0.039,
            sidePadRatio = 0.067,
            bottomPad = 106,
            leftPanelRatio = 0.55,
            minPanelAreaW = 400,
            minPanelH = 200,
            emblemY = 86,
            titleInset = 68,
            subtitleY = 122,
            leftPanelCut = 32,
            rightPanelCut = 28,
            backgroundRailH = 2.5,
            cornerLong = 56,
            cornerShort = 38,
            cornerInset = 28,
            statusTopInsetX = 48,
            statusTopY = 16,
            statusBottomInsetX = 102,
            statusBottomY = 18,
        },
        opening = {
            maxWidthRatio = 0.7,
            overlayAlpha = 0.78,
            titlePx = 28,
            titleOffsetY = 22,
            phaseOffsetY = 78,
            sourceOffsetY = 108,
            dotsBottomOffset = 36,
            dotsGap = 14,
            dotRadius = 4,
            cornerLength = 18,
            cornerThickness = 1.5,
            redrawIntervalMs = 100,
        },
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
            maxWidth = 920,
            maxHeight = 640,
            widthRatio = 0.92,
            heightRatio = 0.88,
            overlayAlpha = 0.59,
            panelAlpha = 0.97,
            paddingX = 24,
            paddingY = 18,
            itemGapX = 10,
            itemGapY = 8,
            sectionGap = 6,
            sectionLabelGap = 2,
            footerReserve = 80,
            titleRailGap = 4,
            titleRailHeight = 2,
            navWidth = 136,
            navGap = 16,
            navButtonH = 34,
            navButtonGap = 6,
            closeButtonW = 28,
            closePaddingX = 4,
            closePaddingY = 2,
            comboPaddingX = 10,
            comboPaddingY = 8,
            actionPaddingX = 12,
            actionPaddingY = 10,
            mediumFieldRatio = 0.55,
            wideFieldRatio = 0.75,
            pathFieldRatio = 0.62,
            compactFieldRatio = 0.3,
            logLevelFieldRatio = 0.4,
            activeCardH = 64,
            activeCardPadding = 12,
            activeCardTextGap = 2,
            activeCardAfterGap = 10,
            statusBarH = 32,
            statusDotInsetX = 12,
            statusDotRadius = 4,
            statusTextInsetX = 24,
        },
        subtitle = {
            bottomMarginWithUi = 104,
            bottomMarginNoUi = 24,
            widthRatio = 0.85,
            backgroundAlpha = 0.55,
        },
    },
    -- motion：C++ 只消费这两项（dock 自动隐藏、热加载防抖）；动画时序由皮肤自算。
    -- motion：前两项由 C++ 消费，pulseSpeed 供皮肤自己使用。
    motion = {
        autoHideDelaySeconds = 3,
        reloadDebounceMs = 160,
        pulseSpeed = 2.6,
    },
    -- typography：字体文件走 assets.*，这里只列字号（titlePx/bodyPx 经 ui.getSkin 暴露）。
    typography = {
        titlePx = 38,
        bodyPx = 13,
        buttonPx = 12,
    },
}

local function render_home()
    local width, height = ui.getWindowSize()
    local url = state.get("url") or ""

    if state.get("showHistory") == "true" then
        local history = ui.getData("history") or {}
        local w = math.min(width - 40, 640)
        local x = (width - w) / 2
        local rowH = math.min(62, (height - 90) / math.max(1, #history))
        local children = {
            ui.button { text = ui.tr("BACK"), action = "setUiState", payload = { key = "showHistory", value = "false" },
                theme = "secondary", absolute = true, x = x, y = 20, width = 90, height = 36 },
            ui.text { content = ui.tr(#history > 0 and "WATCH HISTORY" or "No history yet"), color = "textPrimary",
                absolute = true, x = x + 110, y = 26, width = w - 110, height = 26 }
        }
        for i, entry in ipairs(history) do
            local y = 72 + (i - 1) * rowH
            children[#children + 1] = ui.button { text = entry.title or entry.path, action = "replayHistory",
                payload = { path = entry.path }, theme = "secondary", absolute = true, ellipsis = true,
                x = x, y = y, width = w, height = rowH * 0.54 }
            children[#children + 1] = ui.text { content = entry.progressText or entry.duration, color = "textMuted",
                absolute = true, x = x, y = y + rowH * 0.54, width = w, size = 12, height = rowH * 0.36 }
            local progress = tonumber(entry.progress) or 0
            if progress > 0 then
                children[#children + 1] = ui.rect { color = "accentPrimary", absolute = true,
                    x = x, y = y + rowH - 4, width = w * progress, height = 2 }
            end
        end
        return ui.container { layout = "absolute", width = width, height = height, table.unpack(children) }
    end

    return ui.container {
        layout = "vbox",
        align = "center",
        gap = 14,
        padding = { top = math.max(48, height * 0.14), left = 40, right = 40, bottom = 40 },
        color = "bgVoid",

        ui.text {
            content = "FLUX PLAYER",
            font = "display",
            size = 38,
            color = "textPrimary",
            align = "center",
            height = 56
        },
        ui.text {
            content = ui.tr("LUA-DRIVEN MEDIA CONSOLE"),
            color = "textMuted",
            align = "center",
            height = 26
        },
        ui.button { text = ui.tr("WATCH HISTORY"), action = "setUiState", payload = { key = "showHistory", value = "true" },
            theme = "secondary", width = math.min(360, width - 80), height = 36, align = "center" },
        ui.button {
            text = ui.tr("OPEN LOCAL FILE"),
            action = "openLocalFile",
            theme = "primary",
            width = math.min(360, width - 80),
            height = 48,
            align = "center"
        },
        ui.button {
            text = ui.tr("MERGE / TRIM"),
            action = "openMerge",
            theme = "secondary",
            width = math.min(360, width - 80),
            height = 44,
            align = "center"
        },
        ui.button {
            text = ui.tr("VIDEO SUPER RESOLUTION"),
            action = "openSuperResolution",
            theme = "secondary",
            width = math.min(360, width - 80), height = 42, align = "center"
        },
        ui.input {
            id = "url",
            stateKey = "url",
            value = url,
            placeholder = ui.tr("https://... or rtsp://..."),
            width = math.min(360, width - 80),
            height = 38,
            align = "center"
        },
        ui.button {
            text = ui.tr("PLAY URL"),
            action = "playUrl",
            payload = { url = url },
            theme = "primary",
            width = math.min(180, width - 80),
            height = 40,
            align = "center"
        },
        ui.button {
            text = ui.tr("SETTINGS"),
            action = "openSettings",
            theme = "muted",
            width = 140,
            height = 36,
            align = "center"
        },
        ui.spacer { height = 0 },
        ui.text {
            content = "v" .. app.version,
            color = "textMuted",
            align = "center",
            height = 24
        }
    }
end

-- 设置项候选项由 C++ 以 "value\tlabel\tvalue\tlabel…" 一行下发
local function optionsFromRow(row)
    local tokens = {}
    for piece in string.gmatch(row.options or "", "[^\t]+") do tokens[#tokens + 1] = piece end
    local opts = {}
    for i = 1, #tokens, 2 do
        local value, label = tokens[i], tokens[i + 1] or tokens[i]
        if value and value ~= "" then opts[#opts + 1] = { value = value, label = label } end
    end
    return opts
end

-- 开场 splash：与 cyberpunk-neon 同样的数据契约（mediaPath / phase / elapsed）。
local function render_opening()
    local width, height = ui.getWindowSize()
    local data = (ui.getData("opening") or {})[1] or {}
    local t = tonumber(data.elapsed) or 0
    local cardW, cardH = math.min(520, width * 0.7), 170
    local cx, cy = (width - cardW) / 2, (height - cardH) / 2
    local children = {
        ui.rect { color = "bgVoid", opacity = 0.78, x = 0, y = 0, width = width, height = height, absolute = true },
        ui.rect { color = "bgPanel", opacity = 0.96, rounding = 6,
            x = cx, y = cy, width = cardW, height = cardH, absolute = true },
        ui.rect { color = "accentPrimary", outline = true, thickness = 1, rounding = 6,
            x = cx, y = cy, width = cardW, height = cardH, absolute = true },
        ui.text { content = ui.tr("OPENING"), color = "accentPrimary", size = 28,
            x = cx, y = cy + 28, width = cardW, height = 34, align = "center", absolute = true },
        ui.text { content = data.phase or "", color = "textPrimary", size = 12, baseline = 12,
            x = cx, y = cy + 74, width = cardW, height = 18, align = "center", absolute = true },
        ui.text { content = data.mediaPath or "", color = "textMuted", size = 11, baseline = 11,
            x = cx, y = cy + 100, width = cardW, height = 16, align = "center", ellipsis = true, absolute = true },
    }
    for i = 0, 2 do
        local alpha = 0.35 + 0.55 * (0.5 + 0.5 * math.sin(t * 2 - i * 0.4))
        children[#children + 1] = ui.rect { color = "accentPrimary", opacity = alpha, rounding = 4,
            x = cx + cardW * 0.5 + (i - 1) * 14 - 4, y = cy + cardH - 32, width = 8, height = 8, absolute = true }
    end
    return ui.container { layout = "absolute", width = width, height = height, table.unpack(children) }
end

-- 独立导出配置页面，保持最简皮肤风格；未接入后端时无可执行开始按钮。
local function sr_duration(seconds)
    local value=tonumber(seconds)
    if not value or value~=value or value<0 or value==math.huge then return "unknown" end
    local total=math.floor(value+0.5)
    if total>=3600 then return string.format("%dh %02dm %02ds",total//3600,(total//60)%60,total%60) end
    if total>=60 then return string.format("%dm %02ds",total//60,total%60) end
    return string.format("%ds",total)
end

local function render_super_resolution()
    local w,h=ui.getWindowSize()
    local s=math.min(w/1440,h/900)
    local ox,oy=(w-1440*s)/2,(h-900*s)/2
    local d=(ui.getData("superResolution") or {})[1] or {}
    local nodes={ui.rect{color="bgCanvas",width=w,height=h,absolute=true}}
    local function add(kind,x,y,width,height,p)
        p=p or {}; p.x=ox+x*s; p.y=oy+y*s; p.width=width*s; p.height=height*s; p.absolute=true
        if p.size then p.size=p.size*s end
        nodes[#nodes+1]=ui[kind](p)
    end
    local function text(value,x,y,width,color,size)
        add("text",x,y,width,28,{content=value or "",color=color or "textPrimary",size=size or 15,ellipsis=true})
    end
    local function button(label,action,value,x,y,width,selected)
        add("button",x,y,width,38,{text=label,action=action,payload={value=value},theme=selected and "primary" or "secondary",size=14})
    end
    text(ui.tr("VIDEO SUPER RESOLUTION"),40,30,900,"textPrimary",28)
    button(ui.tr("BACK HOME"),"srBack","",1210,30,190)
    text(ui.tr("Offline enhancement / Enhance each frame and save"),40,76,1200,"textMuted")
    if d.phase and d.phase~="idle" then
        text(ui.tr(string.upper(d.phase or "")).." / "..(d.stage or ""),40,160,1340)
        local elapsed=tonumber(d.elapsed) or 0
        local frames=tonumber(d.frames) or 0
        local progress=math.max(0,math.min(d.phase=="done" and 1 or .999,tonumber(d.progress) or 0))
        local eta=d.running=="true" and d.phase=="processing" and progress>0 and progress<1 and elapsed>=10 and sr_duration(elapsed*(1-progress)/progress) or ui.tr("unknown")
        text(string.format(ui.tr("%.1f%% / %d frames / %.2f fps / %s elapsed / ETA %s"),progress*100,frames,frames/math.max(1,elapsed),sr_duration(elapsed),eta),40,220,1340)
        text((d.actualDevice or "").." / "..(d.encoder or ""),40,280,1340)
        text(d.audioPolicy,40,320,1340)
        text(string.format(ui.tr("%s / %s / Intermediate: %s"),d.modelName or "—",d.modelScaleLabel or ui.tr("Native scale: pending"),d.intermediateSize or "—"),40,350,1340,"textMuted",13)
        text(d.error~="" and d.error or (d.outputPath~="" and d.outputPath or d.temporary),40,380,1340)
        if d.running=="true" then
            if d.phase~="cancelling" then button(ui.tr("CANCEL TASK"),"srCancel","",40,440,260) end
        elseif d.phase=="done" then
            button(ui.tr("PLAY RESULT"),"srPlayResult","",40,440,260)
            button(ui.tr("OPEN OUTPUT FOLDER"),"srOpenFolder","",320,440,300)
            button(ui.tr("PROCESS AGAIN"),"srAgain","",640,440,260)
        else button(ui.tr("EDIT AND RETRY"),"srAgain","",40,440,260) end
        text(d.audioPreflight,40,510,1340,"textMuted",13)
        if d.phase=="audio_preflight" then text(string.format(ui.tr("Audio checked through %s / Model not loaded"),sr_duration(d.audioCheckedSeconds)),40,550,1340) end
        text(d.audioRepairs,40,590,1340,"textMuted",13)
        text(ui.tr(d.audioMode=="aac" and "AAC conversion: overlap repair discards new overlapping samples; gaps are filled with silence." or
            "Original audio packets preserved; no transcoding or sample repair."),40,630,1340,"textMuted",13)
        button(ui.tr("FULL DIAGNOSTICS / COPY"),"srDetails","",40,690,380)
        return ui.container{layout="absolute",width=w,height=h,table.unpack(nodes)}
    end
    button(ui.tr("SELECT FILE"),"srChooseFile","",40,126,460)
    add("rect",40,182,460,240,{color="bgPanel"})
    if d.previewReady=="true" then
        local ratio=(tonumber(d.width) or 1)/math.max(1,tonumber(d.height) or 1)
        local pw=math.min(460,240*ratio); local ph=pw/ratio
        add("image",40+(460-pw)/2,182+(240-ph)/2,pw,ph,{path="texture:srPreview"})
    else text(ui.tr("Select one local video"),66,286,410,"textMuted") end
    text(d.fileName,40,444,460)
    text(d.path,40,480,460,"textMuted",12)
    text((d.width or "0").." × "..(d.height or "0").." / "..(d.duration or "—"),40,516,460)
    text(d.fps,40,552,460)
    text(d.audio,40,588,460)
    text(d.sourceStatus,40,632,460,"textMuted",12)
    text(d.geometry,40,662,460,"textMuted",11)
    text(ui.tr("02 / ENHANCEMENT MODEL"),560,126,820)
    button(ui.tr("Built-in general-x4v3 / Native 4x"),"srSetModel","4",560,164,400,d.modelSource=="builtin")
    button(ui.tr("CHOOSE EXTERNAL ONNX MODEL"),"srChooseModel","",980,164,400,d.modelSource=="external")
    text(ui.tr("Selected: ")..(d.modelName or "—"),560,204,390,"textMuted",12)
    text(d.modelScaleLabel or ui.tr("Native scale: auto-detect at export"),980,204,400,"textMuted",12)
    text(ui.tr("Intermediate size (read-only)  ")..(d.intermediateSize or "—"),560,246,820)
    text(ui.tr("03 / OUTPUT RESOLUTION (independent of model scale)"),560,280,820)
    local modes={{"source","Keep source size (default)"},{"native","Native model size"},{"720p","720p · 1280 × 720"},{"1080p","1080p · 1920 × 1080"},{"4k","4K · 3840 × 2160"},{"custom","Custom dimensions"}}
    for i,m in ipairs(modes) do
        button(ui.tr(m[2]),"srSetResolution",m[1],560+((i-1)%3)*280,310+math.floor((i-1)/3)*48,260,d.resolutionMode==m[1])
    end
    if d.resolutionMode=="custom" then
        add("input",560,412,200,36,{id="srWidth",value=d.customWidth,action="srSetWidth",size=14})
        add("input",800,412,200,36,{id="srHeight",value=d.customHeight,action="srSetHeight",size=14})
    end
    text(string.format(ui.tr("Output canvas  %s / Keep aspect ratio; pad if needed"),d.outputSize or "—"),560,466,820)
    text(ui.tr("AI enhancement, then resize. Beyond the intermediate size, extra scaling is interpolation."),560,502,820,"textMuted",13)
    button(d.autoDeviceLabel or ui.tr("Auto"),"srSetDevice","auto",560,550,400,d.device=="auto")
    button(ui.tr("CPU (slow)"),"srSetDevice","cpu",980,550,400,d.device=="cpu")
    add("checkbox",560,604,230,24,{id="srHardwareEncode",action="srSetHardwareEncode",
        text=ui.tr("Hardware Encoding"),value=d.hardwareEncode=="true"})
    text(ui.tr(d.hardwareEncode=="true" and "H.264 / Fall back to libx264 if unavailable" or "H.264 / libx264 / CRF 18"),816,609,564,"textMuted",13)
    button(ui.tr("Keep original / Auto MP4 or MKV"),"srSetAudio","copy",560,642,400,d.audioMode~="aac")
    button(ui.tr("Convert to AAC / MP4"),"srSetAudio","aac",980,642,400,d.audioMode=="aac")
    text(ui.tr("Output folder / Shared with Merge / Trim: ")..(d.outputDir or ""),40,708,1340)
    text(d.outputName,40,744,1340,"textMuted",13)
    text(d.status,40,800,1040,"textPrimary",14)
    text(d.error,40,840,1040,"textPrimary",13)
    if d.canStart=="true" then button(ui.tr("START EXPORT"),"srStart","",1120,800,260,true)
    else
        add("rect",1120,800,260,48,{color="bgPanel"})
        text(ui.tr("START EXPORT (unavailable)"),1130,812,240,"textMuted",13)
    end
    return ui.container{layout="absolute",width=w,height=h,table.unpack(nodes)}
end
skin.surfaces.superResolution = { render = render_super_resolution }

skin.surfaces.home.render = render_home

local function render_player()
    local width, height = ui.getWindowSize()
    local player = (ui.getData("player") or {})[1] or {}
    local progress = math.max(0, math.min(1, tonumber(player.progress) or 0))
    local dockY = math.max(0, height - 88)
    local seekW = math.max(0, width - 32)
    local preview = tonumber(player.seekPreviewProgress) or -1
    local previewX = 16 + seekW*math.max(0, preview)
    local headX = 16 + seekW*progress
    local buffered = tonumber(player.bufferedRatio) or 0
    local cachedW = math.min(seekW*(1-progress), math.max(6, seekW*buffered))
    local ratio = tonumber(player.seekPreviewRatio) or 0
    local pw = math.max(0, math.min(240, 135*ratio, width-32))
    local ph = ratio > 0 and pw/ratio or 0
    local nodes = {
        ui.rect { color = "bgPanel", x = 0, y = dockY, width = width, height = 88, absolute = true },
        -- 原生滑块在按下时就移动滑块头；仅用它接收输入，播放头由时钟驱动。
        ui.rect { color = "bgPanelRaised", x = 16, y = dockY + 15, width = seekW, height = 8, absolute = true },
    }
    for _, range in ipairs(ui.getData("cachedRanges") or {}) do
        local left = math.max(progress, tonumber(range.startRatio) or 1)
        local right = math.min(1, tonumber(range.endRatio) or 0)
        if right > left and seekW > 0 then
            nodes[#nodes+1] = ui.rect { color = "#969696", opacity = 0.6,
                x = 16 + seekW*left, y = dockY + 15, width = seekW*(right-left), height = 8, absolute = true }
        end
    end
    local foreground = {
        ui.rect { color = "accentPrimary", opacity = progress > 0 and 1 or 0,
            x = 16, y = dockY + 15, width = seekW*progress, height = 8, absolute = true },
        ui.rect { color = "#969696", opacity = buffered > 0 and cachedW > 0 and 1 or 0,
            x = headX, y = dockY + 15, width = cachedW, height = 8, absolute = true },
        ui.rect { color = "accentPrimary", x = headX-3, y = dockY+11, width = 6, height = 16, rounding = 3, absolute = true },
        ui.rect { color = "#FFFFFF", opacity = preview >= 0 and 1 or 0,
            x = previewX-1, y = dockY+9, width = 2, height = 20, absolute = true },
        ui.slider { id = "playerSeek", value = progress, min = 0, max = 1, invisible = true,
            x = 16, y = dockY + 10, width = seekW, height = 18, absolute = true },
        preview >= 0 and ratio > 0 and ui.image { path = "texture:seekPreview", absolute = true,
            x = math.max(16, math.min(width-16-pw, previewX-pw/2)),
            y = dockY-ph-8, width = pw, height = ph } or nil
    }
    for _, node in ipairs(foreground) do nodes[#nodes+1] = node end
    if preview >= 0 and ratio > 0 and player.seekPreviewFallback=="true" then
        local w = math.max(0, math.min(180, width-32))
        local x = math.max(16, math.min(width-16-w, previewX-w/2))
        nodes[#nodes+1] = ui.rect {color="bgPanel", x=x,y=dockY-28,width=w,height=20,absolute=true}
        nodes[#nodes+1] = ui.text {content=ui.tr("Preview: software fallback"),color="textPrimary",
            textAlign="center",size=12,x=x,y=dockY-28,width=w,height=20,absolute=true}
    end
    local inset = width>=480 and 16 or 8
    local downloading = player.downloading=="true"
    local step = math.min(44,math.floor((width-2*inset)/(downloading and 10 or 9)))
    local y = dockY+37
    local function icon(x,name,label,action,checked,payload)
        nodes[#nodes+1] = ui.button {icon=name,text=label,action=action,checked=checked,payload=payload,
            theme=name=="danmaku" and "#00AEEC" or "accentPrimary",value=tonumber(player.volume),
            x=x+1,y=y,width=step-2,height=36,absolute=true}
    end
    local playing, muted = player.state=="playing", player.muted=="true"
    local full = player.fullscreen=="true"
    local brightnessOpen = state.get("playbackMenu")=="brightness"
    local left, right = inset,width-inset-step
    if downloading then
        local paused = player.downloadPaused=="true"
        local label = player.downloadMode=="LIVE" and ui.tr("LIVE SAVE")
            or string.format("%d%%",math.floor((tonumber(player.downloadProgress) or 0)*100))
        icon(left,paused and "play" or "pause",ui.tr(paused and "Resume download" or "Pause download").."  "..label,"toggleDownloadPause",true)
        icon(left+step,"cancel",ui.tr("Cancel download"),"cancelDownload")
        left=left+2*step
    elseif player.network=="true" then
        icon(left,"download",ui.tr("Download"),"download")
        left=left+step
    end
    icon(left,playing and "pause" or "play",ui.tr(playing and "PAUSE" or "PLAY").."  [Space]","togglePlayback")
    icon(left+step,"stop",ui.tr("STOP"),"stop")
    icon(left+2*step,"tracks",ui.tr("Tracks [T]"),"toggleTracks")
    icon(right,full and "restore" or "fullscreen",ui.tr(full and "Exit fullscreen" or "Fullscreen").."  [F]","toggleFullscreen")
    icon(right-step,muted and "muted" or "volume",ui.tr(muted and "Unmute" or "Mute").."  [M]","toggleMute")
    icon(right-2*step,"settings",ui.tr("SETTINGS"),"openSettings")
    icon(right-3*step,"brightness",ui.tr("Brightness"),"setUiState",brightnessOpen,
        {key="playbackMenu",value=brightnessOpen and "" or "brightness"})
    if (player.danmaku or "")~="" then
        icon(right-4*step,"danmaku",player.danmaku.."  [D]","toggleDanmaku",player.danmakuEnabled=="true")
        right=right-step
    end
    local statusW=right-3*step-(left+3*step)
    if statusW>110 then
        local stats=(ui.getData("statistics") or {})[1] or {}
        local mode=stats.framePresented=="true" and ui.tr(stats.hardware=="true" and "HW D" or "SW D") or ""
        local warning=stats.decodeFallback=="true" and preview<0 and player.seeking~="true"
        nodes[#nodes+1]=ui.text {content=player.seeking=="true" and ui.tr("Seeking...")
                or preview>=0 and sr_duration(preview*(tonumber(player.duration) or 0)) or mode,
            color=warning and "stateWarning" or "textPrimary",textAlign="center",
            x=left+3*step,y=y,width=statusW,height=36,absolute=true}
    end
    if brightnessOpen then
        local length = math.max(26,math.min(108,dockY-56))
        local x, y = width-inset-3.5*step, dockY-length-52
        local input=ui.getInput()
        if input.clicked and (math.abs(input.x-x)>28 or input.y<y or input.y>y+length+44) then
            state.set("playbackMenu","")
        end
        local value = math.max(0.25, math.min(2, tonumber(player.brightness) or 1))
        local fill = length * (value - 0.25) / 1.75
        nodes[#nodes+1] = ui.rect { x=x-28, y=y, width=56, height=length+44, color="bgPanel", rounding=6, absolute=true }
        nodes[#nodes+1] = ui.rect { x=x-2, y=y+14, width=4, height=length, color="linePrimary", absolute=true }
        nodes[#nodes+1] = ui.rect { x=x-2, y=y+length+14-fill, width=4, height=fill, color="accentPrimary", absolute=true }
        nodes[#nodes+1] = ui.rect { x=x-6, y=y+length+8-fill, width=12, height=12, rounding=6, color="textPrimary", absolute=true }
        nodes[#nodes+1] = ui.slider { id="playerBrightness", value=value, min=0.25, max=2, vertical=true, invisible=true,
            x=x-20, y=y+14, width=40, height=length, absolute=true }
        nodes[#nodes+1] = ui.text { content=string.format("%d%%", math.floor(value*100+0.5)), textAlign="center",
            x=x-28, y=y+length+22, width=56, height=16, color="textPrimary", size=12, absolute=true }
    end
    return ui.container { layout = "absolute", width = width, height = height, table.unpack(nodes) }
end

local function render_merge()
    local width, height = ui.getWindowSize()
    local status = (ui.getData("merge") or {})[1] or {}
    local clips = ui.getData("mergeClips") or {}
    local single = #clips == 1
    local editing = status.phase == "editing"
    local running = status.phase == "merging"
    local margin = math.min(40, width * .055)
    local bw = (width - margin * 2 - 20) / 3
    local compact = height < 320
    local titleY = compact and 0 or 30
    local children = {
        ui.rect { color = "bgCanvas", x = 0, y = 0, width = width, height = height, absolute = true },
        ui.text { content = ui.tr("MERGE / TRIM"), font = "display", color = "textPrimary",
            x = margin, y = titleY, width = width - 2*margin - 154, height = 50, size = width < 560 and 18 or 28, absolute = true },
    }
    local function button(col, key, action, theme)
        children[#children+1] = ui.button { text = ui.tr(key), action = action, theme = theme or "secondary",
            x = margin + col*(bw+10), y = height - 64, width = bw, height = 38, absolute = true }
    end
    button(2, "BACK", "mergeBack")
    if editing then
        button(0, "+ ADD FILES", "mergeAddFiles", "primary")
        if #clips > 0 then button(1, single and "Export clip" or "Start merge", "mergeStart") end
        children[#children + 1] = ui.checkbox { id = "hardwareEncode", action = "mergeOption",
            text = ui.tr("Hardware Encoding"), value = (status.hardwareEncode == "true"),
            x = width - margin - 150, y = titleY + 12, width = 150, height = 24, absolute = true }
    elseif running then
        button(1, single and "Cancel export" or "Cancel merge", "mergeCancel", "danger")
    else
        button(1, "Back to editor", "mergeAgain")
    end
    local y = compact and 50 or 100
    for i, clip in ipairs(clips) do
        if i > 10 then break end
        children[#children + 1] = ui.button { text = tostring(i) .. ". " .. (clip.name or ui.tr("clip")),
            action = "mergeSelect", payload = { index = tostring(i) }, theme = "primary", textAlign = "left",
            x = margin, y = y, width = width - 2*margin - 50, height = 42, absolute = true }
        children[#children + 1] = ui.button { text = "X", action = "mergeRemove", payload = { index = tostring(i) },
            theme = "danger", x = width - margin - 40, y = y, width = 40, height = 42, absolute = true }
        y = y + 48
    end
    if editing and single and tonumber(clips[1].durationSec) > 0 then
        local clip = clips[1]
        for i, edge in ipairs({"IN", "OUT"}) do
            local left = margin + (i-1)*(width/2-margin+6)
            children[#children+1] = ui.text { content=ui.tr(edge).." (s)", color="textMuted",
                x=left, y=y, width=100, height=24, absolute=true }
            children[#children+1] = ui.slider { id=i==1 and "mergeIn" or "mergeOut",
                value=tonumber(i==1 and clip.startSec or clip.endSec), min=0, max=tonumber(clip.durationSec),
                x=left, y=y+26, width=width/2-margin-6, height=26, absolute=true }
        end
    end
    local message = ui.tr(status.error or "")
    if running then
        message = string.format(ui.tr(single and "Exporting %d%%" or "MERGING %d%%"), math.floor((tonumber(status.progress) or 0)*100))
    elseif status.phase == "done" then
        message = ui.tr(single and "Export complete" or "MERGE COMPLETE").."  "..status.resultPath
    end
    if message ~= "" then
        children[#children+1] = ui.text { content=message, color="textPrimary", x=margin, y=height-100,
            width=width-2*margin, height=30, absolute=true, ellipsis=true }
    end
    return ui.container { layout = "absolute", width = width, height = height, table.unpack(children) }
end

-- Toast 浮层：右上角堆叠。尺寸/落位/滑入偏移都按 C++ 下发的数值走，
-- 皮肤只挑配色，这样换肤不会让动画和 C++ 回退版本表现不一致。
local function render_toast()
    local width, height = ui.getWindowSize()
    local rows = ui.getData("toasts") or {}
    local toastW, toastH = 400, 90
    local accent = { info = "accentPrimary", success = "stateSuccess",
                     warning = "stateWarning", error = "stateError" }
    local children = {}
    local y = 20
    for _, toast in ipairs(rows) do
        local alpha = math.max(0, math.min(1, tonumber(toast.alpha) or 0))
        local x = width - toastW - 20 + (tonumber(toast.slide) or 0)
        local role = accent[toast.type] or "accentPrimary"
        children[#children + 1] = ui.rect { color = "bgPanel", opacity = 0.95 * alpha, rounding = 8,
            x = x, y = y, width = toastW, height = toastH, absolute = true }
        children[#children + 1] = ui.rect { color = role, outline = true, thickness = 1, rounding = 8,
            opacity = alpha * 0.55, x = x, y = y, width = toastW, height = toastH, absolute = true }
        children[#children + 1] = ui.text { content = toast.title or "", color = "textPrimary", size = 13,
            baseline = 13, x = x + 15, y = y + 12, width = toastW - 30, height = 18, absolute = true }
        if (toast.content or "") ~= "" then
            children[#children + 1] = ui.text { content = toast.content, color = "textPrimary", size = 12,
                baseline = 12, x = x + 15, y = y + 34, width = toastW - 30, height = 17, absolute = true }
        end
        if (toast.detail or "") ~= "" then
            children[#children + 1] = ui.text { content = toast.detail, color = "textMuted", size = 11,
                baseline = 11, x = x + 15, y = y + 54, width = toastW - 30, height = 16, absolute = true }
        end
        y = y + toastH + 10
    end
    return ui.container { layout = "absolute", width = width, height = height, table.unpack(children) }
end

-- 设置面板：与 cyberpunk-neon 同构（都用 ui.getData("settings") 驱动），
-- 只在外观上做简化——左侧导航换成一行横向翻页按钮，配色沿用本皮肤的角色名。
local function render_settings()
    local width, height = ui.getWindowSize()
    local rows = ui.getData("settings") or {}
    local input = ui.getInput()
    local n = function(v) return tonumber(v) or 0 end

    local panelW = math.min(920, width * 0.92)
    local panelH = math.min(640, height * 0.88)
    local px, py = (width - panelW) / 2, (height - panelH) / 2

    local groupNames = { "general", "playback", "picture", "subtitle", "danmaku", "proxy", "capture", "panels", "logging", "appearance" }
    local current = state.get("settingsGroup") or "playback"
    local known = false
    for _, name in ipairs(groupNames) do if name == current then known = true end end
    if not known then current = "playback" end

    local children = {
        ui.rect { color = "bgVoid", opacity = 0.59, x = 0, y = 0, width = width, height = height, absolute = true },
        ui.rect { color = "bgPanel", opacity = 0.97, rounding = 6,
            x = px, y = py, width = panelW, height = panelH, absolute = true },
        ui.rect { color = "accentPrimary", outline = true, thickness = 1, rounding = 6,
            x = px, y = py, width = panelW, height = panelH, absolute = true },
        ui.text { content = ui.tr("SETTINGS"), color = "accentPrimary", size = 15, baseline = 15,
            x = px + 24, y = py + 18, width = 300, height = 22, absolute = true },
        ui.button { text = "X", action = "closeSettings", theme = "secondary",
            x = px + panelW - 52, y = py + 16, width = 28, height = 22, absolute = true },
    }

    -- 窄窗口分两行，保留完整的外观入口。
    local compact = panelW - 48 < #groupNames * 86
    local columns = compact and math.ceil(#groupNames / 2) or #groupNames
    local tabY = py + (compact and 48 or 56)
    for i, name in ipairs(groupNames) do
        local line = math.floor((i - 1) / columns)
        local tabW = (panelW - 48) / math.min(columns, #groupNames - line * columns)
        local tx = px + 24 + ((i - 1) % columns) * tabW
        children[#children + 1] = ui.button {
            text = ui.tr(string.upper(name)), action = "setUiState",
            payload = { key = "settingsGroup", value = name },
            theme = name == current and "primary" or "secondary",
            x = tx, y = tabY + line * 32, width = tabW - 4, height = 28, absolute = true }
    end

    local listY = tabY + (compact and 68 or 44)
    local listH = math.max(1, panelH - (listY - py) - (compact and 40 or 60))
    local scrollKey = "settingsScroll_" .. current

    local visible = {}
    for _, row in ipairs(rows) do
        if row.group == current then visible[#visible + 1] = row end
    end

    -- skinId 在设置表中是字符串。候选列表和实际生效的皮肤由 SkinManager 提供。
    local activeSkin, skinOptions = nil, {}
    if current == "appearance" then
        for _, skin in ipairs(ui.getData("skins") or {}) do
            if skin.current == "true" then
                activeSkin = skin
            else
                skinOptions[#skinOptions + 1] = { value = skin.id, label = skin.label or skin.id }
            end
        end
        local failed = activeSkin and (activeSkin.error or "") ~= ""
        local status = ui.tr("NO SKIN STATUS")
        if failed then
            status = ui.tr("INVALID - USING PREVIOUS SKIN")
        elseif activeSkin then
            local fmt = activeSkin.hotReload == "true" and "WATCHING / %s / GEN %s" or "APPLIED / %s / GEN %s"
            status = string.format(ui.tr(fmt), activeSkin.displayName or activeSkin.id, activeSkin.generation or "0")
        end
        children[#children + 1] = ui.text { content = status, color = failed and "stateError" or "textMuted",
            size = 12, ellipsis = true, x = px + 24, y = py + panelH - (compact and 32 or 40),
            width = panelW - 48, height = 20, absolute = true }
    end

    -- section 标题也要占高度（对应旧版页内的小节分隔）
    local rowH, rowSection, hintH, contentH = {}, {}, {}, 0
    local lastSection = nil
    for i, row in ipairs(visible) do
        local sec = row.section or ""
        if sec ~= "" and sec ~= lastSection then
            lastSection = sec
            rowSection[i] = true
            contentH = contentH + 30
        end
        local h = (row.type == "bool") and 34 or 52
        if row.key == "skinId" then h = h + 40 end
        if (row.hint or "") ~= "" then
            local hintW=math.max(80,panelW-((row.type=="bool") and 88 or 48))
            hintH[i]=math.max(16,math.ceil(#row.hint*11/hintW)*16)
            h=h+hintH[i]+8
        end
        rowH[i] = h
        contentH = contentH + h + 8
    end
    local maxScroll = math.max(0, contentH - listH)
    local offset = math.min(n(state.get(scrollKey)), maxScroll)
    if input.wheel and input.wheel ~= 0 then
        local inside = input.x >= px + 24 and input.x <= px + panelW - 24 and
                       input.y >= listY and input.y <= listY + listH
        if inside then
            offset = math.max(0, math.min(maxScroll, offset - input.wheel * 30))
            state.set(scrollKey, tostring(offset))
        end
    end

    local y = listY - offset
    for i, row in ipairs(visible) do
        if rowSection[i] then
            if y + 30 >= listY and y <= listY + listH then
                children[#children + 1] = ui.text { content = ui.tr(row.section), color = "accentPrimary",
                    size = 11, baseline = 11, x = px + 24, y = y + 4,
                    width = panelW - 48, height = 16, absolute = true }
            end
            y = y + 30
        end
        local h = rowH[i]
        if y + h >= listY and y <= listY + listH then
            local controlW = math.min(panelW * 0.52, 320)
            if row.type == "bool" then
                -- 复选框在左、标签在右，两者垂直居中（避免文字贴着方框）
                children[#children + 1] = ui.checkbox { id = row.key, action = "configChanged",
                    text = "", value = (row.value == "true"),
                    x = px + 24, y = y + 7, width = 24, height = 22, absolute = true }
                children[#children + 1] = ui.text { content = row.label or row.key, color = "textPrimary",
                    size = 12, baseline = 12, x = px + 56, y = y + 10,
                    width = panelW - 88, height = 18, absolute = true }
                if (row.hint or "") ~= "" then
                    children[#children + 1] = ui.text { content = row.hint, color = "textMuted",
                        size = 11, baseline = 11, x = px + 56, y = y + 30,
                        width = panelW - 88, height = hintH[i], wrap = true, absolute = true }
                end
            else
                -- 标签独占一行，控件下一行
                -- 动作类设置的标签直接做按钮文字，避免「标题 + 同名按钮」重复
                if row.type ~= "action" then
                    children[#children + 1] = ui.text { content = row.label or row.key, color = "textPrimary",
                        size = 12, baseline = 12, x = px + 24, y = y + 4,
                        width = panelW - 48, height = 18, absolute = true }
                end
                local ctrlY = y + 22
                if row.key == "danmakuDensity" then
                    local opts = optionsFromRow(row)
                    local w = math.min(panelW - 48, 420) / #opts
                    for j, opt in ipairs(opts) do
                        children[#children + 1] = ui.button { text = opt.label, action = "configChanged",
                            payload = { key = row.key, value = opt.value },
                            theme = row.value == opt.value and "primary" or "secondary",
                            x = px + 24 + (j-1)*w, y = ctrlY, width = w-4, height = 30, absolute = true }
                    end
                elseif current == "danmaku" then
                    local value, lo, hi = n(row.value), n(row.min), n(row.max)
                    local x, w = px + 24, math.min(panelW - 136, 340)
                    local filled = (w-12)*(value-lo)/(hi-lo)
                    children[#children + 1] = ui.rect { color = "bgPanelRaised", x = x+6, y = ctrlY+12,
                        width = w-12, height = 6, rounding = 3, absolute = true }
                    children[#children + 1] = ui.rect { color = "accentPrimary", x = x+6, y = ctrlY+12,
                        width = filled, height = 6, rounding = 3, absolute = true }
                    children[#children + 1] = ui.rect { color = "textPrimary", x = x+filled, y = ctrlY+9,
                        width = 12, height = 12, rounding = 6, absolute = true }
                    children[#children + 1] = ui.slider { id = row.key, action = "configChanged", invisible = true,
                        value = value, min = lo, max = hi, x = x, y = ctrlY, width = w, height = 30, absolute = true }
                    local names = {"Very slow","Slow","Medium","Fast","Very fast"}
                    local display = row.key == "danmakuSpeed" and ui.tr(names[value]) or row.value.."%"
                    children[#children + 1] = ui.text { content = display, color = "textPrimary", size = 12,
                        x = x+w+10, y = ctrlY+7, width = 78, height = 20, absolute = true }
                elseif row.type == "action" then
                    children[#children + 1] = ui.button { text = row.label or row.key, action = "configChanged",
                        payload = { key = row.key, value = "1" }, theme = "secondary",
                        x = px + 24, y = ctrlY, width = math.min(controlW, 240), height = 30, absolute = true }
                elseif row.key == "skinId" then
                    local skinW = math.min(panelW - 48, 540)
                    children[#children + 1] = ui.combo { id = row.key, action = "configChanged",
                        value = activeSkin and activeSkin.id or row.value, options = skinOptions,
                        x = px + 24, y = ctrlY, width = skinW, height = 30, absolute = true }
                    local actions = { {"RELOAD NOW", "skinReload"}, {"RESTORE DEFAULT", "skinRestoreDefault"},
                                      {"OPEN FOLDER", "openSkinsFolder"} }
                    local buttonW = (skinW - 16) / 3
                    for j, item in ipairs(actions) do
                        children[#children + 1] = ui.button { text = ui.tr(item[1]), action = item[2],
                            theme = "secondary", x = px + 24 + (j - 1) * (buttonW + 8), y = ctrlY + 40,
                            width = buttonW, height = 30, absolute = true }
                    end
                elseif row.type == "option" then
                    children[#children + 1] = ui.combo { id = row.key, action = "configChanged",
                        value = row.value, options = optionsFromRow(row),
                        x = px + 24, y = ctrlY, width = controlW, height = 30, absolute = true }
                elseif row.type == "int" then
                    -- 纯文本框，无 -/+ 步进按钮（后端按失焦/回车提交）。step 已不再被后端读取。
                    children[#children + 1] = ui.numberInput { id = row.key, action = "configChanged",
                        value = n(row.value), min = n(row.min), max = n(row.max),
                        x = px + 24, y = ctrlY, width = math.min(controlW, 180), height = 30, absolute = true }
                elseif row.type == "number" then
                    children[#children + 1] = ui.slider { id = row.key, action = "configChanged",
                        value = n(row.value), min = n(row.min), max = n(row.max),
                        x = px + 24, y = ctrlY + 5, width = math.min(controlW, 240), height = 20, absolute = true }
                else
                    -- 路径类设置：右侧跟一个 Browse 按钮，弹哪种选择器由 C++ 下发的
                    -- row.pathKind 决定（none/file/dir），皮肤不硬编码 key。
                    local kind = row.pathKind or "none"
                    local hasBrowse = (kind == "file" or kind == "dir")
                    local fieldW = math.min(controlW, 420)
                    local btnW, btnGap = 72, 8
                    if hasBrowse then
                        fieldW = math.max(120, fieldW - btnW - btnGap)
                    end
                    children[#children + 1] = ui.input { id = row.key, stateKey = row.key,
                        value = row.value, action = "configChanged",
                        x = px + 24, y = ctrlY, width = fieldW, height = 30, absolute = true }
                    if hasBrowse then
                        children[#children + 1] = ui.button { text = ui.tr("Browse"), action = "browsePath",
                            payload = { key = row.key }, theme = "secondary",
                            x = px + 24 + fieldW + btnGap, y = ctrlY + 2, width = btnW, height = 26,
                            absolute = true }
                    end
                end
                if (row.hint or "") ~= "" then
                    children[#children + 1] = ui.text { content = row.hint, color = "textMuted",
                        size = 11, baseline = 11, x = px + 24, y = ctrlY + 34,
                        width = panelW - 48, height = hintH[i], wrap = true, absolute = true }
                end
            end
        end
        y = y + h + 8
    end

    if maxScroll > 0 then
        local thumbH = math.min(listH, math.max(24, listH * listH / contentH))
        children[#children + 1] = ui.rect { color = "accentPrimary", opacity = 0.7, rounding = 2,
            x = px + panelW - 14, y = listY + (listH - thumbH) * offset / maxScroll,
            width = 3, height = thumbH, absolute = true }
    end
    return ui.container { layout = "absolute", width = width, height = height, table.unpack(children) }
end

skin.surfaces.player = skin.surfaces.player or {}
skin.surfaces.player.render = render_player
skin.surfaces.merge = skin.surfaces.merge or {}
skin.surfaces.merge.render = render_merge
skin.surfaces.toast = skin.surfaces.toast or {}
skin.surfaces.toast.render = render_toast
skin.surfaces.opening = skin.surfaces.opening or {}
skin.surfaces.opening.render = render_opening
skin.surfaces.settings = skin.surfaces.settings or {}
skin.surfaces.settings.render = render_settings


skin.surfaces.subtitle.render = function()
    local width,height=ui.getWindowSize()
    local data=(ui.getData("subtitle") or {})[1] or {}
    local children={}
    local size=22*math.max(0.5,math.min(4,tonumber(data.fontScale) or 1.4))
    if (data.text or "")~="" then
        local boxW=width*0.85
        local boxH=size*1.25+12
        local x=(width-boxW)/2
        local y=height-(data.controlsVisible=="true" and 104 or 24)-boxH-(tonumber(data.bottomOffset) or 0)
        children[#children+1]=ui.rect{color="bgVoid",opacity=0.55,x=x,y=y,width=boxW,height=boxH,absolute=true}
        children[#children+1]=ui.text{content=data.text,color="textPrimary",size=size,baseline=size,
            textAlign="center",ellipsis=true,x=x,y=y+6,width=boxW,height=size*1.25,absolute=true}
    end
    return ui.container{layout="absolute",width=width,height=height,table.unpack(children)}
end

return skin
