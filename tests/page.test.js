"use strict";

var assert = require("assert");
var fs = require("fs");
var path = require("path");
var vm = require("vm");

var source = fs.readFileSync(
    path.join(__dirname, "..", "app", "native", "assets", "page.js"),
    "utf8"
);

function createEnv(envOpts) {
    envOpts = envOpts || {};
    var events = [];
    var listeners = {};
    var timers = [];
    var nextTimerId = 1;
    var detachedClicks = [];
    var ioCallbacks = [];
    var moCallbacks = [];
    var observed = [];
    var fullscreenElement = null;
    var elementsAtPoint = [];
    var allElements = [];
    var fetchImpl = function () { return Promise.reject(new Error("no fetch")); };

    function addListener(type, fn) {
        if (!listeners[type]) listeners[type] = [];
        listeners[type].push(fn);
    }
    function dispatch(type, ev) {
        var list = listeners[type] || [];
        for (var i = 0; i < list.length; i++) list[i](ev);
    }

    function makeEl(tag, opts) {
        opts = opts || {};
        var attrs = Object.assign({}, opts.attrs || {});
        var el = {
            nodeType: 1,
            tagName: tag.toUpperCase(),
            parentElement: opts.parentElement || null,
            shadowRoot: opts.shadowRoot || null,
            contentDocument: opts.contentDocument || null,
            isConnected: opts.isConnected !== undefined ? opts.isConnected : true,
            href: opts.href || "",
            target: opts.target || "",
            src: opts.src || "",
            currentSrc: opts.currentSrc || "",
            poster: opts.poster || "",
            innerText: opts.innerText || "",
            muted: !!opts.muted,
            autoplay: !!opts.autoplay,
            paused: opts.paused !== undefined ? opts.paused : true,
            ended: false,
            complete: opts.complete !== undefined ? opts.complete : true,
            naturalWidth: opts.naturalWidth || 0,
            naturalHeight: opts.naturalHeight || 0,
            type: opts.type || "",
            style: { setProperty: function () {} },
            _bg: opts.bg || "none",
            _rect: opts.rect || { width: 100, height: 100 },
            _children: opts.children || [],
            pauseCalled: 0,
            playCalled: 0,
            getAttribute: function (k) {
                return Object.prototype.hasOwnProperty.call(attrs, k) ? attrs[k] : null;
            },
            hasAttribute: function (k) {
                return Object.prototype.hasOwnProperty.call(attrs, k);
            },
            getBoundingClientRect: function () { return this._rect; },
            matches: function (sel) {
                var parts = sel.split(",");
                for (var i = 0; i < parts.length; i++) {
                    var s = parts[i].trim().toLowerCase();
                    if (s === "a[href]" && this.tagName === "A" && this.href) return true;
                    if (s === this.tagName.toLowerCase()) return true;
                }
                return false;
            },
            querySelector: function (sel) {
                var list = this.querySelectorAll(sel);
                return list.length ? list[0] : null;
            },
            querySelectorAll: function (sel) {
                if (sel === "*") return this._children.slice();
                var out = [];
                var want = sel.split(",").map(function (x) { return x.trim().toLowerCase(); });
                for (var i = 0; i < this._children.length; i++) {
                    var c = this._children[i];
                    var t = c.tagName.toLowerCase();
                    for (var j = 0; j < want.length; j++) {
                        if (want[j] === t || (want[j] === "source[src]" && t === "source" && c.getAttribute("src"))) {
                            out.push(c);
                            break;
                        }
                    }
                }
                return out;
            },
            pause: function () { this.paused = true; this.pauseCalled++; },
            play: function () { this.paused = false; this.playCalled++; return Promise.resolve(); }
        };
        if (opts.rootHost) {
            el.getRootNode = function () { return { host: opts.rootHost }; };
        }
        return el;
    }

    function HTMLAnchorElement() {}
    HTMLAnchorElement.prototype.click = function () {
        detachedClicks.push({
            href: this.href,
            download: this.download,
            target: this.target,
            isConnected: this.isConnected
        });
    };

    function HTMLMediaElement() {}
    var origMediaPlay = function () { return Promise.resolve("native-play"); };
    HTMLMediaElement.prototype.play = origMediaPlay;

    var doc = {
        readyState: envOpts.readyState || "loading",
        documentElement: envOpts.xmlRoot ? { nodeType: 1, tagName: "rss" } : makeEl("html"),
        body: envOpts.xmlRoot ? null : makeEl("body"),
        activeElement: null,
        addEventListener: addListener,
        elementsFromPoint: function () { return elementsAtPoint.slice(); },
        querySelector: function (sel) {
            var list = doc.querySelectorAll(sel);
            return list.length ? list[0] : null;
        },
        querySelectorAll: function (sel) {
            if (sel === "*") return allElements.slice();
            var want = sel.split(",").map(function (x) { return x.trim().toLowerCase(); });
            return allElements.filter(function (el) {
                return want.indexOf(el.tagName.toLowerCase()) !== -1;
            });
        },
        createElement: function (tag) {
            if (tag === "a") {
                var a = Object.create(HTMLAnchorElement.prototype);
                a.tagName = "A";
                a.isConnected = false;
                a.href = "";
                a.download = "";
                a.target = "";
                a.hasAttribute = function (k) { return k === "download" && this.download !== undefined; };
                return a;
            }
            if (tag === "canvas") {
                return {
                    width: 0,
                    height: 0,
                    getContext: function () { return { drawImage: function () {} }; },
                    toBlob: function (cb) { cb({ size: 42 }); }
                };
            }
            return makeEl(tag);
        },
        exitFullscreen: function () {
            fullscreenElement = null;
            return Promise.resolve();
        }
    };
    Object.defineProperty(doc, "fullscreenElement", {
        get: function () { return fullscreenElement; }
    });

    var sandbox = {
        URL: Object.assign(URL, {
            createObjectURL: function () { return "blob:https://example.com/rescued"; },
            revokeObjectURL: function () {}
        }),
        location: { href: "https://example.com/page" },
        document: doc,
        HTMLAnchorElement: HTMLAnchorElement,
        HTMLMediaElement: HTMLMediaElement,
        IntersectionObserver: function (cb) {
            ioCallbacks.push(cb);
            this.observe = function (el) { observed.push(el); };
        },
        MutationObserver: function (cb) {
            moCallbacks.push(cb);
            this.observe = function () {};
        },
        getComputedStyle: function (el) { return { backgroundImage: el._bg || "none" }; },
        setTimeout: function (fn, ms) {
            var id = nextTimerId++;
            timers.push({ id: id, fn: fn, ms: ms, cleared: false });
            return id;
        },
        clearTimeout: function (id) {
            for (var i = 0; i < timers.length; i++) {
                if (timers[i].id === id) timers[i].cleared = true;
            }
        },
        Date: Date,
        Promise: Promise,
        WeakSet: WeakSet,
        fetch: function (u) { return fetchImpl(u); },
        __bbEvent: function (payload) { events.push(JSON.parse(payload)); }
    };
    sandbox.window = sandbox;
    sandbox.window.top = sandbox;
    vm.createContext(sandbox);
    vm.runInContext(source, sandbox);

    return {
        sandbox: sandbox,
        doc: doc,
        events: events,
        detachedClicks: detachedClicks,
        ioCallbacks: ioCallbacks,
        moCallbacks: moCallbacks,
        observed: observed,
        makeEl: makeEl,
        dispatch: dispatch,
        setFullscreen: function (el) { fullscreenElement = el; },
        setElementsAtPoint: function (list) { elementsAtPoint = list; },
        setAllElements: function (list) {
            allElements = list;
            doc.documentElement._children = list.slice();
        },
        setFetch: function (fn) { fetchImpl = fn; },
        origMediaPlay: origMediaPlay,
        flushTimers: function (minMs) {
            var copy = timers.slice();
            timers = [];
            for (var i = 0; i < copy.length; i++) {
                if (!copy[i].cleared && (minMs === undefined || copy[i].ms <= minMs))
                    copy[i].fn();
                else if (!copy[i].cleared)
                    timers.push(copy[i]);
            }
        }
    };
}

