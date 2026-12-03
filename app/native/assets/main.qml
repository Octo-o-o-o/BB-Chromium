import bb.cascades 1.4
import bb.system 1.2
import bbchromium 1.0
import "address.js" as Address

Page {
    id: root
    actionBarVisibility: ChromeVisibility.Hidden
    resizeBehavior: PageResizeBehavior.None

    property real screenWidth: 720
    // Passport only. softRow is 0 on Q10/Q20, so the overlap stays 0 and the
    // bottom bar does not move. height is the measured cover; softRow is the
    // one-row fallback while a chrome field is focused and no measurement arrived.
    property bool keyboardFloor: editing || finding
            || historyFilter.focused || proxyUrlField.focused || rulesField.focused
    property int keyboardOverlap: keyboardInset.softRow <= 0 ? 0
            : Math.round(Math.min(keyboardInset.limit,
                keyboardInset.height > 0 ? keyboardInset.height
                    : (keyboardFloor ? keyboardInset.softRow : 0)))
    property bool browsing: !engine.activeTabHome
    property bool editing: false
    property bool finding: false
    property bool dialogOpen: false
    property real submitTime: 0
    property real dismissKeyTime: 0
    property string noticeText: ""
    property int bookmarkCount: 0
    property int proxySeen: -1
    property int historyCount: 0
    property int downloadCount: 0

    property string ctxLink: ""
    property string ctxText: ""
    property string ctxImage: ""
    property string ctxMedia: ""
    property string ctxMediaKind: ""
    property string pendingConfirm: ""

    property bool sheetOpen: menuSheet.opened || tabsSheet.opened || searchSheet.opened
                             || historySheet.opened || bookmarkSheet.opened
                             || downloadSheet.opened || zoomSheet.opened
                             || clearSheet.opened || contextSheet.opened
                             || proxySheet.opened
    property bool showSuggestions: editing && (keyboardInset.softRow > 0
            ? addressFieldTop.text.length : addressField.text.length) > 0
    property bool pageCovered: sheetOpen || editing || dialogOpen || engine.nativeOverlayOpen

    // Day / Night palette (Via minimalist aesthetic)
    property bool dark: engine.nightMode
    property variant bgPage: Color.create(dark ? "#141517" : "#f6f7f9")
    property variant bgBar: Color.create(dark ? "#1e2024" : "#ffffff")
    property variant bgPill: Color.create(dark ? "#2c2f36" : "#f1f3f5")
    property variant bgCard: Color.create(dark ? "#22252b" : "#ffffff")
    property variant fgMain: Color.create(dark ? "#e8eaed" : "#202124")
    property variant fgSub: Color.create(dark ? "#9aa0a6" : "#5f6368")
    property variant accent: Color.create("#2f6fed")

    function iconSrc(name) {
        return "asset:///icons/" + name + (root.dark ? "_dark.png" : ".png")
    }

    function displayCaption() {
        if (root.noticeText.length > 0)
            return root.noticeText
        if (!root.browsing)
            return "搜索或输入网址"
        if (engine.title && engine.title.length > 0)
            return engine.title
        var host = Address.displayHost(engine.url)
        return host.length > 0 ? host : engine.url
    }

    function showToast(text) {
        if (!text || text.length === 0)
            return
        if (root.browsing && !root.pageCovered && !engine.pageFullscreen) {
            root.noticeText = text
            noticeTimer.start()
        } else {
            toast.body = text
            toast.show()
        }
    }

    function isHttpUrl(u) {
        return !!u && (u.indexOf("http://") === 0 || u.indexOf("https://") === 0)
    }

    function isStreamManifestUrl(u) {
        return !!u && /\.(m3u8|mpd)(\?|#|$)/i.test(u)
    }

    function formatContextHeader() {
        if (root.ctxLink.length > 0) {
            var linkClip = root.ctxLink.length > 160 ? (root.ctxLink.slice(0, 160) + "…") : root.ctxLink
            return root.ctxText.length > 0 ? (root.ctxText + "\n" + linkClip) : linkClip
        }
        if (root.ctxMedia.length > 0) {
            var prefix = (root.ctxMediaKind === "audio") ? "音频：" : "视频："
            if (root.ctxMedia === "__bb_big_media__" || root.ctxMedia === "__bb_big_data__")
                return prefix + "内嵌媒体（较大数据）"
            if (root.ctxMedia.indexOf("data:") === 0)
                return prefix + "内嵌媒体 (" + root.ctxMedia.slice(0, 48).split(",")[0] + ")"
            if (root.ctxMedia.indexOf("blob:") === 0)
                return prefix + "流媒体 / 临时媒体源"
            return prefix + (root.ctxMedia.length > 160 ? (root.ctxMedia.slice(0, 160) + "…") : root.ctxMedia)
        }
        if (root.ctxImage.length > 0) {
            if (root.ctxImage === "__bb_big_data__")
                return "内嵌图片（较大数据）"
            if (root.ctxImage.indexOf("data:") === 0) {
                var head = root.ctxImage.slice(0, 48).split(",")[0]
                return "内嵌图片 (" + head + ")"
            }
            if (root.ctxImage.indexOf("blob:") === 0)
                return "页面临时图片 (blob)"
            return root.ctxImage.length > 160 ? (root.ctxImage.slice(0, 160) + "…") : root.ctxImage
        }
        return ""
    }

    function applySearch() {
        Address.setSearchBase(engine.searchUrlBase)
    }

    function clearFindUi() {
        if (!root.finding)
            return
        root.finding = false
        findField.text = ""
        findCountLabel.text = ""
        engine.stopFind()
        findField.loseFocus()
    }

    function askConfirm(action, titleText, bodyText) {
        root.pendingConfirm = action
        root.dialogOpen = true
        confirmDialog.title = titleText
        confirmDialog.body = bodyText
        confirmDialog.show()
    }

    function beginEdit() {
        beginEditWith(root.browsing ? engine.url : "")
    }

    function focusAddress() {
        if (keyboardInset.softRow > 0)
            addressFieldTop.requestFocus()
        else
            addressField.requestFocus()
    }

    function blurAddress() {
        addressFieldTop.loseFocus()
        addressField.loseFocus()
    }

    function beginEditWith(seed) {
        clearFindUi()
        root.editing = true
        var value = seed || ""
        addressField.text = value
        addressFieldTop.text = value
        root.focusAddress()
        updateSuggestions(value)
    }

    function endEdit() {
        root.dismissKeyTime = Date.now()
        root.editing = false
        suggestionModel.clear()
        root.blurAddress()
        syncPageInput()
    }

    function go(raw) {
        var result = Address.classifyAddress(raw)
        if (result.action === "empty")
            return
        root.submitTime = Date.now()
        clearFindUi()
        root.editing = false
        suggestionModel.clear()
        root.blurAddress()
        engine.open(result.url)
    }

    function openExternal(url) {
        if (!url || url.length === 0)
            return
        closeAllSheets()
        clearFindUi()
        root.editing = false
        suggestionModel.clear()
        root.blurAddress()
        engine.open(url)
    }

    function openInvoked(raw) {
        var result = Address.classifyAddress(raw)
        if (result.action === "empty")
            return
        closeAllSheets()
        clearFindUi()
        root.editing = false
        suggestionModel.clear()
        root.blurAddress()
        if (root.browsing)
            engine.newTab(result.url)
        else
            engine.open(result.url)
    }

    function closeAllSheets() {
        menuSheet.close()
        tabsSheet.close()
        searchSheet.close()
        historySheet.close()
        bookmarkSheet.close()
        downloadSheet.close()
        zoomSheet.close()
        clearSheet.close()
        contextSheet.close()
        proxySheet.close()
    }

    function reloadProxyModel() {
        proxyModel.clear()
        var list = proxy.nodes
        if (list && list.length > 0)
            proxyModel.append(list)
    }

    function handleBack() {
        if (root.editing) {
            endEdit()
            return
        }
        if (root.finding) {
            endFind()
            return
        }
        if (engine.pageFullscreen) {
            engine.exitFullscreen()
            return
        }
        if (engine.canGoBack) {
            engine.back()
        } else if (root.browsing) {
            engine.goHome()
        }
    }

    function endFind() {
        root.dismissKeyTime = Date.now()
        clearFindUi()
        syncPageInput()
    }

    function updateSuggestions(text) {
        suggestionModel.clear()
        var trimmed = String(text || "").replace(/^\s+|\s+$/g, "")
        if (trimmed.length === 0)
            return
        var classified = Address.classifyAddress(trimmed)
        var rows = []
        if (classified.action === "navigate") {
            rows.push({
                kind: "go",
                title: "前往 " + trimmed,
                url: classified.url
            })
        }
        rows.push({
            kind: "search",
            title: "使用 " + engine.searchLabel + " 搜索 “" + trimmed + "”",
            url: engine.searchUrlBase + encodeURIComponent(trimmed)
        })
        var matches = engine.suggest(trimmed)
        for (var i = 0; i < matches.length; i++) {
            var m = matches[i]
            var prefix = m.kind === "bookmark" ? "★ " : "⏱ "
            rows.push({
                kind: m.kind,
                title: prefix + (m.title && m.title.length > 0 ? m.title : m.url),
                url: m.url
            })
        }
        suggestionModel.append(rows)
    }

    function reloadStartShortcuts() {
        startModel.clear()
        var bms = engine.topBookmarks(8)
        var rows = []
        if (bms && bms.length > 0) {
            for (var i = 0; i < bms.length; i++) {
                rows.push({
                    title: bms[i].title && bms[i].title.length > 0 ? bms[i].title : Address.displayHost(bms[i].url),
                    url: bms[i].url
                })
            }
        } else {
            rows = [
                { title: "百度", url: "https://m.baidu.com" },
                { title: "必应", url: "https://www.bing.com" },
                { title: "维基百科", url: "https://zh.m.wikipedia.org" },
                { title: "GitHub", url: "https://github.com" }
            ]
        }
        startModel.append(rows)
    }

    function reloadTabsModel() {
        tabsModel.clear()
        var list = engine.tabs
        var rows = []
        for (var i = 0; i < list.length; i++) {
            var t = list[i]
            var active = (i === engine.activeTabIndex)
            var name = t.title && t.title.length > 0 ? t.title : (t.isHome ? "起始页" : t.url)
            rows.push({
                index: i,
                title: (active ? "● " : "") + name,
                url: t.isHome ? "起始页" : (t.url || ""),
                active: active
            })
        }
        tabsModel.append(rows)
    }

    function reloadBookmarksModel() {
        bookmarkModel.clear()
        var list = engine.bookmarks
        if (list && list.length > 0)
            bookmarkModel.append(list)
        root.bookmarkCount = bookmarkModel.size()
    }

    function reloadHistoryModel(filterText) {
        historyModel.clear()
        var list = engine.visits
        var needle = String(filterText || "").replace(/^\s+|\s+$/g, "").toLowerCase()
        var rows = []
        for (var i = 0; i < list.length; i++) {
            var v = list[i]
            var t = v.title || v.url || ""
            var u = v.url || ""
            if (needle.length === 0
                    || t.toLowerCase().indexOf(needle) !== -1
                    || u.toLowerCase().indexOf(needle) !== -1) {
                rows.push({ title: t, url: u })
            }
        }
        if (rows.length > 0)
            historyModel.append(rows)
        root.historyCount = historyModel.size()
    }

    function formatBytes(bytes) {
        if (!bytes || bytes <= 0)
            return "0 KB"
        if (bytes >= 1048576)
            return (bytes / 1048576).toFixed(1) + " MB"
        return Math.max(1, Math.round(bytes / 1024)) + " KB"
    }

    function reloadDownloadsModel() {
        var list = engine.downloads
        var rows = []
        for (var i = 0; i < list.length; i++) {
            var d = list[i]
            var st = d.state || ""
            var statusText = ""
            if (st === "completed") {
                statusText = formatBytes(d.total > 0 ? d.total : d.received)
            } else if (st === "inProgress") {
                statusText = (d.total > 0)
                    ? (Math.min(100, Math.floor(100 * d.received / d.total)) + "%")
                    : formatBytes(d.received)
            } else if (st === "canceled") {
                statusText = "已取消"
            } else {
                statusText = "失败"
            }
            rows.push({
                id: d.id || d.guid || "",
                filename: d.filename || d.url || "download",
                url: d.url || "",
                state: st,
                status: statusText
            })
        }
        var sameOrder = (downloadModel.size() === rows.length)
        if (sameOrder) {
            for (var j = 0; j < rows.length; j++) {
                var cur = downloadModel.value(j)
                if (!cur || cur.id !== rows[j].id) {
                    sameOrder = false
                    break
                }
            }
        }
        if (sameOrder) {
            for (var k = 0; k < rows.length; k++) {
                var oldRow = downloadModel.value(k)
                var newRow = rows[k]
                if (oldRow.status !== newRow.status
                        || oldRow.state !== newRow.state
                        || oldRow.filename !== newRow.filename
                        || oldRow.url !== newRow.url) {
                    downloadModel.replace(k, newRow)
                }
            }
        } else {
            downloadModel.clear()
            if (rows.length > 0)
                downloadModel.append(rows)
        }
        root.downloadCount = downloadModel.size()
    }

    function fieldInputMode(kind) {
        if (kind === "email") return TextFieldInputMode.EmailAddress
        if (kind === "number") return TextFieldInputMode.NumbersAndPunctuation
        if (kind === "tel") return TextFieldInputMode.PhoneNumber
        return TextFieldInputMode.Default
    }

    function pageKey(event, inField) {
        var k = event.key
        var c = event.keycap
        if ((c >= 0xE000 && k >= 0x80 && k < 0x100)
                || ((c == k || c == 0) && (k == 0xE1 || k == 0xE2 || k == 0xE3 || k == 0xE4 || k == 0xE9 || k == 0xEA))) {
            k += 0xF000
        }
        if (inField && (k == 13 || k == 10 || k == 0xF00D || (k >= 0x20 && k != 0x7F && k < 0xE000)))
            return
        engine.sendKey(k)
    }

    function syncPageInput() {
        if (root.editing || root.finding || root.sheetOpen || root.dialogOpen || engine.nativeOverlayOpen)
            return
        if (!root.browsing) {
            if (pageInput.focused)
                pageInput.loseFocus()
            rootBox.requestFocus()
            return
        }
        if (engine.pageEditing && engine.engineState == "ready")
            pageInput.requestFocus()
        else
            rootBox.requestFocus()
    }

    keyListeners: [
        KeyListener {
            onKeyPressed: {
                var k = event.key
                if (k == 13 && Date.now() - root.submitTime < 800)
                    return
                if (root.dialogOpen || engine.nativeOverlayOpen)
                    return
                // Q20 Classic hardware Menu (BB) key
                if (k == 0xF067) {
                    if (menuSheet.opened)
                        menuSheet.close()
                    else if (root.sheetOpen)
                        root.closeAllSheets()
                    else
                        menuSheet.open()
                    return
                }
                // Q20 Classic hardware Back / Escape key
                if (k == 0xF01B || k == 27 || k == 0xF232) {
                    if (Date.now() - root.dismissKeyTime < 250)
                        return
                    if (root.sheetOpen) {
                        root.closeAllSheets()
                    } else if (root.editing) {
                        root.endEdit()
                    } else if (root.finding) {
                        root.endFind()
                    } else if (engine.pageFullscreen) {
                        engine.exitFullscreen()
                    } else if (!pageInput.focused && root.browsing) {
                        root.handleBack()
                    }
                    return
                }
                if (root.sheetOpen || root.editing || root.finding || pageInput.focused)
                    return
                if (k == 0xF233 && engine.canGoForward) {
                    engine.forward()
                    return
                }
                if (k == 0xF235 && root.browsing) {
                    engine.reload()
                    return
                }
                // Start Page: Type-to-Search on Q20 physical keyboard
                if (!root.browsing) {
                    if (k >= 0x21 && k < 0x7F)
                        root.beginEditWith(String.fromCharCode(k))
                    return
                }
                if (engine.engineState == "ready")
                    root.pageKey(event, false)
            }
        }
    ]

    Container {
        id: rootBox
        background: root.bgPage
        horizontalAlignment: HorizontalAlignment.Fill
        verticalAlignment: VerticalAlignment.Fill
        focusRetentionPolicyFlags: FocusRetentionPolicy.LoseToFocusable
        navigation.defaultHighlightEnabled: false
        navigation.focusPolicy: NavigationFocusPolicy.NotFocusable
        bottomPadding: root.keyboardOverlap
        layout: StackLayout {}

        eventHandlers: [
            TrackpadHandler {
                consumeTrackpadEvents: ConsumeTrackpadEvent.None
                onTrackpad: {
                    if (event.trackpadEventType == TrackpadEventType.Move
                            && root.browsing && !root.pageCovered && engine.engineState == "ready") {
                        engine.scrollPage(event.deltaX, event.deltaY)
                    } else if (event.trackpadEventType == TrackpadEventType.End) {
                        engine.endScroll()
                    }
                }
            }
        ]

        // ---- Main content area above the bottom bar ----
        Container {
            horizontalAlignment: HorizontalAlignment.Fill
            verticalAlignment: VerticalAlignment.Fill
            layoutProperties: StackLayoutProperties { spaceQuota: 1 }
            layout: DockLayout {}
            background: root.bgPage

            // Hidden input bridge for Q20 physical keyboard + Chinese IME into webpage fields.
            TextField {
                id: pageInput
                backgroundVisible: false
                focusPolicy: FocusPolicy.None
                navigation.focusPolicy: NavigationFocusPolicy.NotFocusable
                navigation.defaultHighlightEnabled: false
                focusRetentionPolicyFlags: FocusRetentionPolicy.LoseToFocusable
                verticalAlignment: VerticalAlignment.Bottom
                horizontalAlignment: HorizontalAlignment.Fill
                inputMode: root.fieldInputMode(engine.fieldKind)
                input {
                    flags: TextInputFlag.AutoCapitalizationOff | TextInputFlag.AutoCorrectionOff
                           | TextInputFlag.AutoPeriodOff
                    submitKey: SubmitKey.Go
                    submitKeyFocusBehavior: SubmitKeyFocusBehavior.Keep
                    onSubmitted: engine.sendKey(13)
                }
                onTextChanging: {
                    if (text.length > 0) {
                        engine.typeText(text)
                        pageInput.text = ""
                    }
                }
                keyListeners: [
                    KeyListener {
                        onKeyPressed: root.pageKey(event, true)
                    }
                ]
            }

            // ---- Via-style Minimalist Start Page ----
            Container {
                visible: !root.browsing && !root.editing
                horizontalAlignment: HorizontalAlignment.Fill
                verticalAlignment: VerticalAlignment.Fill
                leftPadding: 28
                rightPadding: 28
                topPadding: 44
                bottomPadding: 16
                background: root.bgPage
                layout: StackLayout {}

                Label {
                    text: "BB-Chromium"
                    horizontalAlignment: HorizontalAlignment.Center
                    textStyle.fontSize: FontSize.XXLarge
                    textStyle.fontWeight: FontWeight.W500
                    textStyle.color: root.accent
                    textFormat: TextFormat.Plain
                }

                // Via-style Start Page Search Box + Engine Switcher
                Container {
                    horizontalAlignment: HorizontalAlignment.Fill
                    topMargin: 20
                    bottomMargin: 24
                    leftPadding: 18
                    rightPadding: 10
                    preferredHeight: 74
                    background: root.bgCard
                    layout: StackLayout { orientation: LayoutOrientation.LeftToRight }

                    Container {
                        layoutProperties: StackLayoutProperties { spaceQuota: 1 }
                        verticalAlignment: VerticalAlignment.Fill
                        layout: DockLayout {}
                        gestureHandlers: [
                            TapHandler {
                                onTapped: root.beginEdit()
                            }
                        ]
                        Label {
                            text: "搜索或输入网址"
                            verticalAlignment: VerticalAlignment.Center
                            textStyle.fontSize: FontSize.Small
                            textStyle.color: root.fgSub
                            textFormat: TextFormat.Plain
                        }
                    }

                    Container {
                        verticalAlignment: VerticalAlignment.Center
                        leftPadding: 14
                        rightPadding: 14
                        topPadding: 8
                        bottomPadding: 8
                        background: root.bgPill
                        gestureHandlers: [
                            TapHandler {
                                onTapped: searchSheet.open()
                            }
                        ]
                        Label {
                            text: engine.searchLabel + " ▾"
                            textStyle.fontSize: FontSize.XSmall
                            textStyle.color: root.fgMain
                            textFormat: TextFormat.Plain
                        }
                    }
                }

                Label {
                    text: engine.bookmarkCount > 0 ? "常用书签" : "快速访问"
                    textStyle.fontSize: FontSize.XSmall
                    textStyle.color: root.fgSub
                    bottomMargin: 8
                    textFormat: TextFormat.Plain
                }

                ListView {
                    layoutProperties: StackLayoutProperties { spaceQuota: 1 }
                    dataModel: ArrayDataModel { id: startModel }
                    listItemComponents: [
                        ListItemComponent {
                            StandardListItem {
                                title: ListItemData.title
                                description: ListItemData.url
                            }
                        }
                    ]
                    onTriggered: {
                        var row = dataModel.data(indexPath)
                        if (row && row.url)
                            root.openExternal(row.url)
                    }
                }
            }

            // ---- Engine starting / error status ----
            Container {
                visible: root.browsing && !root.editing
                         && (engine.engineState == "starting"
                             || engine.engineState == "failed"
                             || engine.engineState == "stopped")
                horizontalAlignment: HorizontalAlignment.Center
                verticalAlignment: VerticalAlignment.Center
                leftPadding: 32
                rightPadding: 32

                Label {
                    horizontalAlignment: HorizontalAlignment.Center
                    text: engine.engineState == "starting" ? "正在启动 Chrome 内核…"
                        : engine.engineState == "failed" ? "Chrome 内核启动失败"
                        : "Chrome 内核已停止"
                    textStyle.color: root.fgSub
                    textFormat: TextFormat.Plain
                }
                Button {
                    visible: engine.engineState == "failed" || engine.engineState == "stopped"
                    topMargin: 20
                    horizontalAlignment: HorizontalAlignment.Center
                    text: "重新启动内核"
                    onClicked: engine.restartEngine()
                }
            }

            // ---- Embedded Chromium 120 Surface ----
            ForeignWindowControl {
                id: surface
                windowId: engine.windowId
                visible: root.browsing && !root.pageCovered
                         && engine.engineState != "stopped"
                         && engine.engineState != "failed"
                updatedProperties: WindowProperty.Position | WindowProperty.Visible
                keyInputForwardingEnabled: false
                horizontalAlignment: HorizontalAlignment.Fill
                verticalAlignment: VerticalAlignment.Fill
                attachedObjects: [
                    LayoutUpdateHandler {
                        onLayoutFrameChanged: {
                            if (root.keyboardOverlap > 0)
                                return
                            if (layoutFrame.width >= 200 && layoutFrame.height >= 200) {
                                root.screenWidth = layoutFrame.width
                                engine.setViewSize(layoutFrame.width, layoutFrame.height)
                            }
                        }
                    }
                ]
            }

            // ---- Address Edit Backdrop & Instant Suggestions ----
            Container {
                visible: root.editing
                horizontalAlignment: HorizontalAlignment.Fill
                verticalAlignment: VerticalAlignment.Fill
                background: root.bgPage
                layout: StackLayout {}

                // Always-visible compact quick actions (clear / paste / copy / cancel)
                Container {
                    horizontalAlignment: HorizontalAlignment.Fill
                    leftPadding: 14
                    rightPadding: 14
                    topPadding: 12
                    bottomPadding: 10
                    background: root.bgBar
                    layout: StackLayout { orientation: LayoutOrientation.LeftToRight }

                    Button {
                        visible: (keyboardInset.softRow > 0 ? addressFieldTop.text.length
                                : addressField.text.length) > 0
                        text: "清空"
                        minWidth: 0
                        rightMargin: 8
                        layoutProperties: StackLayoutProperties { spaceQuota: 1 }
                        onClicked: {
                            addressField.text = ""
                            addressFieldTop.text = ""
                            suggestionModel.clear()
                            root.focusAddress()
                        }
                    }
                    Button {
                        text: "粘贴前往"
                        minWidth: 0
                        rightMargin: 8
                        layoutProperties: StackLayoutProperties { spaceQuota: 1 }
                        onClicked: {
                            var clip = host.clipboardText()
                            if (clip && clip.length > 0)
                                root.go(clip)
                            else
                                root.showToast("剪贴板为空")
                        }
                    }
                    Button {
                        visible: root.browsing
                        text: "复制"
                        minWidth: 0
                        rightMargin: 8
                        layoutProperties: StackLayoutProperties { spaceQuota: 1 }
                        onClicked: {
                            host.copyText(engine.url)
                            root.endEdit()
                            root.showToast("已复制网址")
                        }
                    }
                    Button {
                        text: "取消"
                        minWidth: 0
                        layoutProperties: StackLayoutProperties { spaceQuota: 1 }
                        onClicked: root.endEdit()
                    }
                }

                // Passport's symbol row covers a field pinned to the bottom edge,
                // including after @123 opens the taller pad. Keep the field up here.
                Container {
                    visible: root.editing && keyboardInset.softRow > 0
                    horizontalAlignment: HorizontalAlignment.Fill
                    leftPadding: 14
                    rightPadding: 14
                    bottomPadding: 12
                    background: root.bgBar

                    Container {
                        horizontalAlignment: HorizontalAlignment.Fill
                        background: root.bgPill
                        leftPadding: 14
                        rightPadding: 8
                        preferredHeight: 74
                        minHeight: 74
                        maxHeight: 74
                        layout: DockLayout {}
                        TextField {
                            id: addressFieldTop
                            horizontalAlignment: HorizontalAlignment.Fill
                            hintText: "搜索或输入网址"
                            backgroundVisible: false
                            clearButtonVisible: true
                            inputMode: TextFieldInputMode.Default
                            textStyle.color: root.fgMain
                            verticalAlignment: VerticalAlignment.Center
                            input {
                                flags: TextInputFlag.AutoCapitalizationOff | TextInputFlag.AutoCorrectionOff
                                       | TextInputFlag.AutoPeriodOff
                                submitKey: SubmitKey.Go
                                onSubmitted: root.go(addressFieldTop.text)
                            }
                            onTextChanging: {
                                if (root.editing && keyboardInset.softRow > 0)
                                    root.updateSuggestions(text)
                            }
                            keyListeners: [
                                KeyListener {
                                    onKeyPressed: {
                                        if (event.key == 27 || event.key == 0xF01B)
                                            root.endEdit()
                                    }
                                }
                            ]
                        }
                    }
                }

                Container {
                    visible: !root.showSuggestions
                    horizontalAlignment: HorizontalAlignment.Fill
                    leftPadding: 24
                    rightPadding: 24
                    topPadding: 24
                    layout: StackLayout {}

                    Label {
                        text: "输入网址或使用 " + engine.searchLabel + " 搜索"
                        textStyle.fontSize: FontSize.Small
                        textStyle.color: root.fgSub
                        textFormat: TextFormat.Plain
                    }
                }

                ListView {
                    visible: root.showSuggestions
                    layoutProperties: StackLayoutProperties { spaceQuota: 1 }
                    dataModel: ArrayDataModel { id: suggestionModel }
                    listItemComponents: [
                        ListItemComponent {
                            StandardListItem {
                                title: ListItemData.title
                                description: ListItemData.url
                            }
                        }
                    ]
                    onTriggered: {
                        var row = dataModel.data(indexPath)
                        if (row && row.url)
                            root.openExternal(row.url)
                    }
                }
            }

            Container {
                visible: proxy.enabled && !engine.pageFullscreen
                horizontalAlignment: HorizontalAlignment.Left
                verticalAlignment: VerticalAlignment.Top
                topMargin: 8
                leftMargin: 12
                leftPadding: 12
                rightPadding: 12
                preferredHeight: 28
                minHeight: 28
                maxHeight: 28
                background: proxy.mode == "global" ? Color.create("#2f6fed")
                          : proxy.mode == "direct" ? Color.create("#e8eaed")
                          : Color.create("#18864b")
                layout: DockLayout {}
                Label {
                    text: proxy.mode == "global" ? "全局"
                        : proxy.mode == "direct" ? "直连"
                        : "规则"
                    verticalAlignment: VerticalAlignment.Center
                    horizontalAlignment: HorizontalAlignment.Center
                    textStyle.fontSize: FontSize.XSmall
                    textStyle.fontWeight: FontWeight.W500
                    textStyle.color: proxy.mode == "direct" ? Color.create("#202124") : Color.create("#ffffff")
                    textFormat: TextFormat.Plain
                }
            }
        }

        // ---- Thin 4px Progress Bar ----
        Container {
            horizontalAlignment: HorizontalAlignment.Fill
            preferredHeight: 4
            minHeight: 4
            maxHeight: 4
            background: (engine.pageFullscreen && !root.editing && !root.finding)
                        ? Color.create("#000000") : root.bgBar
            layout: DockLayout {}

            Container {
                visible: root.browsing && engine.loading && !engine.pageFullscreen
                background: root.accent
                verticalAlignment: VerticalAlignment.Fill
                preferredWidth: Math.max(16, root.screenWidth * engine.progress)
            }
        }

        // ---- Via Minimalist Bottom Bar (92px + 4px progress = 96px) ----
        Container {
            id: bottomBar
            horizontalAlignment: HorizontalAlignment.Fill
            preferredHeight: 92
            minHeight: 92
            maxHeight: 92
            background: (engine.pageFullscreen && !root.editing && !root.finding)
                        ? Color.create("#000000") : root.bgBar
            leftPadding: 4
            rightPadding: 4
            layout: DockLayout {}

            // Normal / Address Bar
            Container {
                visible: !root.finding && (!engine.pageFullscreen || root.editing)
                horizontalAlignment: HorizontalAlignment.Fill
                verticalAlignment: VerticalAlignment.Center
                layout: StackLayout { orientation: LayoutOrientation.LeftToRight }

                ImageButton {
                    preferredWidth: 68
                    preferredHeight: 68
                    defaultImageSource: root.iconSrc("back")
                    pressedImageSource: root.iconSrc("back")
                    disabledImageSource: root.iconSrc("back")
                    enabled: root.editing || root.browsing
                    opacity: enabled ? 1.0 : 0.32
                    verticalAlignment: VerticalAlignment.Center
                    onClicked: root.handleBack()
                }

                // Address Pill. Hidden on Passport while editing; that field is at the top.
                Container {
                    visible: !root.editing || keyboardInset.softRow <= 0
                    layoutProperties: StackLayoutProperties { spaceQuota: 1 }
                    background: root.bgPill
                    leftPadding: 14
                    rightPadding: 6
                    preferredHeight: 68
                    verticalAlignment: VerticalAlignment.Center
                    layout: StackLayout { orientation: LayoutOrientation.LeftToRight }

                    ImageView {
                        visible: !root.editing && root.browsing && engine.url.indexOf("https://") === 0
                        imageSource: root.iconSrc("lock")
                        preferredWidth: 30
                        preferredHeight: 30
                        rightMargin: 6
                        verticalAlignment: VerticalAlignment.Center
                    }

                    Container {
                        layoutProperties: StackLayoutProperties { spaceQuota: 1 }
                        verticalAlignment: VerticalAlignment.Center
                        layout: DockLayout {}

                        Label {
                            visible: !root.editing
                            text: root.displayCaption()
                            verticalAlignment: VerticalAlignment.Center
                            textStyle.fontSize: FontSize.Small
                            textStyle.color: root.noticeText.length > 0 ? root.accent
                                : (root.browsing ? root.fgMain : root.fgSub)
                            textFormat: TextFormat.Plain
                        }

                        TextField {
                            id: addressField
                            visible: root.editing && keyboardInset.softRow <= 0
                            hintText: "搜索或输入网址"
                            backgroundVisible: false
                            clearButtonVisible: true
                            inputMode: TextFieldInputMode.Default
                            textStyle.color: root.fgMain
                            verticalAlignment: VerticalAlignment.Center
                            input {
                                flags: TextInputFlag.AutoCapitalizationOff | TextInputFlag.AutoCorrectionOff
                                       | TextInputFlag.AutoPeriodOff
                                submitKey: SubmitKey.Go
                                onSubmitted: root.go(addressField.text)
                            }
                            onTextChanging: {
                                if (root.editing)
                                    root.updateSuggestions(text)
                            }
                            keyListeners: [
                                KeyListener {
                                    onKeyPressed: {
                                        if (event.key == 27 || event.key == 0xF01B)
                                            root.endEdit()
                                    }
                                }
                            ]
                        }

                        Container {
                            visible: !root.editing
                            horizontalAlignment: HorizontalAlignment.Fill
                            verticalAlignment: VerticalAlignment.Fill
                            background: Color.Transparent
                            gestureHandlers: [
                                TapHandler {
                                    onTapped: root.beginEdit()
                                }
                            ]
                        }
                    }

                    ImageButton {
                        visible: !root.editing && root.browsing
                        preferredWidth: 58
                        preferredHeight: 58
                        defaultImageSource: engine.loading ? root.iconSrc("stop") : root.iconSrc("reload")
                        pressedImageSource: engine.loading ? root.iconSrc("stop") : root.iconSrc("reload")
                        verticalAlignment: VerticalAlignment.Center
                        onClicked: engine.loading ? engine.stopLoad() : engine.reload()
                    }
                }

                ImageButton {
                    visible: !root.editing && engine.pageEditing && root.browsing
                    preferredWidth: 64
                    preferredHeight: 68
                    defaultImageSource: root.iconSrc("paste")
                    pressedImageSource: root.iconSrc("paste")
                    verticalAlignment: VerticalAlignment.Center
                    onClicked: engine.paste()
                }

                ImageButton {
                    visible: !root.editing && !engine.pageEditing
                    preferredWidth: 64
                    preferredHeight: 68
                    defaultImageSource: root.iconSrc("forward")
                    pressedImageSource: root.iconSrc("forward")
                    disabledImageSource: root.iconSrc("forward")
                    enabled: engine.canGoForward
                    opacity: enabled ? 1.0 : 0.32
                    verticalAlignment: VerticalAlignment.Center
                    onClicked: engine.forward()
                }

                // Via-style Tabs Counter Pill
                Container {
                    visible: !root.editing
                    preferredWidth: 60
                    preferredHeight: 68
                    verticalAlignment: VerticalAlignment.Center
                    layout: DockLayout {}
                    gestureHandlers: [
                        TapHandler {
                            onTapped: {
                                root.reloadTabsModel()
                                tabsSheet.open()
                            }
                        }
                    ]
                    Container {
                        preferredWidth: 42
                        preferredHeight: 42
                        horizontalAlignment: HorizontalAlignment.Center
                        verticalAlignment: VerticalAlignment.Center
                        background: root.fgMain
                        layout: DockLayout {}
                        Container {
                            preferredWidth: 36
                            preferredHeight: 36
                            horizontalAlignment: HorizontalAlignment.Center
                            verticalAlignment: VerticalAlignment.Center
                            background: root.bgBar
                            layout: DockLayout {}
                            Label {
                                text: String(engine.tabCount)
                                horizontalAlignment: HorizontalAlignment.Center
                                verticalAlignment: VerticalAlignment.Center
                                textStyle.fontSize: FontSize.XSmall
                                textStyle.fontWeight: FontWeight.Bold
                                textStyle.color: root.fgMain
                                textFormat: TextFormat.Plain
                            }
                        }
                    }
                }

                ImageButton {
                    visible: !root.editing
                    preferredWidth: 64
                    preferredHeight: 68
                    defaultImageSource: root.iconSrc("more")
                    pressedImageSource: root.iconSrc("more")
                    verticalAlignment: VerticalAlignment.Center
                    onClicked: menuSheet.open()
                }
            }

            // Fullscreen Video Dark Bottom Bar (fixed 92px height, keeps ForeignWindowControl geometry intact)
            Container {
                visible: engine.pageFullscreen && !root.finding && !root.editing
                horizontalAlignment: HorizontalAlignment.Fill
                verticalAlignment: VerticalAlignment.Center
                leftPadding: 14
                rightPadding: 14
                layout: StackLayout { orientation: LayoutOrientation.LeftToRight }

                Container {
                    layoutProperties: StackLayoutProperties { spaceQuota: 1 }
                    preferredHeight: 62
                    minHeight: 62
                    maxHeight: 62
                    background: Color.create("#24262b")
                    verticalAlignment: VerticalAlignment.Center
                    layout: DockLayout {}
                    gestureHandlers: [
                        TapHandler {
                            onTapped: engine.exitFullscreen()
                        }
                    ]
                    Label {
                        text: "退出全屏"
                        horizontalAlignment: HorizontalAlignment.Center
                        verticalAlignment: VerticalAlignment.Center
                        textStyle.fontSize: FontSize.Small
                        textStyle.color: Color.create("#f1f3f5")
                        textFormat: TextFormat.Plain
                    }
                }

                Container {
                    visible: root.isHttpUrl(engine.fullscreenMediaUrl)
                    leftMargin: 12
                    layoutProperties: StackLayoutProperties { spaceQuota: 1 }
                    preferredHeight: 62
                    minHeight: 62
                    maxHeight: 62
                    background: root.accent
                    verticalAlignment: VerticalAlignment.Center
                    layout: DockLayout {}
                    gestureHandlers: [
                        TapHandler {
                            onTapped: engine.openExternalMedia(engine.fullscreenMediaUrl, "video")
                        }
                    ]
                    Label {
                        text: "系统播放器打开"
                        horizontalAlignment: HorizontalAlignment.Center
                        verticalAlignment: VerticalAlignment.Center
                        textStyle.fontSize: FontSize.Small
                        textStyle.color: Color.create("#ffffff")
                        textFormat: TextFormat.Plain
                    }
                }
            }

            // Find-in-Page Bottom Bar
            Container {
                visible: root.finding
                horizontalAlignment: HorizontalAlignment.Fill
                verticalAlignment: VerticalAlignment.Center
                leftPadding: 8
                layout: StackLayout { orientation: LayoutOrientation.LeftToRight }

                Container {
                    layoutProperties: StackLayoutProperties { spaceQuota: 1 }
                    background: root.bgPill
                    leftPadding: 12
                    rightPadding: 10
                    preferredHeight: 68
                    verticalAlignment: VerticalAlignment.Center
                    layout: StackLayout { orientation: LayoutOrientation.LeftToRight }

                    TextField {
                        id: findField
                        layoutProperties: StackLayoutProperties { spaceQuota: 1 }
                        hintText: "页内查找"
                        backgroundVisible: false
                        textStyle.color: root.fgMain
                        verticalAlignment: VerticalAlignment.Center
                        input {
                            submitKey: SubmitKey.Search
                            onSubmitted: engine.findInPage(findField.text, false)
                        }
                        onTextChanging: {
                            engine.stopFind()
                            if (text.length > 0)
                                engine.findInPage(text, false)
                            else
                                findCountLabel.text = ""
                        }
                        keyListeners: [
                            KeyListener {
                                onKeyPressed: {
                                    if (event.key == 27 || event.key == 0xF01B)
                                        root.endFind()
                                }
                            }
                        ]
                    }
                    Label {
                        id: findCountLabel
                        verticalAlignment: VerticalAlignment.Center
                        textStyle.fontSize: FontSize.XSmall
                        textStyle.color: root.fgSub
                        textFormat: TextFormat.Plain
                    }
                }

                ImageButton {
                    preferredWidth: 64
                    preferredHeight: 68
                    defaultImageSource: root.iconSrc("up")
                    pressedImageSource: root.iconSrc("up")
                    verticalAlignment: VerticalAlignment.Center
                    onClicked: engine.findInPage(findField.text, true)
                }
                ImageButton {
                    preferredWidth: 64
                    preferredHeight: 68
                    defaultImageSource: root.iconSrc("down")
                    pressedImageSource: root.iconSrc("down")
                    verticalAlignment: VerticalAlignment.Center
                    onClicked: engine.findInPage(findField.text, false)
                }
                ImageButton {
                    preferredWidth: 64
                    preferredHeight: 68
                    defaultImageSource: root.iconSrc("stop")
                    pressedImageSource: root.iconSrc("stop")
                    verticalAlignment: VerticalAlignment.Center
                    onClicked: root.endFind()
                }
            }
        }
    }

    attachedObjects: [
        Timer {
            id: noticeTimer
            singleShot: true
            interval: 2200
            onTimeout: root.noticeText = ""
        },
        SystemToast {
            id: toast
        },
        SystemDialog {
            id: confirmDialog
            confirmButton.label: "确定"
            cancelButton.label: "取消"
            onFinished: {
                root.dialogOpen = false
                var act = root.pendingConfirm
                root.pendingConfirm = ""
                if (value == SystemUiResult.ConfirmButtonSelection) {
                    if (act === "clearVisits") {
                        engine.clearVisits()
                        if (historySheet.opened)
                            root.reloadHistoryModel("")
                    } else if (act === "clearAllData") {
                        engine.clearAllData()
                    } else if (act === "closeAllTabs") {
                        root.clearFindUi()
                        engine.closeAllTabs()
                    }
                }
                root.syncPageInput()
            }
        },
        SystemDialog {
            id: jsAlertDialog
            title: "网页提示"
            confirmButton.label: "确定"
            cancelButton.label: "取消"
            onFinished: {
                root.dialogOpen = false
                engine.handleJsDialog(value == SystemUiResult.ConfirmButtonSelection)
                root.syncPageInput()
            }
        },
        SystemPrompt {
            id: jsPromptDialog
            title: "网页输入"
            confirmButton.label: "确定"
            cancelButton.label: "取消"
            onFinished: {
                root.dialogOpen = false
                engine.handleJsDialog(
                    value == SystemUiResult.ConfirmButtonSelection,
                    jsPromptDialog.inputFieldTextEntry())
                root.syncPageInput()
            }
        },

        // ---- Via Menu / Toolbox Sheet ----
        Sheet {
            id: menuSheet
            onClosed: root.syncPageInput()
            Page {
                titleBar: TitleBar {
                    title: "BB-Chromium 工具箱"
                    dismissAction: ActionItem { title: "关闭"; onTriggered: menuSheet.close() }
                }
                ScrollView {
                    Container {
                        leftPadding: 24
                        rightPadding: 24
                        topPadding: 16
                        bottomPadding: 24

                        Button {
                            text: engine.bookmarked ? "★ 取消书签" : "☆ 加入书签"
                            enabled: root.browsing
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                engine.toggleBookmark()
                                menuSheet.close()
                            }
                        }
                        Button {
                            text: "书签 (" + engine.bookmarkCount + ")"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                menuSheet.close()
                                root.reloadBookmarksModel()
                                bookmarkSheet.open()
                            }
                        }
                        Button {
                            text: "历史记录 (" + engine.visitCount + ")"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                menuSheet.close()
                                historyFilter.text = ""
                                root.reloadHistoryModel("")
                                historySheet.open()
                            }
                        }
                        Button {
                            text: "下载管理 (" + engine.downloadCount + ")"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                menuSheet.close()
                                root.reloadDownloadsModel()
                                downloadSheet.open()
                            }
                        }
                        Button {
                            text: proxy.menuLabel
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                menuSheet.close()
                                proxyUrlField.text = proxy.subscriptionUrl
                                rulesField.text = proxy.rulesText
                                root.reloadProxyModel()
                                proxySheet.open()
                                proxyListTimer.start()
                            }
                        }
                        Button {
                            text: "搜索引擎：" + engine.searchLabel
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                menuSheet.close()
                                searchSheet.open()
                            }
                        }
                        Button {
                            text: "页内查找"
                            enabled: root.browsing && engine.engineState == "ready"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                menuSheet.close()
                                root.finding = true
                                findField.requestFocus()
                            }
                        }
                        Button {
                            text: engine.nightMode ? "夜间模式：开" : "夜间模式：关"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                engine.setNightMode(!engine.nightMode)
                                menuSheet.close()
                            }
                        }
                        Button {
                            text: engine.desktop ? "网页模式：电脑版" : "网页模式：手机版"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                engine.setDesktop(!engine.desktop)
                                menuSheet.close()
                            }
                        }
                        Button {
                            text: "页面缩放：" + engine.zoom + "%"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                menuSheet.close()
                                zoomSheet.open()
                            }
                        }
                        Button {
                            text: engine.noImages ? "无图省流：开" : "无图省流：关"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                engine.setNoImages(!engine.noImages)
                                menuSheet.close()
                            }
                        }
                        Button {
                            text: "复制网址"
                            enabled: root.browsing
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                host.copyText(engine.url)
                                menuSheet.close()
                                root.showToast("已复制网址")
                            }
                        }
                        Button {
                            text: "分享网址"
                            enabled: root.browsing
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                menuSheet.close()
                                engine.shareText(engine.url)
                            }
                        }
                        Button {
                            text: "返回起始页"
                            enabled: root.browsing
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                menuSheet.close()
                                root.clearFindUi()
                                engine.goHome()
                            }
                        }
                        Button {
                            text: "清除浏览数据"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                menuSheet.close()
                                clearSheet.open()
                            }
                        }
                        Button {
                            text: engine.verifyCerts ? "HTTPS 证书校验：开" : "HTTPS 证书校验：关"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                engine.setVerifyCerts(!engine.verifyCerts)
                                menuSheet.close()
                            }
                        }
                        Button {
                            text: "重启 Chrome 内核"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                menuSheet.close()
                                engine.restartEngine()
                            }
                        }
                        Label {
                            topMargin: 14
                            horizontalAlignment: HorizontalAlignment.Center
                            text: "BB-Chromium 2.0 · Chromium 120"
                            textStyle.fontSize: FontSize.XSmall
                            textStyle.color: root.fgSub
                            textFormat: TextFormat.Plain
                        }
                    }
                }
            }
        },

        // ---- Tabs Sheet ----
        Sheet {
            id: tabsSheet
            onClosed: root.syncPageInput()
            Page {
                titleBar: TitleBar {
                    title: "标签页 (" + engine.tabCount + ")"
                    dismissAction: ActionItem { title: "关闭"; onTriggered: tabsSheet.close() }
                    acceptAction: ActionItem {
                        title: "新建"
                        onTriggered: {
                            tabsSheet.close()
                            root.clearFindUi()
                            engine.newTab("")
                        }
                    }
                }
                Container {
                    horizontalAlignment: HorizontalAlignment.Fill
                    verticalAlignment: VerticalAlignment.Fill
                    layout: StackLayout {}

                    ListView {
                        id: tabsListView
                        layoutProperties: StackLayoutProperties { spaceQuota: 1 }
                        dataModel: ArrayDataModel { id: tabsModel }

                        function closeOne(idx) {
                            engine.closeTab(idx)
                            root.reloadTabsModel()
                        }

                        listItemComponents: [
                            ListItemComponent {
                                StandardListItem {
                                    id: tabRow
                                    title: ListItemData.title
                                    description: ListItemData.url
                                    contextActions: [
                                        ActionSet {
                                            title: ListItemData.title
                                            DeleteActionItem {
                                                title: "关闭此标签页"
                                                onTriggered: tabRow.ListItem.view.closeOne(ListItemData.index)
                                            }
                                        }
                                    ]
                                }
                            }
                        ]
                        onTriggered: {
                            var row = dataModel.data(indexPath)
                            tabsSheet.close()
                            if (row !== undefined) {
                                root.clearFindUi()
                                engine.switchTab(row.index)
                            }
                        }
                    }

                    Container {
                        leftPadding: 24
                        rightPadding: 24
                        topPadding: 8
                        bottomPadding: 12
                        Button {
                            text: "关闭全部标签页"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                tabsSheet.close()
                                root.askConfirm("closeAllTabs", "关闭全部标签页", "确定关闭全部标签页并返回起始页吗？")
                            }
                        }
                    }
                }
            }
        },

        // ---- Search Engine Sheet ----
        Sheet {
            id: searchSheet
            onClosed: root.syncPageInput()
            Page {
                titleBar: TitleBar {
                    title: "搜索引擎"
                    dismissAction: ActionItem { title: "关闭"; onTriggered: searchSheet.close() }
                }
                Container {
                    leftPadding: 24
                    rightPadding: 24
                    topPadding: 16
                    Button {
                        text: (engine.searchEngine == "baidu" ? "✓ " : "") + "百度"
                        horizontalAlignment: HorizontalAlignment.Fill
                        onClicked: { engine.setSearchEngine("baidu"); searchSheet.close() }
                    }
                    Button {
                        text: (engine.searchEngine == "bing" ? "✓ " : "") + "必应"
                        horizontalAlignment: HorizontalAlignment.Fill
                        onClicked: { engine.setSearchEngine("bing"); searchSheet.close() }
                    }
                    Button {
                        text: (engine.searchEngine == "google" ? "✓ " : "") + "Google"
                        horizontalAlignment: HorizontalAlignment.Fill
                        onClicked: { engine.setSearchEngine("google"); searchSheet.close() }
                    }
                    Button {
                        text: (engine.searchEngine == "sogou" ? "✓ " : "") + "搜狗"
                        horizontalAlignment: HorizontalAlignment.Fill
                        onClicked: { engine.setSearchEngine("sogou"); searchSheet.close() }
                    }
                    Button {
                        text: (engine.searchEngine == "duck" ? "✓ " : "") + "DuckDuckGo"
                        horizontalAlignment: HorizontalAlignment.Fill
                        onClicked: { engine.setSearchEngine("duck"); searchSheet.close() }
                    }
                }
            }
        },

        // ---- Zoom Sheet ----
        Sheet {
            id: zoomSheet
            onClosed: root.syncPageInput()
            Page {
                titleBar: TitleBar {
                    title: "页面缩放"
                    dismissAction: ActionItem { title: "关闭"; onTriggered: zoomSheet.close() }
                }
                Container {
                    leftPadding: 24
                    rightPadding: 24
                    topPadding: 16
                    Button { text: (engine.zoom == 80 ? "✓ " : "") + "80%"; horizontalAlignment: HorizontalAlignment.Fill; onClicked: { engine.setZoom(80); zoomSheet.close() } }
                    Button { text: (engine.zoom == 90 ? "✓ " : "") + "90%"; horizontalAlignment: HorizontalAlignment.Fill; onClicked: { engine.setZoom(90); zoomSheet.close() } }
                    Button { text: (engine.zoom == 100 ? "✓ " : "") + "100%（默认）"; horizontalAlignment: HorizontalAlignment.Fill; onClicked: { engine.setZoom(100); zoomSheet.close() } }
                    Button { text: (engine.zoom == 110 ? "✓ " : "") + "110%"; horizontalAlignment: HorizontalAlignment.Fill; onClicked: { engine.setZoom(110); zoomSheet.close() } }
                    Button { text: (engine.zoom == 125 ? "✓ " : "") + "125%"; horizontalAlignment: HorizontalAlignment.Fill; onClicked: { engine.setZoom(125); zoomSheet.close() } }
                    Button { text: (engine.zoom == 150 ? "✓ " : "") + "150%"; horizontalAlignment: HorizontalAlignment.Fill; onClicked: { engine.setZoom(150); zoomSheet.close() } }
                }
            }
        },

        Sheet {
            id: proxySheet
            onClosed: {
                proxyListTimer.stop()
                root.syncPageInput()
            }
            Page {
                titleBar: TitleBar {
                    title: "代理"
                    dismissAction: ActionItem { title: "关闭"; onTriggered: proxySheet.close() }
                }
                ScrollView {
                    bottomMargin: root.keyboardOverlap
                    scrollViewProperties.scrollMode: ScrollMode.Vertical
                Container {
                    leftPadding: 24
                    rightPadding: 24
                    topPadding: 16
                    bottomPadding: 24
                    Button {
                        text: proxy.enabled ? "关闭代理" : "打开代理"
                        horizontalAlignment: HorizontalAlignment.Fill
                        onClicked: proxy.setEnabled(!proxy.enabled)
                    }
                    Button {
                        text: proxy.mode == "global" ? "✓ 全局" : "全局"
                        horizontalAlignment: HorizontalAlignment.Fill
                        onClicked: proxy.setMode("global")
                    }
                    Button {
                        text: proxy.mode == "rule" ? "✓ 代理" : "代理"
                        horizontalAlignment: HorizontalAlignment.Fill
                        onClicked: proxy.setMode("rule")
                    }
                    Button {
                        text: proxy.mode == "direct" ? "✓ 直连" : "直连"
                        horizontalAlignment: HorizontalAlignment.Fill
                        onClicked: proxy.setMode("direct")
                    }
                    TextArea {
                        id: rulesField
                        hintText: "每行一条：DOMAIN-SUFFIX,google.com,PROXY"
                        preferredHeight: 220
                    }
                    Button {
                        text: "保存规则"
                        horizontalAlignment: HorizontalAlignment.Fill
                        onClicked: proxy.setRulesText(rulesField.text)
                    }
                    Button {
                        text: "恢复订阅规则"
                        horizontalAlignment: HorizontalAlignment.Fill
                        onClicked: {
                            proxy.resetSubscriptionRules()
                            rulesField.text = proxy.rulesText
                        }
                    }
                    TextField {
                        id: proxyUrlField
                        hintText: "Clash 订阅地址"
                    }
                    Button {
                        text: "更新订阅"
                        horizontalAlignment: HorizontalAlignment.Fill
                        onClicked: {
                            proxy.setSubscriptionUrl(proxyUrlField.text)
                            proxy.refresh()
                        }
                    }
                    Label {
                        text: proxy.statusText
                        multiline: true
                    }
                    ListView {
                        preferredHeight: 480
                        dataModel: ArrayDataModel { id: proxyModel }
                        listItemComponents: [
                            ListItemComponent {
                                StandardListItem {
                                    title: ListItemData.selected ? ("✓ " + ListItemData.name) : ListItemData.name
                                    description: ListItemData.supported ? (ListItemData.type + "  " + ListItemData.server) : ListItemData.reason
                                    enabled: ListItemData.supported
                                }
                            }
                        ]
                        onTriggered: {
                            var row = dataModel.data(indexPath)
                            if (row && row.supported) {
                                proxy.selectNode(row.name)
                                root.reloadProxyModel()
                            }
                        }
                    }
                }
                }
            }
        },
        Timer {
            id: proxyListTimer
            interval: 800
            onTimeout: {
                if (!proxySheet.opened) {
                    proxyListTimer.stop()
                    return
                }
                if (proxy.revision === root.proxySeen)
                    return
                root.proxySeen = proxy.revision
                root.reloadProxyModel()
            }
        },

        // ---- Bookmarks Sheet ----
        Sheet {
            id: bookmarkSheet
            onClosed: root.syncPageInput()
            Page {
                titleBar: TitleBar {
                    title: "书签"
                    dismissAction: ActionItem { title: "关闭"; onTriggered: bookmarkSheet.close() }
                }
                Container {
                    layout: DockLayout {}
                    Label {
                        visible: root.bookmarkCount === 0
                        text: "还没有书签。浏览网页时点菜单“加入书签”。"
                        multiline: true
                        horizontalAlignment: HorizontalAlignment.Center
                        verticalAlignment: VerticalAlignment.Center
                        textStyle.textAlign: TextAlign.Center
                    }
                    ListView {
                        dataModel: ArrayDataModel { id: bookmarkModel }

                        function openInNewTab(url) {
                            bookmarkSheet.close()
                            root.clearFindUi()
                            engine.newTab(url)
                        }
                        function copyLink(url) {
                            host.copyText(url)
                            root.showToast("已复制链接")
                        }
                        function removeItem(url) {
                            engine.removeBookmark(url)
                            root.reloadBookmarksModel()
                        }

                        listItemComponents: [
                            ListItemComponent {
                                StandardListItem {
                                    id: bmRow
                                    title: ListItemData.title
                                    description: ListItemData.url
                                    contextActions: [
                                        ActionSet {
                                            title: ListItemData.title
                                            ActionItem {
                                                title: "新标签页打开"
                                                onTriggered: bmRow.ListItem.view.openInNewTab(ListItemData.url)
                                            }
                                            ActionItem {
                                                title: "复制链接"
                                                onTriggered: bmRow.ListItem.view.copyLink(ListItemData.url)
                                            }
                                            DeleteActionItem {
                                                title: "删除书签"
                                                onTriggered: bmRow.ListItem.view.removeItem(ListItemData.url)
                                            }
                                        }
                                    ]
                                }
                            }
                        ]
                        onTriggered: {
                            var row = dataModel.data(indexPath)
                            if (row && row.url)
                                root.openExternal(row.url)
                        }
                    }
                }
            }
        },

        // ---- History Sheet ----
        Sheet {
            id: historySheet
            onClosed: root.syncPageInput()
            Page {
                titleBar: TitleBar {
                    title: "历史记录"
                    dismissAction: ActionItem { title: "关闭"; onTriggered: historySheet.close() }
                    acceptAction: ActionItem {
                        title: "清空"
                        onTriggered: {
                            if (engine.visitCount > 0)
                                root.askConfirm("clearVisits", "清空历史记录", "确定要清空全部浏览历史吗？")
                        }
                    }
                }
                Container {
                    horizontalAlignment: HorizontalAlignment.Fill
                    verticalAlignment: VerticalAlignment.Fill
                    bottomPadding: root.keyboardOverlap
                    layout: StackLayout {}

                    Container {
                        leftPadding: 16
                        rightPadding: 16
                        topPadding: 10
                        bottomPadding: 10
                        TextField {
                            id: historyFilter
                            hintText: "搜索历史记录"
                            clearButtonVisible: true
                            onTextChanging: root.reloadHistoryModel(text)
                        }
                    }

                    Container {
                        layoutProperties: StackLayoutProperties { spaceQuota: 1 }
                        layout: DockLayout {}
                        Label {
                            visible: root.historyCount === 0
                            text: "没有历史记录"
                            horizontalAlignment: HorizontalAlignment.Center
                            verticalAlignment: VerticalAlignment.Center
                        }
                        ListView {
                            dataModel: ArrayDataModel { id: historyModel }

                            function openInNewTab(url) {
                                historySheet.close()
                                root.clearFindUi()
                                engine.newTab(url)
                            }
                            function copyLink(url) {
                                host.copyText(url)
                                root.showToast("已复制链接")
                            }
                            function removeItem(url) {
                                engine.removeVisit(url)
                                root.reloadHistoryModel(historyFilter.text)
                            }

                            listItemComponents: [
                                ListItemComponent {
                                    StandardListItem {
                                        id: histRow
                                        title: ListItemData.title
                                        description: ListItemData.url
                                        contextActions: [
                                            ActionSet {
                                                title: ListItemData.title
                                                ActionItem {
                                                    title: "新标签页打开"
                                                    onTriggered: histRow.ListItem.view.openInNewTab(ListItemData.url)
                                                }
                                                ActionItem {
                                                    title: "复制链接"
                                                    onTriggered: histRow.ListItem.view.copyLink(ListItemData.url)
                                                }
                                                DeleteActionItem {
                                                    title: "删除此条记录"
                                                    onTriggered: histRow.ListItem.view.removeItem(ListItemData.url)
                                                }
                                            }
                                        ]
                                    }
                                }
                            ]
                            onTriggered: {
                                var row = dataModel.data(indexPath)
                                if (row && row.url)
                                    root.openExternal(row.url)
                            }
                        }
                    }
                }
            }
        },

        // ---- Downloads Sheet ----
        Sheet {
            id: downloadSheet
            onClosed: root.syncPageInput()
            Page {
                titleBar: TitleBar {
                    title: "下载管理"
                    dismissAction: ActionItem { title: "关闭"; onTriggered: downloadSheet.close() }
                    acceptAction: ActionItem {
                        title: "清除已完成"
                        onTriggered: engine.clearFinishedDownloads()
                    }
                }
                Container {
                    horizontalAlignment: HorizontalAlignment.Fill
                    verticalAlignment: VerticalAlignment.Fill
                    layout: StackLayout {}

                    Label {
                        leftMargin: 16
                        topMargin: 10
                        bottomMargin: 8
                        text: "保存目录：" + engine.downloadFolder
                        textStyle.fontSize: FontSize.XSmall
                        textStyle.color: root.fgSub
                        textFormat: TextFormat.Plain
                    }

                    Container {
                        layoutProperties: StackLayoutProperties { spaceQuota: 1 }
                        layout: DockLayout {}
                        Label {
                            visible: root.downloadCount === 0
                            text: "还没有下载记录。\n点击网页下载链接，或长按图片、音视频、链接可保存。"
                            multiline: true
                            horizontalAlignment: HorizontalAlignment.Center
                            verticalAlignment: VerticalAlignment.Center
                            textStyle.textAlign: TextAlign.Center
                        }
                        ListView {
                            dataModel: ArrayDataModel { id: downloadModel }

                            function openItem(id) {
                                engine.openDownload(id)
                            }
                            function retryItem(id) {
                                engine.retryDownload(id)
                            }
                            function cancelItem(id) {
                                engine.cancelDownload(id)
                            }
                            function deleteItem(id, deleteFile) {
                                engine.deleteDownload(id, deleteFile)
                            }
                            function copyLink(url) {
                                host.copyText(url)
                                root.showToast("已复制下载链接")
                            }

                            listItemComponents: [
                                ListItemComponent {
                                    StandardListItem {
                                        id: dlRow
                                        title: ListItemData.filename
                                        description: ListItemData.url
                                        status: ListItemData.status
                                        contextActions: [
                                            ActionSet {
                                                title: ListItemData.filename
                                                ActionItem {
                                                    title: "打开文件"
                                                    enabled: !!ListItemData && ListItemData.state == "completed"
                                                    onTriggered: dlRow.ListItem.view.openItem(ListItemData.id)
                                                }
                                                ActionItem {
                                                    title: "重试下载"
                                                    enabled: !!ListItemData
                                                             && (ListItemData.state == "failed" || ListItemData.state == "canceled")
                                                             && !!ListItemData.url
                                                             && (ListItemData.url.indexOf("http://") === 0
                                                                 || ListItemData.url.indexOf("https://") === 0)
                                                    onTriggered: dlRow.ListItem.view.retryItem(ListItemData.id)
                                                }
                                                ActionItem {
                                                    title: "取消下载"
                                                    enabled: !!ListItemData && ListItemData.state == "inProgress"
                                                    onTriggered: dlRow.ListItem.view.cancelItem(ListItemData.id)
                                                }
                                                ActionItem {
                                                    title: "复制下载链接"
                                                    enabled: !!ListItemData && !!ListItemData.url
                                                             && (ListItemData.url.indexOf("http://") === 0
                                                                 || ListItemData.url.indexOf("https://") === 0)
                                                    onTriggered: dlRow.ListItem.view.copyLink(ListItemData.url)
                                                }
                                                ActionItem {
                                                    title: "仅移除记录"
                                                    onTriggered: dlRow.ListItem.view.deleteItem(ListItemData.id, false)
                                                }
                                                DeleteActionItem {
                                                    title: "删除文件和记录"
                                                    onTriggered: dlRow.ListItem.view.deleteItem(ListItemData.id, true)
                                                }
                                            }
                                        ]
                                    }
                                }
                            ]
                            onTriggered: {
                                var row = dataModel.data(indexPath)
                                if (row && row.state === "completed")
                                    engine.openDownload(row.id)
                            }
                        }
                    }
                }
            }
        },

        // ---- Clear Browsing Data Sheet ----
        Sheet {
            id: clearSheet
            onClosed: root.syncPageInput()
            Page {
                titleBar: TitleBar {
                    title: "清除浏览数据"
                    dismissAction: ActionItem { title: "关闭"; onTriggered: clearSheet.close() }
                }
                Container {
                    leftPadding: 24
                    rightPadding: 24
                    topPadding: 16
                    Button {
                        text: "清除网页缓存"
                        horizontalAlignment: HorizontalAlignment.Fill
                        onClicked: { engine.clearCache(); clearSheet.close() }
                    }
                    Button {
                        text: "清除 Cookie（退出网站登录）"
                        horizontalAlignment: HorizontalAlignment.Fill
                        onClicked: { engine.clearCookies(); clearSheet.close() }
                    }
                    Button {
                        text: "清空历史记录"
                        horizontalAlignment: HorizontalAlignment.Fill
                        onClicked: {
                            clearSheet.close()
                            root.askConfirm("clearVisits", "清空历史记录", "确定要清空全部浏览历史吗？")
                        }
                    }
                    Button {
                        text: "全部清除（缓存 + Cookie + 历史）"
                        horizontalAlignment: HorizontalAlignment.Fill
                        onClicked: {
                            clearSheet.close()
                            root.askConfirm("clearAllData", "全部清除", "将清除网页缓存、网站登录 Cookie 和全部浏览历史，确定继续吗？")
                        }
                    }
                }
            }
        },

        // ---- Long-Press Link / Image / Media Context Sheet ----
        Sheet {
            id: contextSheet
            onClosed: root.syncPageInput()
            Page {
                titleBar: TitleBar {
                    title: "页面操作"
                    dismissAction: ActionItem { title: "关闭"; onTriggered: contextSheet.close() }
                }
                ScrollView {
                    Container {
                        leftPadding: 24
                        rightPadding: 24
                        topPadding: 16
                        Label {
                            visible: root.ctxLink.length > 0 || root.ctxImage.length > 0 || root.ctxMedia.length > 0
                            text: root.formatContextHeader()
                            multiline: true
                            textStyle.fontSize: FontSize.XSmall
                            textStyle.color: root.fgSub
                            bottomMargin: 14
                            textFormat: TextFormat.Plain
                        }
                        Button {
                            visible: root.ctxLink.length > 0
                            text: "打开链接"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                if (root.isHttpUrl(root.ctxLink)) {
                                    root.openExternal(root.ctxLink)
                                } else {
                                    contextSheet.close()
                                    engine.openExternalUri(root.ctxLink)
                                }
                            }
                        }
                        Button {
                            visible: root.isHttpUrl(root.ctxLink)
                            text: "在新标签页打开"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                contextSheet.close()
                                root.clearFindUi()
                                engine.newTab(root.ctxLink)
                            }
                        }
                        Button {
                            visible: root.isHttpUrl(root.ctxLink)
                            text: "下载链接"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                contextSheet.close()
                                engine.saveResource(root.ctxLink)
                            }
                        }
                        Button {
                            visible: root.ctxLink.length > 0
                            text: "复制链接地址"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                host.copyText(root.ctxLink)
                                contextSheet.close()
                                root.showToast("已复制链接")
                            }
                        }
                        Button {
                            visible: root.ctxText.length > 0
                            text: "复制链接文字"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                host.copyText(root.ctxText)
                                contextSheet.close()
                                root.showToast("已复制文字")
                            }
                        }
                        Button {
                            visible: root.ctxLink.length > 0
                            text: "分享链接"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                contextSheet.close()
                                engine.shareText(root.ctxLink)
                            }
                        }
                        Button {
                            visible: (root.isHttpUrl(root.ctxMedia) && !root.isStreamManifestUrl(root.ctxMedia))
                                     || root.ctxMedia.indexOf("data:") === 0
                                     || root.ctxMedia === "__bb_big_media__"
                                     || root.ctxMedia === "__bb_big_data__"
                            text: root.ctxMediaKind === "audio" ? "保存音频到下载" : "保存视频到下载"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                contextSheet.close()
                                engine.saveResource(root.ctxMedia)
                            }
                        }
                        Button {
                            visible: root.isHttpUrl(root.ctxMedia)
                            text: "用系统播放器打开"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                contextSheet.close()
                                engine.openExternalMedia(root.ctxMedia, root.ctxMediaKind)
                            }
                        }
                        Button {
                            visible: root.isHttpUrl(root.ctxMedia)
                            text: "复制媒体地址"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                host.copyText(root.ctxMedia)
                                contextSheet.close()
                                root.showToast("已复制媒体地址")
                            }
                        }
                        Label {
                            visible: root.ctxMedia.indexOf("blob:") === 0
                            text: "该媒体为流媒体或临时地址，暂不支持直接下载"
                            multiline: true
                            topMargin: 6
                            bottomMargin: 10
                            textStyle.fontSize: FontSize.XSmall
                            textStyle.color: root.fgSub
                            textFormat: TextFormat.Plain
                        }
                        Button {
                            visible: root.ctxImage.length > 0
                            text: "保存图片到下载"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                contextSheet.close()
                                engine.saveResource(root.ctxImage)
                            }
                        }
                        Button {
                            visible: root.isHttpUrl(root.ctxImage)
                            text: "查看图片"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: root.openExternal(root.ctxImage)
                        }
                        Button {
                            visible: root.isHttpUrl(root.ctxImage)
                            text: "复制图片地址"
                            horizontalAlignment: HorizontalAlignment.Fill
                            onClicked: {
                                host.copyText(root.ctxImage)
                                contextSheet.close()
                                root.showToast("已复制图片地址")
                            }
                        }
                    }
                }
            }
        }
    ]

    onCreationCompleted: {
        engine.watch(surface)
        root.applySearch()
        root.reloadStartShortcuts()
        engine.libraryChanged.connect(function () {
            root.applySearch()
            root.reloadStartShortcuts()
            if (bookmarkSheet.opened)
                root.reloadBookmarksModel()
            if (historySheet.opened)
                root.reloadHistoryModel(historyFilter.text)
        })
        engine.downloadsChanged.connect(function () {
            if (downloadSheet.opened)
                root.reloadDownloadsModel()
        })
        engine.tabsChanged.connect(function () {
            if (tabsSheet.opened)
                root.reloadTabsModel()
            if (!root.browsing)
                root.clearFindUi()
            root.syncPageInput()
        })
        engine.note.connect(root.showToast)
        engine.pageEditingChanged.connect(root.syncPageInput)
        engine.engineStateChanged.connect(root.syncPageInput)
        engine.nativeOverlayOpenChanged.connect(root.syncPageInput)
        engine.pageFullscreenChanged.connect(root.syncPageInput)
        engine.pageTouched.connect(function () {
            if (root.editing)
                root.endEdit()
        })
        engine.contextMenuRequested.connect(function (link, text, image, media, mediaKind) {
            root.ctxLink = link
            root.ctxText = text
            root.ctxImage = image
            root.ctxMedia = media
            root.ctxMediaKind = mediaKind
            contextSheet.open()
        })
        engine.findResult.connect(function (found, count) {
            findCountLabel.text = (found || count > 0) ? (count + " 处") : "无匹配"
        })
        engine.jsDialogRequested.connect(function (type, message, defaultPrompt) {
            if (root.dialogOpen) {
                engine.handleJsDialog(false)
                return
            }
            root.dialogOpen = true
            if (type === "prompt") {
                jsPromptDialog.body = message
                jsPromptDialog.inputField.defaultText = defaultPrompt
                jsPromptDialog.show()
            } else {
                jsAlertDialog.body = message
                jsAlertDialog.cancelButton.label = (type === "confirm" || type === "beforeunload") ? "取消" : ""
                jsAlertDialog.show()
            }
        })
        host.openRequested.connect(root.openInvoked)

        var pending = host.takePending()
        if (pending && pending.length > 0)
            root.openInvoked(pending)
    }
}
