"use strict";

var assert = require("assert");
var fs = require("fs");
var path = require("path");
var vm = require("vm");

var source = fs.readFileSync(
    path.join(__dirname, "..", "app", "native", "assets", "address.js"),
    "utf8"
);
var sandbox = { encodeURIComponent: encodeURIComponent };
vm.createContext(sandbox);
vm.runInContext(source, sandbox);

function classify(raw) {
    return sandbox.classifyAddress(raw);
}

function same(actual, expected) {
    assert.strictEqual(actual.action, expected.action);
    assert.strictEqual(actual.url, expected.url);
}

same(classify(""), { action: "empty" });
same(classify("   "), { action: "empty" });

same(classify("https://example.com/a"), {
    action: "navigate",
    url: "https://example.com/a"
});
same(classify("  HTTP://Example.com/B  "), {
    action: "navigate",
    url: "http://Example.com/B"
});

same(classify("example.com"), {
    action: "navigate",
    url: "https://example.com"
});
same(classify("example.com/path?q=1"), {
    action: "navigate",
    url: "https://example.com/path?q=1"
});

same(classify("192.168.1.20"), {
    action: "navigate",
    url: "http://192.168.1.20"
});
same(classify("127.0.0.1:8766/settings.json"), {
    action: "navigate",
    url: "http://127.0.0.1:8766/settings.json"
});
assert.strictEqual(classify("999.1.1.1").action, "search");

same(classify("localhost"), {
    action: "navigate",
    url: "http://localhost"
});
same(classify("localhost:8765/"), {
    action: "navigate",
    url: "http://localhost:8765/"
});

assert.strictEqual(classify("javascript:alert(1)").action, "search");
assert.strictEqual(classify("file:///etc/passwd").action, "search");
assert.strictEqual(classify("app://go").action, "search");

var weather = classify("上海天气");
assert.strictEqual(weather.action, "search");
assert.strictEqual(
    weather.url,
    "https://m.baidu.com/s?word=" + encodeURIComponent("上海天气")
);
assert.strictEqual(classify("blackberry 10").action, "search");
sandbox.setSearchBase("https://www.bing.com/search?q=");
assert.strictEqual(
    classify("上海天气").url,
    "https://www.bing.com/search?q=" + encodeURIComponent("上海天气")
);
sandbox.setSearchBase("https://www.google.com/search?q=");
assert.strictEqual(
    classify("BB10 Chromium").url,
    "https://www.google.com/search?q=" + encodeURIComponent("BB10 Chromium")
);
sandbox.setSearchBase("https://m.baidu.com/s?word=");
same(classify("qianshou.octoooo.com"), {
    action: "navigate",
    url: "https://qianshou.octoooo.com"
});
same(classify("example.com?a=1"), {
    action: "navigate",
    url: "https://example.com?a=1"
});
same(classify("example.com#top"), {
    action: "navigate",
    url: "https://example.com#top"
});
same(classify("qianshou.octoooo.com/docs?tab=1#s"), {
    action: "navigate",
    url: "https://qianshou.octoooo.com/docs?tab=1#s"
});

assert.strictEqual(sandbox.displayHost("https://example.com/a?b=1"), "example.com");
assert.strictEqual(sandbox.displayHost("http://127.0.0.1:8766/x"), "127.0.0.1:8766");
assert.strictEqual(sandbox.displayHost(""), "");
assert.strictEqual(sandbox.displayHost("about:blank"), "");

console.log("address ok");