// 1. HTMLMediaElement.prototype.play is NOT hijacked (standard playback/playlists/muted GIFs intact).
(function testNoMediaHijack() {
    var env = createEnv();
    assert.strictEqual(env.sandbox.HTMLMediaElement.prototype.play, env.origMediaPlay);
})();

// 2. Offscreen muted autoplay video pauses & resumes via IntersectionObserver without fighting user pause.
(function testMutedAutoplayObserver() {
    var env = createEnv();
    var mutedGif = env.makeEl("video", { muted: true, autoplay: true, paused: false });
    var unmutedVid = env.makeEl("video", { muted: false, autoplay: true, paused: false });
    env.setAllElements([mutedGif, unmutedVid]);
    env.dispatch("DOMContentLoaded", {});
    assert.strictEqual(env.observed.length, 2);

    var io = env.ioCallbacks[0];
    io([{ target: mutedGif, isIntersecting: false }, { target: unmutedVid, isIntersecting: false }]);
    assert.strictEqual(mutedGif.paused, true);
    assert.strictEqual(unmutedVid.paused, false);

    io([{ target: mutedGif, isIntersecting: true }]);
    assert.strictEqual(mutedGif.paused, false);
    assert.strictEqual(mutedGif.playCalled, 1);

    // User-paused video must NOT be auto-resumed when scrolling into view.
    mutedGif.paused = true;
    io([{ target: mutedGif, isIntersecting: true }]);
    assert.strictEqual(mutedGif.paused, true);
})();

