// Injected into every page via Page.addScriptToEvaluateOnNewDocument.
// Talks to Engine over Runtime.addBinding("__bbEvent") with JSON payloads.
(function () {
    if (window.__bb) return;

    var LONG_PRESS_MS = 550;
    var SLOP = 12;
    var MAX_INLINE_DATA_URL = 4 * 1024 * 1024;
    var pendingBigData = "";
    var pendingBigMedia = "";

    function report(obj) {
        try { window.__bbEvent(JSON.stringify(obj)); } catch (e) {}
    }

    function onReady(fn) {
        if (document.readyState && document.readyState !== "loading") {
            fn();
        } else {
            document.addEventListener("DOMContentLoaded", fn);
        }
    }

    function extForMime(mime) {
        var m = String(mime || "").split(";")[0].trim().toLowerCase();
        var map = {
            "image/jpeg": "jpg", "image/jpg": "jpg", "image/png": "png",
            "image/gif": "gif", "image/webp": "webp", "image/avif": "avif",
            "image/apng": "png", "image/svg+xml": "svg", "image/bmp": "bmp",
            "image/x-icon": "ico", "image/vnd.microsoft.icon": "ico",
            "audio/mpeg": "mp3", "audio/mp4": "m4a", "audio/aac": "aac",
            "audio/ogg": "ogg", "audio/opus": "opus", "audio/flac": "flac",
            "audio/wav": "wav", "audio/webm": "webm",
            "video/mp4": "mp4", "video/webm": "webm", "video/ogg": "ogv",
            "application/pdf": "pdf", "text/plain": "txt", "text/csv": "csv",
            "text/html": "html", "application/json": "json"
        };
        return map[m] || "";
    }

    function detachedDownload(url, suggestedName) {
        if (!url) return false;
        suppressClick = false;
        if (suppressTimer) {
            clearTimeout(suppressTimer);
            suppressTimer = null;
        }
        try {
            var a = document.createElement("a");
            a.href = url;
            a.download = suggestedName || "";
            a.rel = "noopener";
            origAnchorClick.call(a);
            return true;
        } catch (e) {
            return false;
        }
    }

    // Normalize detached <a target="_blank">.click() so SPA exports never spawn orphan windows.
    var origAnchorClick = (window.HTMLAnchorElement && HTMLAnchorElement.prototype.click)
        ? HTMLAnchorElement.prototype.click
        : function () {};
    if (window.HTMLAnchorElement && HTMLAnchorElement.prototype.click) {
        HTMLAnchorElement.prototype.click = function () {
            try {
                if (!this.isConnected && this.target && this.target !== "_self") {
                    var href = this.href || "";
                    if (this.hasAttribute("download") || /^(https?|blob|data):/i.test(href))
                        this.target = "_self";
                }
            } catch (e) {}
            return origAnchorClick.apply(this, arguments);
        };
    }

    function dataSuggestedName(dataUrl, base) {
        var m = String(dataUrl || "").match(/^data:([^;,]+)/i);
        var mime = m ? m[1].trim().toLowerCase() : "";
        var ext = mime ? extForMime(mime) : "";
        var stem = base;
        if (!stem) {
            if (mime.indexOf("image/") === 0) stem = "image";
            else if (mime.indexOf("audio/") === 0) stem = "audio";
            else if (mime.indexOf("video/") === 0) stem = "video";
            else stem = "download";
        }
        return stem + (ext ? ("." + ext) : "");
    }

    // Keep target="_blank" and window.open inside our browser cleanly.
    window.open = function (url) {
        if (url) {
            try {
                var resolved = new URL(url, location.href).href;
                if (/^blob:/i.test(resolved)) {
                    saveBlobInternal(resolved, "");
                } else if (/^data:/i.test(resolved)) {
                    detachedDownload(resolved, dataSuggestedName(resolved, ""));
                } else if (/^(mailto|tel|sms):/i.test(resolved)) {
                    report({ t: "externalUri", url: resolved });
                } else if (/^https?:/i.test(resolved)) {
                    report({ t: "openNewTab", url: resolved });
                } else {
                    location.href = resolved;
                }
            } catch (e) {
                if (!/^data:/i.test(String(url)))
                    location.href = url;
            }
        }
        return window;
    };

    // BB10 has no WebAuthn authenticator; let sites offer password/code login.
    try { delete window.PublicKeyCredential; } catch (e) {}
    if (window.CredentialsContainer) {
        var creds = CredentialsContainer.prototype;
        ["get", "create"].forEach(function (name) {
            var orig = creds[name];
            creds[name] = function (options) {
                if (options && options.publicKey)
                    return Promise.reject(new DOMException("Not supported", "NotSupportedError"));
                return orig.apply(this, arguments);
            };
        });
    }

    // W3C-clean Q20 battery safeguard: pause offscreen muted autoplay <video> loops
    // without touching play(), audio, or user-initiated playback.
    var autoPaused = (typeof WeakSet === "function") ? new WeakSet() : null;
    var observedVideos = (typeof WeakSet === "function") ? new WeakSet() : null;
    var videoObserver = null;
    if (typeof IntersectionObserver === "function" && autoPaused && observedVideos) {
        videoObserver = new IntersectionObserver(function (entries) {
            for (var i = 0; i < entries.length; i++) {
                var entry = entries[i];
                var v = entry.target;
                if (!v || !v.muted) continue;
                if (!entry.isIntersecting) {
                    if (!v.paused && !v.ended) {
                        autoPaused.add(v);
                        try { v.pause(); } catch (e) {}
                    }
                } else if (autoPaused.has(v)) {
                    autoPaused.delete(v);
                    if (v.muted && v.paused) {
                        try {
                            var p = v.play();
                            if (p && p.catch) p.catch(function () {});
                        } catch (e) {}
                    }
                }
            }
        }, { threshold: 0.05 });

        function watchVideo(v) {
            if (!v || v.tagName !== "VIDEO" || observedVideos.has(v)) return;
            observedVideos.add(v);
            try { videoObserver.observe(v); } catch (e) {}
        }
        function scanVideos(root) {
            if (!root) return;
            if (root.tagName === "VIDEO") watchVideo(root);
            var list = [];
            queryAllDeep(root, "video", list, 0);
            for (var i = 0; i < list.length; i++) watchVideo(list[i]);
        }
        if (document.documentElement) scanVideos(document.documentElement);
        onReady(function () {
            scanVideos(document.documentElement);
            if (typeof MutationObserver === "function" && document.documentElement) {
                var mo = new MutationObserver(function (muts) {
                    for (var i = 0; i < muts.length; i++) {
                        var added = muts[i].addedNodes;
                        for (var j = 0; j < added.length; j++) {
                            if (added[j] && added[j].nodeType === 1)
                                scanVideos(added[j]);
                        }
                    }
                });
                mo.observe(document.documentElement, { childList: true, subtree: true });
            }
        });
    }

    // DOM / Shadow DOM helpers.
    function inner(e) {
        return (e.composedPath && e.composedPath()[0]) || e.target;
    }
    function deepActive() {
        var el = document.activeElement;
        while (el && el.shadowRoot && el.shadowRoot.activeElement)
            el = el.shadowRoot.activeElement;
        return el;
    }
    function composedParent(node) {
        if (!node) return null;
        if (node.parentElement) return node.parentElement;
        var root = node.getRootNode ? node.getRootNode() : null;
        if (root && root.host) return root.host;
        return null;
    }
    function composedClosest(node, selector) {
        var cur = (node && node.nodeType === 1) ? node : composedParent(node);
        var hops = 0;
        while (cur && hops++ < 32) {
            if (cur.matches) {
                try {
                    if (cur.matches(selector)) return cur;
                } catch (e) {}
            }
            cur = composedParent(cur);
        }
        return null;
    }
    function deepElementsFromPoint(x, y) {
        var out = [];
        var seen = [];
        function walk(root, depth) {
            if (!root || !root.elementsFromPoint || depth > 6) return;
            var list;
            try { list = root.elementsFromPoint(x, y); } catch (e) { return; }
            for (var i = 0; i < list.length; i++) {
                var el = list[i];
                if (seen.indexOf(el) !== -1) continue;
                seen.push(el);
                out.push(el);
                if (el.shadowRoot) walk(el.shadowRoot, depth + 1);
            }
        }
        walk(document, 0);
        return out;
    }
    function queryAllDeep(root, selector, out, depth) {
        if (!root || !root.querySelectorAll || depth > 6) return;
        try {
            var list = root.querySelectorAll(selector);
            for (var i = 0; i < list.length; i++) out.push(list[i]);
            if (root.shadowRoot)
                queryAllDeep(root.shadowRoot, selector, out, depth + 1);
            if (root.tagName === "IFRAME" && root.contentDocument)
                queryAllDeep(root.contentDocument, selector, out, depth + 1);
            var all = root.querySelectorAll("*");
            for (var j = 0; j < all.length; j++) {
                if (all[j].shadowRoot)
                    queryAllDeep(all[j].shadowRoot, selector, out, depth + 1);
                if (all[j].tagName === "IFRAME" && all[j].contentDocument)
                    queryAllDeep(all[j].contentDocument, selector, out, depth + 1);
            }
        } catch (e) {}
    }

    function isEditable(el) {
        if (!el) return false;
        if (el.isContentEditable) return true;
        var tag = el.tagName;
        if (tag === "TEXTAREA") return !el.readOnly && !el.disabled;
        if (tag !== "INPUT") return false;
        return !/^(button|checkbox|color|file|hidden|image|radio|range|reset|submit)$/i.test(el.type)
            && !el.readOnly && !el.disabled;
    }
    function fieldKind(el) {
        if (!el || el.tagName !== "INPUT") return "text";
        var k = (el.getAttribute("inputmode") || el.type || "").toLowerCase();
        if (k === "numeric" || k === "decimal" || k === "number") return "number";
        return ["email", "url", "tel", "search"].indexOf(k) >= 0 ? k : "text";
    }

    // Track focus so Q20 physical keyboard & Chinese IME type into web inputs.
    var lastFocused = null;
    var lastEditing = false;
    function syncEditing() {
        var el = deepActive();
        var on = isEditable(el);
        if (el === lastFocused && on === lastEditing) return;
        lastFocused = el;
        lastEditing = on;
        report({ t: "editing", on: on, kind: fieldKind(el) });
    }
    document.addEventListener("focusin", syncEditing, true);
    document.addEventListener("focusout", function () { setTimeout(syncEditing, 0); }, true);

    // Prevent Chromium's native touch selection handles from crashing QNX content_shell.
    document.addEventListener("selectstart", function (e) {
        var t = inner(e);
        var node = (t && t.nodeType === 1) ? t : composedParent(t);
        if (!isEditable(node)) e.preventDefault();
    }, true);

    document.addEventListener("contextmenu", function (e) {
        var t = inner(e);
        var node = (t && t.nodeType === 1) ? t : composedParent(t);
        if (!isEditable(node)) e.preventDefault();
    }, true);

    // Safe image & media URL extraction.
    function isValidMediaUrl(u) {
        return !!u && /^(https?|data|blob):/i.test(u);
    }
    function isTinyDataPlaceholder(u) {
        return !!u && u.length < 220 && /^data:image\/(gif|svg\+xml|png)[;,]/i.test(u);
    }
    function lazyImgSrc(img) {
        var attrs = ["data-src", "data-original", "data-actualsrc", "data-lazy-src"];
        for (var i = 0; i < attrs.length; i++) {
            var raw = (img.getAttribute(attrs[i]) || "").trim();
            if (!raw) continue;
            try {
                var resolved = new URL(raw, location.href).href;
                if (isValidMediaUrl(resolved) && !isTinyDataPlaceholder(resolved))
                    return resolved;
            } catch (e) {}
        }
        return "";
    }
    function safeImgSrc(img) {
        if (!img) return "";
        var cur = img.currentSrc || "";
        if (!cur) {
            var raw = (img.getAttribute("src") || "").trim();
            if (raw) cur = img.src || "";
        }
        if (isValidMediaUrl(cur) && !isTinyDataPlaceholder(cur))
            return cur;
        var lazy = lazyImgSrc(img);
        if (lazy) return lazy;
        return isValidMediaUrl(cur) ? cur : "";
    }
    function safeMediaSrc(m) {
        if (!m) return "";
        if (isValidMediaUrl(m.currentSrc)) return m.currentSrc;
        var raw = (m.getAttribute("src") || "").trim();
        if (raw && isValidMediaUrl(m.src)) return m.src;
        var sources = m.querySelectorAll ? m.querySelectorAll("source[src]") : [];
        var fallback = "";
        for (var i = 0; i < sources.length; i++) {
            var s = sources[i];
            if (!(s.getAttribute("src") || "").trim() || !isValidMediaUrl(s.src)) continue;
            if (!fallback) fallback = s.src;
            var type = (s.getAttribute("type") || "").toLowerCase();
            if (type.indexOf("mp4") !== -1 || type.indexOf("mpeg") !== -1 || type.indexOf("aac") !== -1)
                return s.src;
        }
        return fallback;
    }
    function extractCssBgImage(el) {
        var cur = el;
        for (var hop = 0; cur && hop < 4; hop++, cur = composedParent(cur)) {
            if (cur === document.body || cur === document.documentElement) break;
            if (!cur.getBoundingClientRect) continue;
            var bg;
            try { bg = window.getComputedStyle(cur).backgroundImage; } catch (e) { continue; }
            if (!bg || bg === "none" || bg.indexOf("url(") === -1) continue;
            var rect = cur.getBoundingClientRect();
            if (rect.width < 48 || rect.height < 48) continue;
            var match = bg.match(/url\(\s*(?:"([^"]+)"|'([^']+)'|([^)"'\s]+))\s*\)/i);
            if (!match) continue;
            var raw = match[1] || match[2] || match[3] || "";
            if (!raw) continue;
            try {
                var resolved = new URL(raw, location.href).href;
                if (/^(https?|data|blob):/i.test(resolved)) return resolved;
            } catch (e) {}
        }
        return "";
    }
    function findImageTarget(el, stack) {
        var img = composedClosest(el, "img");
        if (img) {
            var s = safeImgSrc(img);
            if (s) return s;
        }
        var pic = composedClosest(el, "picture");
        if (pic) {
            var pImg = pic.querySelector("img");
            var ps = safeImgSrc(pImg);
            if (ps) return ps;
        }
        for (var i = 0; i < stack.length; i++) {
            if (stack[i].tagName === "IMG") {
                var os = safeImgSrc(stack[i]);
                if (os) return os;
            }
        }
        return extractCssBgImage(el);
    }
    function findMediaTarget(el, stack) {
        var m = composedClosest(el, "video, audio");
        if (!m) {
            for (var i = 0; i < stack.length; i++) {
                var tag = stack[i].tagName;
                if (tag === "VIDEO" || tag === "AUDIO") {
                    m = stack[i];
                    break;
                }
            }
        }
        if (!m) return null;
        var rawPoster = (m.tagName === "VIDEO") ? (m.getAttribute("poster") || "").trim() : "";
        return {
            kind: m.tagName.toLowerCase(),
            src: safeMediaSrc(m),
            poster: (rawPoster && isValidMediaUrl(m.poster)) ? m.poster : ""
        };
    }

    // Touch and long-press menu for links/images/media.
    var press = null;
    var suppressClick = false;
    var suppressTimer = null;
    var lastTouchAt = 0;

    function armSuppressReset(ms) {
        if (suppressTimer) clearTimeout(suppressTimer);
        suppressTimer = setTimeout(function () {
            suppressClick = false;
            suppressTimer = null;
        }, ms);
    }
    function cancelPress() {
        if (press && press.timer) clearTimeout(press.timer);
        press = null;
    }

    document.addEventListener("touchstart", function (e) {
        var now = Date.now();
        if (now - lastTouchAt > 400) {
            lastTouchAt = now;
            report({ t: "touch" });
        }
        cancelPress();
        if (e.touches.length !== 1) return;
        var t = e.touches[0];
        var target = inner(e);
        press = { x: t.clientX, y: t.clientY, target: target, field: isEditable(target) };
        press.timer = setTimeout(function () {
            var p = press;
            press = null;
            if (!p || p.field) return;
            var el = (p.target && p.target.nodeType === 1) ? p.target : composedParent(p.target);
            if (!el) return;
            var link = composedClosest(el, "a[href]");
            if (link && !/^(https?|mailto|tel|sms):/i.test(link.href || ""))
                link = null;
            var stack = deepElementsFromPoint(p.x, p.y);
            var image = findImageTarget(el, stack);
            var media = findMediaTarget(el, stack);
            var mediaSrc = media ? media.src : "";
            var mediaKind = media ? media.kind : "";
            if (!image && media && media.poster)
                image = media.poster;
            if (image && /^data:/i.test(image) && image.length > MAX_INLINE_DATA_URL) {
                pendingBigData = image;
                image = "__bb_big_data__";
            }
            if (mediaSrc && /^data:/i.test(mediaSrc) && mediaSrc.length > MAX_INLINE_DATA_URL) {
                pendingBigMedia = mediaSrc;
                mediaSrc = "__bb_big_media__";
            }
            if (!link && !image && !mediaSrc) return;
            suppressClick = true;
            armSuppressReset(650);
            report({
                t: "menu",
                link: link ? link.href : "",
                text: link ? (link.innerText || "").trim().slice(0, 120) : "",
                image: image,
                media: mediaSrc,
                mediaKind: mediaKind
            });
        }, LONG_PRESS_MS);
    }, { capture: true, passive: true });

    document.addEventListener("touchmove", function (e) {
        if (!press) return;
        var t = e.touches && e.touches[0];
        if (!t) return;
        if (Math.abs(t.clientX - press.x) > SLOP || Math.abs(t.clientY - press.y) > SLOP)
            cancelPress();
    }, { capture: true, passive: true });

    document.addEventListener("touchend", function () {
        cancelPress();
        if (suppressClick) armSuppressReset(350);
    }, { capture: true, passive: true });

    document.addEventListener("touchcancel", function () {
        cancelPress();
        if (suppressClick) armSuppressReset(120);
    }, { capture: true, passive: true });

    // Rewrite target="_blank" links, <base target>, and forms so nothing silently vanishes on QNX.
    function fixBaseTarget() {
        var bases = document.querySelectorAll("base[target]");
        for (var i = 0; i < bases.length; i++) {
            if (bases[i].target && bases[i].target !== "_self")
                bases[i].target = "_self";
        }
    }
    onReady(fixBaseTarget);

    document.addEventListener("click", function (e) {
        if (suppressClick) {
            e.preventDefault();
            e.stopPropagation();
            suppressClick = false;
            if (suppressTimer) {
                clearTimeout(suppressTimer);
                suppressTimer = null;
            }
            return;
        }
        var el = inner(e);
        if (el && el.nodeType !== 1) el = composedParent(el);
        var a = el ? composedClosest(el, "a[href]") : null;
        if (a && (a.hasAttribute("download") || /^(https?|blob|data):/i.test(a.href || ""))) {
            if (a.target && a.target !== "_self") {
                a.target = "_self";
            } else if (!a.target && document.querySelector("base[target]")) {
                fixBaseTarget();
                a.target = "_self";
            }
        }
    }, true);

    document.addEventListener("click", function (e) {
        if (e.defaultPrevented) return;
        var el = inner(e);
        if (el && el.nodeType !== 1) el = composedParent(el);
        var a = el ? composedClosest(el, "a[href]") : null;
        if (a && /^(mailto|tel|sms):/i.test(a.href || "")) {
            e.preventDefault();
            report({ t: "externalUri", url: a.href });
        }
    }, false);

    document.addEventListener("submit", function (e) {
        var form = e.target;
        if (form && form.tagName === "FORM" && form.target && form.target !== "_self")
            form.target = "_self";
    }, true);

    // Report HTML5 fullscreen changes (video / player container) to native shell.
    function extractFullscreenMedia(fs) {
        if (!fs) return "";
        try {
            if (fs.tagName === "VIDEO") {
                var direct = safeMediaSrc(fs);
                return /^https?:/i.test(direct) ? direct : "";
            }
            var videos = [];
            queryAllDeep(fs, "video", videos, 0);
            for (var i = 0; i < videos.length; i++) {
                var s = safeMediaSrc(videos[i]);
                if (/^https?:/i.test(s)) return s;
            }
        } catch (e) {}
        return "";
    }
    function syncFullscreen() {
        var fs = document.fullscreenElement || document.webkitFullscreenElement || null;
        report({
            t: "fullscreen",
            on: !!fs,
            media: extractFullscreenMedia(fs),
            top: window === window.top
        });
    }
    document.addEventListener("fullscreenchange", syncFullscreen, true);
    document.addEventListener("webkitfullscreenchange", syncFullscreen, true);

    // Disable accidental horizontal swipe back/forward overscroll.
    function lockOverscroll() {
        var els = [document.documentElement, document.body];
        for (var i = 0; i < els.length; i++) {
            if (els[i] && els[i].style && els[i].style.setProperty)
                els[i].style.setProperty("overscroll-behavior-x", "none", "important");
        }
    }
    lockOverscroll();
    onReady(lockOverscroll);

    function rescueBlobImage(blobUrl, suggestedName) {
        var imgs = [];
        queryAllDeep(document, "img", imgs, 0);
        for (var i = 0; i < imgs.length; i++) {
            var img = imgs[i];
            if ((img.currentSrc === blobUrl || img.src === blobUrl)
                    && img.complete && img.naturalWidth > 0 && img.naturalHeight > 0) {
                try {
                    var c = document.createElement("canvas");
                    c.width = img.naturalWidth;
                    c.height = img.naturalHeight;
                    var ctx = c.getContext("2d");
                    ctx.drawImage(img, 0, 0);
                    if (c.toBlob) {
                        c.toBlob(function (b) {
                            if (!b) {
                                report({ t: "note", code: "page_note_temp_img_export", text: "Cannot export temporary image" });
                                return;
                            }
                            var tmp = URL.createObjectURL(b);
                            detachedDownload(tmp, suggestedName || "image.png");
                            setTimeout(function () { URL.revokeObjectURL(tmp); }, 30000);
                        }, "image/png");
                        return true;
                    }
                } catch (e) {}
            }
        }
        return false;
    }

    function saveBlobInternal(blobUrl, suggestedName) {
        if (!blobUrl || !/^blob:/i.test(blobUrl)) return;
        try {
            fetch(blobUrl).then(function (res) {
                if (!res.ok) throw new Error("status " + res.status);
                var name = suggestedName || "";
                if (!name) {
                    var ext = extForMime(res.headers.get("content-type"));
                    name = ext ? ("download." + ext) : "download";
                }
                detachedDownload(blobUrl, name);
            }).catch(function () {
                if (!rescueBlobImage(blobUrl, suggestedName)) {
                    report({ t: "note", code: "page_note_stream_unsupported", text: "Streaming or expired temporary media cannot be saved directly" });
                }
            });
        } catch (e) {
            if (!rescueBlobImage(blobUrl, suggestedName)) {
                report({ t: "note", code: "page_note_stream_unsupported", text: "Streaming or expired temporary media cannot be saved directly" });
            }
        }
    }

    window.__bb = {
        find: function (query, backwards) {
            if (!query) {
                try { window.getSelection().removeAllRanges(); } catch (e) {}
                return { found: false, count: 0 };
            }
            var found = false;
            try {
                found = window.find(query, false, !!backwards, true, false, false, false);
            } catch (e) {}
            var body = (document.body && document.body.innerText) || "";
            var hay = body.toLowerCase();
            var needle = query.toLowerCase();
            var count = 0;
            var pos = 0;
            while ((pos = hay.indexOf(needle, pos)) !== -1 && count < 9999) {
                count++;
                pos += needle.length;
            }
            return { found: !!found, count: count };
        },
        stopFind: function () {
            try { window.getSelection().removeAllRanges(); } catch (e) {}
        },
        exitFullscreen: function () {
            try {
                if (document.fullscreenElement && document.exitFullscreen) {
                    var p = document.exitFullscreen();
                    if (p && p.catch) p.catch(function () {});
                } else if (document.webkitFullscreenElement && document.webkitExitFullscreen) {
                    document.webkitExitFullscreen();
                }
            } catch (e) {}
        },
        pauseMutedVideos: function () {
            var vids = [];
            queryAllDeep(document, "video", vids, 0);
            for (var i = 0; i < vids.length; i++) {
                if (vids[i].muted && !vids[i].paused) {
                    try { vids[i].pause(); } catch (e) {}
                }
            }
        },
        pauseAllMedia: function () {
            var els = [];
            queryAllDeep(document, "video, audio", els, 0);
            for (var i = 0; i < els.length; i++) {
                if (!els[i].paused) {
                    try { els[i].pause(); } catch (e) {}
                }
            }
        },
        triggerDownload: function (url, suggestedName) {
            var isBigImg = (url === "__bb_big_data__");
            var isBigMedia = (url === "__bb_big_media__");
            var actual = isBigImg ? pendingBigData : (isBigMedia ? pendingBigMedia : url);
            if (!actual) {
                report({ t: "note", code: "page_note_embed_expired", text: "Embedded data expired; long-press to save again" });
                return false;
            }
            var name = suggestedName || "";
            if ((isBigImg || isBigMedia) && !name) {
                name = dataSuggestedName(actual, "");
            }
            var ok = detachedDownload(actual, name);
            if (isBigImg && ok)
                pendingBigData = "";
            if (isBigMedia && ok)
                pendingBigMedia = "";
            return ok;
        },
        saveBlob: saveBlobInternal
    };
})();
