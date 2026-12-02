function trimText(value) {
    return String(value || "").replace(/^\s+|\s+$/g, "");
}

var searchBase = "https://m.baidu.com/s?word=";

function setSearchBase(base) {
    if (base)
        searchBase = base;
}

function searchUrl(query) {
    return searchBase + encodeURIComponent(query);
}

function isIpv4(host) {
    var parts = host.split(".");
    if (parts.length !== 4) {
        return false;
    }
    var i;
    for (i = 0; i < 4; i++) {
        if (!/^\d{1,3}$/.test(parts[i])) {
            return false;
        }
        var number = parseInt(parts[i], 10);
        if (number > 255) {
            return false;
        }
    }
    return true;
}

function classifyAddress(raw) {
    var text = trimText(raw);
    if (!text) {
        return { action: "empty" };
    }

    var absolute = text.match(/^([a-zA-Z][a-zA-Z0-9+.-]*):\/\//);
    if (absolute) {
        var name = absolute[1].toLowerCase();
        if (name === "http" || name === "https") {
            return { action: "navigate", url: name + text.slice(absolute[1].length) };
        }
        return { action: "search", url: searchUrl(text) };
    }
    var schemeOnly = text.match(/^([a-zA-Z][a-zA-Z0-9+.-]*):(.*)$/);
    if (schemeOnly && !/^\d/.test(schemeOnly[2])) {
        return { action: "search", url: searchUrl(text) };
    }

    if (/\s/.test(text)) {
        return { action: "search", url: searchUrl(text) };
    }

    var cut = text.search(/[\/?#]/);
    var hostport = cut === -1 ? text : text.slice(0, cut);
    var rest = cut === -1 ? "" : text.slice(cut);
    var colon = hostport.lastIndexOf(":");
    var host = hostport;
    if (colon !== -1 && /^\d+$/.test(hostport.slice(colon + 1))) {
        host = hostport.slice(0, colon);
    }

    if (isIpv4(host) || host.toLowerCase() === "localhost") {
        return { action: "navigate", url: "http://" + hostport + rest };
    }

    var labels = host.split(".");
    var tld = labels[labels.length - 1];
    if (/^[a-zA-Z0-9.-]+$/.test(host) && host.indexOf(".") !== -1 && /^[a-zA-Z]{2,}$/.test(tld)) {
        return { action: "navigate", url: "https://" + text };
    }

    return { action: "search", url: searchUrl(text) };
}

function displayHost(url) {
    var text = String(url || "");
    var match = text.match(/^https?:\/\/([^\/?#]+)/i);
    if (!match) {
        return "";
    }
    return match[1];
}