// 3. Long-press detects overlay-covered <img>, layered CSS bg >= 48px, ignores empty src="" and tiny bg sprite.
(function testLongPressTargets() {
    var env = createEnv();
    var overlay = env.makeEl("div");
    var hiddenImg = env.makeEl("img", {
        currentSrc: "https://cdn.example.com/photo.avif",
        attrs: { src: "https://cdn.example.com/photo.avif" }
    });
    env.setElementsAtPoint([overlay, hiddenImg]);

    env.dispatch("touchstart", { touches: [{ clientX: 50, clientY: 50 }], target: overlay });
    env.flushTimers(600);
    var menu = env.events.filter(function (e) { return e.t === "menu"; })[0];
    assert.ok(menu);
    assert.strictEqual(menu.image, "https://cdn.example.com/photo.avif");

    // touchcancel MUST clear suppressClick (fixes swallowed next tap & blob download bug).
    env.dispatch("touchcancel", {});
    env.flushTimers(200);
    var prevented = false;
    env.dispatch("click", {
        target: overlay,
        preventDefault: function () { prevented = true; },
        stopPropagation: function () {}
    });
    assert.strictEqual(prevented, false);

    // Layered CSS background-image >= 48px extracted; tiny 16px sprite ignored.
    env.events.length = 0;
    env.setElementsAtPoint([]);
    var bgCard = env.makeEl("div", {
        bg: 'linear-gradient(black, transparent), url("/img/card.webp")',
        rect: { width: 200, height: 150 }
    });
    env.dispatch("touchstart", { touches: [{ clientX: 10, clientY: 10 }], target: bgCard });
    env.flushTimers(600);
    menu = env.events.filter(function (e) { return e.t === "menu"; })[0];
    assert.ok(menu);
    assert.strictEqual(menu.image, "https://example.com/img/card.webp");

    env.events.length = 0;
    var tinyIcon = env.makeEl("span", {
        bg: 'url("/img/icon.png")',
        rect: { width: 16, height: 16 }
    });
    env.dispatch("touchstart", { touches: [{ clientX: 10, clientY: 10 }], target: tinyIcon });
    env.flushTimers(600);
    assert.strictEqual(env.events.filter(function (e) { return e.t === "menu"; }).length, 0);

    // Empty src="" img must NOT resolve to location.href.
    env.events.length = 0;
    var emptyImg = env.makeEl("img", { src: "https://example.com/page", attrs: { src: "" } });
    env.dispatch("touchstart", { touches: [{ clientX: 10, clientY: 10 }], target: emptyImg });
    env.flushTimers(600);
    assert.strictEqual(env.events.filter(function (e) { return e.t === "menu"; }).length, 0);
})();

// 4. Long-press on <video> under player overlay extracts preferred mp4 source & poster.
(function testLongPressVideoOverlay() {
    var env = createEnv();
    var s1 = env.makeEl("source", { src: "https://v.example.com/a.webm", attrs: { src: "/a.webm", type: "video/webm" } });
    var s2 = env.makeEl("source", { src: "https://v.example.com/a.mp4", attrs: { src: "/a.mp4", type: "video/mp4" } });
    var video = env.makeEl("video", {
        poster: "https://v.example.com/poster.jpg",
        attrs: { poster: "/poster.jpg" },
        children: [s1, s2]
    });
    var gestureLayer = env.makeEl("div");
    env.setElementsAtPoint([gestureLayer, video]);
    env.dispatch("touchstart", { touches: [{ clientX: 20, clientY: 20 }], target: gestureLayer });
    env.flushTimers(600);
    var menu = env.events.filter(function (e) { return e.t === "menu"; })[0];
    assert.ok(menu);
    assert.strictEqual(menu.media, "https://v.example.com/a.mp4");
    assert.strictEqual(menu.mediaKind, "video");
    assert.strictEqual(menu.image, "https://v.example.com/poster.jpg");
})();

// 5. Detached <a target="_blank">.click() and window.open for blob:/data:/https:.
(function testWindowOpenAndDetachedLinks() {
    var env = createEnv();
    var a = env.doc.createElement("a");
    a.href = "blob:https://example.com/1234";
    a.target = "_blank";
    a.download = "export.csv";
    a.click();
    assert.strictEqual(env.detachedClicks.length, 1);
    assert.strictEqual(env.detachedClicks[0].target, "_self");

    env.sandbox.window.open("data:text/plain;base64,SGk=");
    assert.strictEqual(env.detachedClicks.length, 2);
    assert.strictEqual(env.events.filter(function (e) { return e.t === "openNewTab"; }).length, 0);

    env.sandbox.window.open("https://example.com/next");
    var opened = env.events.filter(function (e) { return e.t === "openNewTab"; });
    assert.strictEqual(opened.length, 1);
    assert.strictEqual(opened[0].url, "https://example.com/next");
})();

// 6. Fullscreen sync extracts nested <video> URL and pauseMutedVideos/pauseAllMedia work.
(function testFullscreenAndPauseHelpers() {
    var env = createEnv();
    var vid = env.makeEl("video", {
        currentSrc: "https://cdn.example.com/clip.mp4",
        muted: true,
        paused: false
    });
    var aud = env.makeEl("audio", { muted: false, paused: false });
    var wrapper = env.makeEl("div", { children: [vid] });
    env.setAllElements([vid, aud]);
    env.setFullscreen(wrapper);
    env.dispatch("fullscreenchange", {});
    var fsEv = env.events.filter(function (e) { return e.t === "fullscreen"; })[0];
    assert.ok(fsEv);
    assert.strictEqual(fsEv.on, true);
    assert.strictEqual(fsEv.media, "https://cdn.example.com/clip.mp4");

    env.sandbox.__bb.pauseMutedVideos();
    assert.strictEqual(vid.paused, true);
    assert.strictEqual(aud.paused, false);

    env.sandbox.__bb.pauseAllMedia();
    assert.strictEqual(aud.paused, true);
})();

// 7. saveBlob downloads valid blob, rescues revoked <img> blob via canvas, and notifies for MSE blob.
(async function testSaveBlob() {
    var env = createEnv();
    env.setFetch(function () {
        return Promise.resolve({
            ok: true,
            headers: { get: function () { return "image/webp"; } }
        });
    });
    env.sandbox.__bb.saveBlob("blob:https://example.com/good", "");
    await Promise.resolve();
    await Promise.resolve();
    assert.strictEqual(env.detachedClicks.length, 1);
    assert.strictEqual(env.detachedClicks[0].download, "download.webp");

    // Revoked <img> blob rescued via canvas.toBlob
    var env2 = createEnv();
    var img = env2.makeEl("img", {
        currentSrc: "blob:https://example.com/revoked",
        complete: true,
        naturalWidth: 120,
        naturalHeight: 80
    });
    env2.setAllElements([img]);
    env2.setFetch(function () { return Promise.reject(new Error("revoked")); });
    env2.sandbox.__bb.saveBlob("blob:https://example.com/revoked", "");
    await new Promise(function (r) { setTimeout(r, 10); });
    assert.strictEqual(env2.detachedClicks.length, 1);
    assert.strictEqual(env2.detachedClicks[0].href, "blob:https://example.com/rescued");

    // MediaSource <video> blob gives honest toast
    var env3 = createEnv();
    env3.setFetch(function () { return Promise.reject(new Error("mse")); });
    env3.sandbox.__bb.saveBlob("blob:https://example.com/mse", "");
    await new Promise(function (r) { setTimeout(r, 10); });
    var notes = env3.events.filter(function (e) { return e.t === "note"; });
    assert.strictEqual(notes.length, 1);

    // 8. Non-HTML XML document (documentElement without .style) initializes window.__bb cleanly.
    var envXml = createEnv({ xmlRoot: true });
    assert.ok(envXml.sandbox.__bb);
    assert.strictEqual(typeof envXml.sandbox.__bb.find, "function");

    // 9. Already-loaded page (readyState === "complete") attaches MutationObserver immediately.
    var envLoaded = createEnv({ readyState: "complete" });
    assert.strictEqual(envLoaded.moCallbacks.length, 1);
    var dynVideo = envLoaded.makeEl("video", { muted: true, autoplay: true, paused: false });
    envLoaded.moCallbacks[0]([{ addedNodes: [dynVideo] }]);
    assert.strictEqual(envLoaded.observed.length, 1);

    // 10. Shadow DOM long-press & __bb_big_data__ round-trip + heap release.
    var envShadow = createEnv();
    var bigData = "data:image/png;base64," + "A".repeat(4 * 1024 * 1024 + 16);
    var shadowImg = envShadow.makeEl("img", { currentSrc: bigData });
    var hostLink = envShadow.makeEl("a", { href: "https://example.com/item", innerText: "Card" });
    shadowImg.getRootNode = function () { return { host: hostLink }; };
    envShadow.dispatch("touchstart", { touches: [{ clientX: 30, clientY: 30 }], target: shadowImg });
    envShadow.flushTimers(600);
    var sMenu = envShadow.events.filter(function (e) { return e.t === "menu"; })[0];
    assert.ok(sMenu);
    assert.strictEqual(sMenu.link, "https://example.com/item");
    assert.strictEqual(sMenu.image, "__bb_big_data__");
    assert.strictEqual(envShadow.sandbox.__bb.triggerDownload("__bb_big_data__", ""), true);
    assert.strictEqual(envShadow.detachedClicks.length, 1);
    assert.strictEqual(envShadow.detachedClicks[0].download, "image.png");
    // Second call after heap release must fail gracefully with a note.
    assert.strictEqual(envShadow.sandbox.__bb.triggerDownload("__bb_big_data__", ""), false);
    assert.strictEqual(envShadow.events.filter(function (e) { return e.t === "note"; }).length, 1);

    // 11. H1: mailto:/tel:/sms: click & window.open emit externalUri (respecting defaultPrevented).
    var envExt = createEnv();
    var mailLink = envExt.makeEl("a", { href: "mailto:hi@example.com" });
    var mailPrevented = false;
    envExt.dispatch("click", {
        target: mailLink,
        defaultPrevented: false,
        preventDefault: function () { mailPrevented = true; },
        stopPropagation: function () {}
    });
    assert.strictEqual(mailPrevented, true);
    var extEvs = envExt.events.filter(function (e) { return e.t === "externalUri"; });
    assert.strictEqual(extEvs.length, 1);
    assert.strictEqual(extEvs[0].url, "mailto:hi@example.com");

    envExt.dispatch("click", {
        target: mailLink,
        defaultPrevented: true,
        preventDefault: function () {},
        stopPropagation: function () {}
    });
    assert.strictEqual(envExt.events.filter(function (e) { return e.t === "externalUri"; }).length, 1);

    envExt.sandbox.window.open("tel:+8610086");
    envExt.sandbox.window.open("sms:10086");
    extEvs = envExt.events.filter(function (e) { return e.t === "externalUri"; });
    assert.strictEqual(extEvs.length, 3);
    assert.strictEqual(extEvs[1].url, "tel:+8610086");
    assert.strictEqual(extEvs[2].url, "sms:10086");

    // 12. H6: JS-started muted video without autoplay attr + Shadow DOM + same-origin iframe observed.
    var envVid = createEnv();
    var jsMutedVid = envVid.makeEl("video", { muted: true, autoplay: false, paused: false });
    var shadowVid = envVid.makeEl("video", { muted: true, autoplay: false, paused: false });
    var shadowHost = envVid.makeEl("div", {
        shadowRoot: envVid.makeEl("shadow", { children: [shadowVid] })
    });
    var iframeVid = envVid.makeEl("video", { muted: true, autoplay: false, paused: false });
    var iframeEl = envVid.makeEl("iframe", {
        contentDocument: envVid.makeEl("document", { children: [iframeVid] })
    });
    envVid.setAllElements([jsMutedVid, shadowHost, iframeEl]);
    envVid.dispatch("DOMContentLoaded", {});
    assert.strictEqual(envVid.observed.length, 3);
    envVid.ioCallbacks[0]([
        { target: jsMutedVid, isIntersecting: false },
        { target: shadowVid, isIntersecting: false }
    ]);
    assert.strictEqual(jsMutedVid.paused, true);
    assert.strictEqual(shadowVid.paused, true);
    envVid.ioCallbacks[0]([{ target: jsMutedVid, isIntersecting: true }]);
    assert.strictEqual(jsMutedVid.paused, false);

    // 13. H7: window.open("blob:...") routes via saveBlobInternal & window.open("data:...") names file by MIME.
    var envWin = createEnv();
    envWin.setFetch(function () {
        return Promise.resolve({
            ok: true,
            headers: { get: function () { return "application/pdf"; } }
        });
    });
    envWin.sandbox.window.open("data:image/png;base64,iVBORw0KGgo=");
    assert.strictEqual(envWin.detachedClicks.length, 1);
    assert.strictEqual(envWin.detachedClicks[0].download, "image.png");
    envWin.sandbox.window.open("blob:https://example.com/report");
    await Promise.resolve();
    await Promise.resolve();
    assert.strictEqual(envWin.detachedClicks.length, 2);
    assert.strictEqual(envWin.detachedClicks[1].download, "download.pdf");

    // 14. M1: lazy-loaded placeholder img falls back to data-src; whitespace src="   " ignored.
    var envLazy = createEnv();
    var lazyImg = envLazy.makeEl("img", {
        currentSrc: "data:image/gif;base64,R0lGODlhAQABAAD/ACwAAAAAAQABAAACADs=",
        attrs: {
            src: "data:image/gif;base64,R0lGODlhAQABAAD/ACwAAAAAAQABAAACADs=",
            "data-src": "https://cdn.example.com/real-photo.jpg"
        }
    });
    envLazy.dispatch("touchstart", { touches: [{ clientX: 15, clientY: 15 }], target: lazyImg });
    envLazy.flushTimers(600);
    var lazyMenu = envLazy.events.filter(function (e) { return e.t === "menu"; })[0];
    assert.ok(lazyMenu);
    assert.strictEqual(lazyMenu.image, "https://cdn.example.com/real-photo.jpg");

    envLazy.events.length = 0;
    var wsImg = envLazy.makeEl("img", { src: "https://example.com/page", attrs: { src: "   " } });
    envLazy.dispatch("touchstart", { touches: [{ clientX: 15, clientY: 15 }], target: wsImg });
    envLazy.flushTimers(600);
    assert.strictEqual(envLazy.events.filter(function (e) { return e.t === "menu"; }).length, 0);

    // 15. M2: large data: media & poster use independent sentinels without clobbering each other.
    var envBig = createEnv();
    var bigPoster = "data:image/png;base64," + "P".repeat(4 * 1024 * 1024 + 16);
    var bigAudio = "data:audio/mpeg;base64," + "M".repeat(4 * 1024 * 1024 + 16);
    var bigVid = envBig.makeEl("video", {
        currentSrc: bigAudio,
        poster: bigPoster,
        attrs: { poster: bigPoster }
    });
    envBig.dispatch("touchstart", { touches: [{ clientX: 25, clientY: 25 }], target: bigVid });
    envBig.flushTimers(600);
    var bigMenu = envBig.events.filter(function (e) { return e.t === "menu"; })[0];
    assert.ok(bigMenu);
    assert.strictEqual(bigMenu.image, "__bb_big_data__");
    assert.strictEqual(bigMenu.media, "__bb_big_media__");
    assert.strictEqual(envBig.sandbox.__bb.triggerDownload("__bb_big_media__", ""), true);
    assert.strictEqual(envBig.sandbox.__bb.triggerDownload("__bb_big_data__", ""), true);
    assert.strictEqual(envBig.detachedClicks.length, 2);
    assert.strictEqual(envBig.detachedClicks[0].download, "audio.mp3");
    assert.strictEqual(envBig.detachedClicks[1].download, "image.png");

    // 16. queryAllDeep checks root.shadowRoot & root.contentDocument directly (fullscreen custom player + dynamic shadow host).
    var envRootShadow = createEnv({ readyState: "complete" });
    var fsVid = envRootShadow.makeEl("video", {
        currentSrc: "https://cdn.example.com/custom-player.mp4",
        muted: true,
        paused: false
    });
    var playerHost = envRootShadow.makeEl("video-player", {
        shadowRoot: envRootShadow.makeEl("shadow", { children: [fsVid] })
    });
    envRootShadow.moCallbacks[0]([{ addedNodes: [playerHost] }]);
    assert.strictEqual(envRootShadow.observed.length, 1);
    envRootShadow.setFullscreen(playerHost);
    envRootShadow.dispatch("fullscreenchange", {});
    var customFs = envRootShadow.events.filter(function (e) { return e.t === "fullscreen"; })[0];
    assert.ok(customFs);
    assert.strictEqual(customFs.on, true);
    assert.strictEqual(customFs.media, "https://cdn.example.com/custom-player.mp4");

    console.log("page ok");
})().catch(function (err) {
    console.error(err);
    process.exit(1);
});
