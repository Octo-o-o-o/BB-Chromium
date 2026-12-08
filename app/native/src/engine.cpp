#include "engine.h"

#include "devtools.h"
#include "i18n.h"

#include <bb/cascades/Application>
#include <bb/cascades/ThemeSupport>
#include <bb/cascades/VisualStyle>
#include <bb/cascades/Window>
#include <bb/cascades/pickers/FilePicker>
#include <bb/cascades/pickers/FilePickerMode>
#include <bb/cascades/pickers/FileType>
#include <bb/data/JsonDataAccess>
#include <bb/device/DisplayInfo>
#include <bb/system/Clipboard>
#include <bb/system/InvokeManager>
#include <bb/system/InvokeReplyError>
#include <bb/system/InvokeRequest>
#include <bb/system/InvokeTarget>
#include <bb/system/InvokeTargetReply>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcessEnvironment>
#include <QRegExp>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QtCore/qmath.h>
#include <QtEndian>
#include <QtGlobal>
#include <cstdio>

namespace {

const char kWindowId[] = "jianlanPage";
const char kBinding[] = "__bbEvent";
const char kSharedDownloads[] = "/accounts/1000/shared/downloads";
const char kSharedMisc[] = "/accounts/1000/shared/misc";
const qint64 kMaxLogBytes = 512 * 1024;

const double kGlideMs = 240.0;
const qint64 kStillMs = 80;
const qint64 kSwipeGapMs = 100;
const double kMinGlide = 0.05;

struct SearchDef {
    const char *id;
    const char *label;
    const char *base;
};

const SearchDef kSearches[] = {
    {"baidu",  "search_baidu", "https://m.baidu.com/s?word="},
    {"bing",   "search_bing",  "https://www.bing.com/search?q="},
    {"google", "Google",       "https://www.google.com/search?q="},
    {"sogou",  "search_sogou", "https://m.sogou.com/web/searchList.jsp?keyword="},
    {"duck",   "DuckDuckGo",   "https://html.duckduckgo.com/html/?q="},
};
const int kSearchCount = int(sizeof(kSearches) / sizeof(kSearches[0]));

int searchIndex(const QString &id) {
    for (int i = 0; i < kSearchCount; ++i) {
        if (id == QLatin1String(kSearches[i].id))
            return i;
    }
    return 0;
}

QString libraryPath() {
    const QString dir = QDir::homePath() + "/bbchromium";
    QDir().mkpath(dir);
    return dir + "/library.json";
}

QString jsQuote(const QString &s) {
    QString out = s;
    out.replace('\\', "\\\\")
       .replace('"', "\\\"")
       .replace('\n', "\\n")
       .replace('\r', "\\r")
       .replace(QChar(0x0000), "\\u0000")
       .replace(QChar(0x2028), "\\u2028")
       .replace(QChar(0x2029), "\\u2029");
    return '"' + out + '"';
}

QString socketPath(const QString &ws) {
    const int mark = ws.indexOf("://");
    const int slash = ws.indexOf('/', mark < 0 ? 0 : mark + 3);
    return slash < 0 ? QString() : ws.mid(slash);
}

QString stripPathPrefix(const QString &raw) {
    const int slash = qMax(raw.lastIndexOf('/'), raw.lastIndexOf('\\'));
    return (slash >= 0) ? raw.mid(slash + 1) : raw;
}

QString sanitizeFileName(const QString &raw) {
    QString name = stripPathPrefix(raw);
    name.replace(QRegExp("[/\\\\:*?\"<>|\\x00-\\x1f]"), "_");
    name = name.trimmed();
    while (name.startsWith('.') || name.startsWith(' '))
        name.remove(0, 1);
    while (name.endsWith('.') || name.endsWith(' '))
        name.chop(1);
    return name.isEmpty() ? QString("download") : name;
}

bool isPlausibleExtension(const QString &ext) {
    if (ext.isEmpty() || ext.size() > 16)
        return false;
    for (int i = 0; i < ext.size(); ++i) {
        const ushort ch = ext.at(i).unicode();
        const bool alnum = (ch >= 'a' && ch <= 'z')
            || (ch >= 'A' && ch <= 'Z')
            || (ch >= '0' && ch <= '9');
        if (!alnum)
            return false;
    }
    return true;
}

QString truncateUtf8Safe(const QString &text, int maxBytes) {
    if (maxBytes <= 0)
        return QString();
    if (text.toUtf8().size() <= maxBytes)
        return text;
    QString out;
    int bytes = 0;
    for (int i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        int unitLen = 1;
        int charBytes = 1;
        const ushort u = c.unicode();
        if (c.isHighSurrogate() && i + 1 < text.size() && text.at(i + 1).isLowSurrogate()) {
            unitLen = 2;
            charBytes = 4;
        } else if (u < 0x80) {
            charBytes = 1;
        } else if (u < 0x800) {
            charBytes = 2;
        } else {
            charBytes = 3;
        }
        if (bytes + charBytes > maxBytes)
            break;
        out.append(c);
        if (unitLen == 2) {
            out.append(text.at(i + 1));
            ++i;
        }
        bytes += charBytes;
    }
    while (out.endsWith('.') || out.endsWith(' '))
        out.chop(1);
    return out;
}

QString nameFromUrl(const QUrl &url) {
    return sanitizeFileName(url.path());
}

QString headerValue(const QVariantMap &headers, const QString &nameLower) {
    for (QVariantMap::const_iterator it = headers.begin(); it != headers.end(); ++it) {
        if (it.key().toLower() == nameLower)
            return it.value().toString();
    }
    return QString();
}

QString extFromMime(const QString &rawMime) {
    const QString ct = rawMime.section(';', 0, 0).trimmed().toLower();
    if (ct == "image/jpeg" || ct == "image/jpg") return QString("jpg");
    if (ct == "image/png" || ct == "image/apng") return QString("png");
    if (ct == "image/gif") return QString("gif");
    if (ct == "image/webp") return QString("webp");
    if (ct == "image/avif") return QString("avif");
    if (ct == "image/svg+xml") return QString("svg");
    if (ct == "image/bmp" || ct == "image/x-ms-bmp") return QString("bmp");
    if (ct == "image/x-icon" || ct == "image/vnd.microsoft.icon") return QString("ico");
    if (ct == "image/tiff") return QString("tif");
    if (ct == "image/heic") return QString("heic");
    if (ct == "image/heif") return QString("heif");
    if (ct == "audio/mpeg" || ct == "audio/mp3") return QString("mp3");
    if (ct == "audio/mp4" || ct == "audio/x-m4a" || ct == "audio/m4a") return QString("m4a");
    if (ct == "audio/aac" || ct == "audio/aacp" || ct == "audio/x-aac") return QString("aac");
    if (ct == "audio/ogg") return QString("ogg");
    if (ct == "audio/opus") return QString("opus");
    if (ct == "audio/flac" || ct == "audio/x-flac") return QString("flac");
    if (ct == "audio/wav" || ct == "audio/x-wav" || ct == "audio/wave") return QString("wav");
    if (ct == "audio/webm") return QString("webm");
    if (ct == "audio/amr") return QString("amr");
    if (ct == "video/mp4") return QString("mp4");
    if (ct == "video/webm") return QString("webm");
    if (ct == "video/ogg") return QString("ogv");
    if (ct == "video/quicktime") return QString("mov");
    if (ct == "video/x-matroska") return QString("mkv");
    if (ct == "video/x-msvideo") return QString("avi");
    if (ct == "video/3gpp") return QString("3gp");
    if (ct == "video/mp2t") return QString("ts");
    if (ct == "application/pdf") return QString("pdf");
    if (ct == "application/zip" || ct == "application/x-zip-compressed") return QString("zip");
    if (ct == "application/gzip" || ct == "application/x-gzip") return QString("gz");
    if (ct == "application/x-tar") return QString("tar");
    if (ct == "application/x-7z-compressed") return QString("7z");
    if (ct == "application/vnd.rar" || ct == "application/x-rar-compressed") return QString("rar");
    if (ct == "application/vnd.android.package-archive") return QString("apk");
    if (ct == "text/plain") return QString("txt");
    if (ct == "text/html") return QString("html");
    if (ct == "text/csv") return QString("csv");
    if (ct == "application/json") return QString("json");
    if (ct == "application/epub+zip") return QString("epub");
    if (ct == "application/msword") return QString("doc");
    if (ct == "application/vnd.openxmlformats-officedocument.wordprocessingml.document") return QString("docx");
    if (ct == "application/vnd.ms-excel") return QString("xls");
    if (ct == "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet") return QString("xlsx");
    if (ct == "application/vnd.ms-powerpoint") return QString("ppt");
    if (ct == "application/vnd.openxmlformats-officedocument.presentationml.presentation") return QString("pptx");
    return QString();
}

QString canonicalMimeForExtension(const QString &extRaw) {
    const QString ext = extRaw.toLower();
    if (ext == "jpg" || ext == "jpeg") return QString("image/jpeg");
    if (ext == "png" || ext == "apng") return QString("image/png");
    if (ext == "gif") return QString("image/gif");
    if (ext == "webp") return QString("image/webp");
    if (ext == "bmp") return QString("image/bmp");
    if (ext == "svg") return QString("image/svg+xml");
    if (ext == "ico") return QString("image/x-icon");
    if (ext == "mp3") return QString("audio/mpeg");
    if (ext == "m4a") return QString("audio/mp4");
    if (ext == "aac") return QString("audio/aac");
    if (ext == "ogg") return QString("audio/ogg");
    if (ext == "opus") return QString("audio/opus");
    if (ext == "flac") return QString("audio/flac");
    if (ext == "wav") return QString("audio/wav");
    if (ext == "amr") return QString("audio/amr");
    if (ext == "mp4" || ext == "m4v") return QString("video/mp4");
    if (ext == "3gp") return QString("video/3gpp");
    if (ext == "mov") return QString("video/quicktime");
    if (ext == "mkv") return QString("video/x-matroska");
    if (ext == "webm") return QString("video/webm");
    if (ext == "avi") return QString("video/x-msvideo");
    if (ext == "m3u8") return QString("application/vnd.apple.mpegurl");
    if (ext == "ts") return QString("video/mp2t");
    if (ext == "pdf") return QString("application/pdf");
    if (ext == "txt") return QString("text/plain");
    if (ext == "html" || ext == "htm") return QString("text/html");
    if (ext == "doc") return QString("application/msword");
    if (ext == "docx") return QString("application/vnd.openxmlformats-officedocument.wordprocessingml.document");
    if (ext == "xls") return QString("application/vnd.ms-excel");
    if (ext == "xlsx") return QString("application/vnd.openxmlformats-officedocument.spreadsheetml.sheet");
    if (ext == "ppt") return QString("application/vnd.ms-powerpoint");
    if (ext == "pptx") return QString("application/vnd.openxmlformats-officedocument.presentationml.presentation");
    if (ext == "zip") return QString("application/zip");
    if (ext == "apk") return QString("application/vnd.android.package-archive");
    return QString();
}

bool isDynamicScriptExt(const QString &extRaw) {
    const QString ext = extRaw.toLower();
    return ext == "php" || ext == "asp" || ext == "aspx" || ext == "jsp"
        || ext == "cgi" || ext == "do" || ext == "action" || ext == "ashx" || ext == "cfm";
}

bool isKnownMediaOrDocExt(const QString &extRaw) {
    const QString ext = extRaw.toLower();
    if (!canonicalMimeForExtension(ext).isEmpty())
        return true;
    return ext == "avif" || ext == "ogv" || ext == "ts" || ext == "7z" || ext == "rar"
        || ext == "gz" || ext == "tar" || ext == "bar" || ext == "epub"
        || ext == "json" || ext == "csv" || ext == "tif" || ext == "tiff";
}

int hexNibble(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

QByteArray percentDecodeStrict(const QByteArray &raw) {
    QByteArray out;
    out.reserve(raw.size());
    const int n = raw.size();
    for (int i = 0; i < n; ++i) {
        if (raw.at(i) == '%' && i + 2 < n) {
            const int hi = hexNibble(raw.at(i + 1));
            const int lo = hexNibble(raw.at(i + 2));
            if (hi >= 0 && lo >= 0) {
                out.append(char((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.append(raw.at(i));
    }
    return out;
}

bool isExternalProtocolUri(const QString &uri) {
    return uri.startsWith(QLatin1String("mailto:"), Qt::CaseInsensitive)
        || uri.startsWith(QLatin1String("tel:"), Qt::CaseInsensitive)
        || uri.startsWith(QLatin1String("sms:"), Qt::CaseInsensitive);
}

QString decodeRfc5987Value(const QString &raw) {
    const int q1 = raw.indexOf('\'');
    const int q2 = (q1 >= 0) ? raw.indexOf('\'', q1 + 1) : -1;
    if (q1 < 0 || q2 < 0)
        return QString();
    const QString charset = raw.left(q1).trimmed().toLower();
    const QByteArray decoded = percentDecodeStrict(raw.mid(q2 + 1).toAscii());
    if (charset == "iso-8859-1" || charset == "latin1" || charset == "latin-1")
        return QString::fromLatin1(decoded);
    return QString::fromUtf8(decoded);
}

QString parseContentDispositionFilename(const QString &header) {
    if (header.isEmpty())
        return QString();
    QString starName;
    QString plainName;
    const int len = header.size();
    int i = 0;
    while (i < len && header.at(i) != ';')
        ++i;
    while (i < len) {
        while (i < len && (header.at(i) == ';' || header.at(i).isSpace()))
            ++i;
        if (i >= len)
            break;
        const int keyStart = i;
        while (i < len && header.at(i) != '=' && header.at(i) != ';')
            ++i;
        const QString key = header.mid(keyStart, i - keyStart).trimmed().toLower();
        if (i >= len || header.at(i) != '=')
            continue;
        ++i;
        while (i < len && header.at(i).isSpace())
            ++i;
        QString val;
        if (i < len && header.at(i) == '"') {
            ++i;
            while (i < len && header.at(i) != '"') {
                if (header.at(i) == '\\' && i + 1 < len)
                    ++i;
                val.append(header.at(i));
                ++i;
            }
            if (i < len && header.at(i) == '"')
                ++i;
            while (i < len && header.at(i) != ';')
                ++i;
        } else {
            const int valStart = i;
            while (i < len && header.at(i) != ';')
                ++i;
            val = header.mid(valStart, i - valStart).trimmed();
        }
        if (key == "filename*" && !val.isEmpty()) {
            const QString dec = decodeRfc5987Value(val);
            if (!dec.isEmpty())
                starName = dec;
        } else if (key == "filename" && !val.isEmpty()) {
            plainName = val;
        }
    }
    const QString chosen = !starName.isEmpty() ? starName : plainName;
    if (chosen.isEmpty())
        return QString();
    const QString cleaned = sanitizeFileName(chosen);
    return (cleaned == "download" && chosen.trimmed().toLower() != "download") ? QString() : cleaned;
}

bool dataUriHasBase64(const QByteArray &header) {
    const QList<QByteArray> parts = header.split(';');
    for (int i = 0; i < parts.size(); ++i) {
        if (parts.at(i).trimmed().toLower() == "base64")
            return true;
    }
    return false;
}

bool sameOriginUrls(const QString &a, const QString &b) {
    const QUrl ua(a);
    const QUrl ub(b);
    const QString sa = ua.scheme().toLower();
    const QString sb = ub.scheme().toLower();
    if ((sa != "http" && sa != "https") || sa != sb)
        return false;
    if (ua.host().isEmpty() || ua.host().toLower() != ub.host().toLower())
        return false;
    const int pa = ua.port(sa == "https" ? 443 : 80);
    const int pb = ub.port(sb == "https" ? 443 : 80);
    return pa == pb;
}

QVariantMap mobileUserAgent(const QString &acceptLang) {
    QVariantList brands;
    QVariantMap b1;
    b1.insert("brand", QString("Chromium"));
    b1.insert("version", QString("120"));
    brands << b1;
    QVariantMap b2;
    b2.insert("brand", QString("Not_A Brand"));
    b2.insert("version", QString("8"));
    brands << b2;

    QVariantMap hints;
    hints.insert("brands", brands);
    hints.insert("platform", QString("Android"));
    hints.insert("platformVersion", QString("10.0.0"));
    hints.insert("architecture", QString(""));
    hints.insert("model", QString(""));
    hints.insert("mobile", true);

    QVariantMap params;
    params.insert("userAgent",
                  QString("Mozilla/5.0 (Linux; Android 10; K) AppleWebKit/537.36 "
                          "(KHTML, like Gecko) Chrome/120.0.0.0 Mobile Safari/537.36"));
    params.insert("platform", QString("Linux armv7l"));
    params.insert("acceptLanguage", acceptLang);
    params.insert("userAgentMetadata", hints);
    return params;
}

QVariantMap desktopUserAgent(const QString &acceptLang) {
    QVariantList brands;
    QVariantMap b1;
    b1.insert("brand", QString("Chromium"));
    b1.insert("version", QString("120"));
    brands << b1;
    QVariantMap b2;
    b2.insert("brand", QString("Not_A Brand"));
    b2.insert("version", QString("8"));
    brands << b2;

    QVariantMap hints;
    hints.insert("brands", brands);
    hints.insert("platform", QString("Linux"));
    hints.insert("platformVersion", QString("6.0.0"));
    hints.insert("architecture", QString("x86"));
    hints.insert("model", QString(""));
    hints.insert("mobile", false);

    QVariantMap params;
    params.insert("userAgent",
                  QString("Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 "
                          "(KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36"));
    params.insert("platform", QString("Linux x86_64"));
    params.insert("acceptLanguage", acceptLang);
    params.insert("userAgentMetadata", hints);
    return params;
}

quint32 sum32(const QByteArray &data) {
    quint32 sum = 0;
    int index = 0;
    while (index + 4 <= data.size()) {
        sum += qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(data.constData() + index));
        index += 4;
    }
    if (index < data.size()) {
        quint32 last = 0;
        for (int byte = 0; index + byte < data.size(); ++byte)
            last |= quint32(uchar(data.at(index + byte))) << (24 - 8 * byte);
        sum += last;
    }
    return sum;
}

int tableOffset(const QByteArray &font, const char *tag, quint32 *length) {
    if (font.size() < 12)
        return -1;
    const int count = qFromBigEndian<quint16>(reinterpret_cast<const uchar *>(font.constData() + 4));
    for (int i = 0; i < count; ++i) {
        const int record = 12 + i * 16;
        if (record + 16 > font.size())
            return -1;
        if (qstrncmp(font.constData() + record, tag, 4) != 0)
            continue;
        const quint32 offset = qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(font.constData() + record + 8));
        *length = qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(font.constData() + record + 12));
        if (offset + *length > quint32(font.size()))
            return -1;
        return int(offset);
    }
    return -1;
}

void writeChecksum(QByteArray &font, const char *tag, quint32 checksum) {
    const int count = qFromBigEndian<quint16>(reinterpret_cast<const uchar *>(font.constData() + 4));
    for (int i = 0; i < count; ++i) {
        const int record = 12 + i * 16;
        if (qstrncmp(font.constData() + record, tag, 4) != 0)
            continue;
        qToBigEndian(checksum, reinterpret_cast<uchar *>(font.data() + record + 4));
        return;
    }
}

QByteArray utf16be(const QString &text) {
    QByteArray out;
    const ushort *units = text.utf16();
    for (int i = 0; units[i]; ++i) {
        out.append(char(units[i] >> 8));
        out.append(char(units[i] & 0xff));
    }
    return out;
}

bool renameFontFamily(QByteArray &font, const QString &family) {
    quint32 nameLength = 0;
    const int nameAt = tableOffset(font, "name", &nameLength);
    quint32 headLength = 0;
    const int headAt = tableOffset(font, "head", &headLength);
    if (nameAt < 0 || headAt < 0 || nameLength < 6)
        return false;
    const QByteArray desiredU16 = utf16be(family);
    const QByteArray desiredLat = family.toLatin1();
    const int count = qFromBigEndian<quint16>(reinterpret_cast<const uchar *>(font.constData() + nameAt + 2));
    const int storage = qFromBigEndian<quint16>(reinterpret_cast<const uchar *>(font.constData() + nameAt + 4));
    bool changed = false;
    for (int i = 0; i < count; ++i) {
        const int record = nameAt + 6 + i * 12;
        if (record + 12 > nameAt + int(nameLength))
            break;
        const int platform = qFromBigEndian<quint16>(reinterpret_cast<const uchar *>(font.constData() + record));
        const int nameId = qFromBigEndian<quint16>(reinterpret_cast<const uchar *>(font.constData() + record + 6));
        const int length = qFromBigEndian<quint16>(reinterpret_cast<const uchar *>(font.constData() + record + 8));
        const int offset = qFromBigEndian<quint16>(reinterpret_cast<const uchar *>(font.constData() + record + 10));
        if (nameId != 1 && nameId != 4 && nameId != 16)
            continue;
        const QByteArray &desired = (platform == 0 || platform == 3) ? desiredU16 : desiredLat;
        if (desired.size() > length)
            continue;
        const int at = nameAt + storage + offset;
        if (at + length > font.size())
            continue;
        memcpy(font.data() + at, desired.constData(), desired.size());
        qToBigEndian<quint16>(quint16(desired.size()), reinterpret_cast<uchar *>(font.data() + record + 8));
        changed = true;
    }
    if (!changed)
        return false;
    writeChecksum(font, "name", sum32(font.mid(nameAt, nameLength)));
    qToBigEndian<quint32>(0, reinterpret_cast<uchar *>(font.data() + headAt + 8));
    const quint32 adjustment = 0xB1B0AFBA - sum32(font);
    qToBigEndian(adjustment, reinterpret_cast<uchar *>(font.data() + headAt + 8));
    writeChecksum(font, "head", sum32(font.mid(headAt, headLength)));
    return true;
}

bool installPatchedFace(const QString &source, const QString &dest) {
    QFile input(source);
    if (!input.open(QIODevice::ReadOnly))
        return false;
    QByteArray font = input.readAll();
    input.close();
    if (!renameFontFamily(font, QLatin1String("sans-serif")))
        return false;
    QFile output(dest);
    if (!output.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return output.write(font) == font.size();
}

void trimLogFile(const QString &path) {
    QFile file(path);
    if (file.size() <= kMaxLogBytes || !file.open(QIODevice::ReadOnly))
        return;
    file.seek(file.size() - kMaxLogBytes / 2);
    const QByteArray tail = file.readAll();
    file.close();
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        file.write(tail);
}

void removeDirRecursively(const QString &dirPath) {
    QDir dir(dirPath);
    if (!dir.exists())
        return;
    const QFileInfoList entries = dir.entryInfoList(
        QDir::NoDotAndDotDot | QDir::AllEntries | QDir::Hidden | QDir::System);
    for (int i = 0; i < entries.size(); ++i) {
        const QFileInfo &info = entries.at(i);
        if (info.isDir() && !info.isSymLink())
            removeDirRecursively(info.absoluteFilePath());
        else
            QFile::remove(info.absoluteFilePath());
    }
    dir.rmdir(dirPath);
}

}  // namespace

Engine::Engine(bb::system::InvokeManager *invokeManager, I18n *i18n, QObject *parent)
    : QObject(parent),
      m_proxyHook(0),
      m_devtools(new DevTools(this)),
      m_downloadTools(new DevTools(this)),
      m_process(0),
      m_probeTimer(new QTimer(this)),
      m_progressTimer(new QTimer(this)),
      m_historyTimer(new QTimer(this)),
      m_titleTimer(new QTimer(this)),
      m_glideTimer(new QTimer(this)),
      m_downloadReadyTimer(new QTimer(this)),
      m_browserReconnectTimer(new QTimer(this)),
      m_invokeManager(invokeManager),
      m_i18n(i18n),
      m_view(0),
      m_state("idle"),
      m_viewWidth(720),
      m_viewHeight(624),
      m_progress(0.0),
      m_scrollVX(0.0),
      m_scrollVY(0.0),
      m_loading(false),
      m_desktop(false),
      m_nightMode(false),
      m_noImages(false),
      m_verifyCerts(true),
      m_zoom(100),
      m_pageEditing(false),
      m_fieldKind("text"),
      m_pageFullscreen(false),
      m_filePickerOpen(false),
      m_cardOpen(false),
      m_pendingFileNodeId(0),
      m_pendingFileMultiple(false),
      m_filePicker(0),
      m_attached(false),
      m_downloadReady(false),
      m_pendingInitialNav(false),
      m_restart(false),
      m_stopping(false),
      m_lastLoadFailed(false),
      m_captureFloor(true),
      m_floorNavigated(false),
      m_port(0),
      m_probes(0),
      m_historyIndex(-1),
      m_tabFloorEntryId(0),
      m_nextSaveId(1),
      m_nextTabId(1),
      m_searchEngine(i18n ? i18n->meta("default_search_engine", "google") : QString("google")),
      m_activeTab(0) {
    qsrand(uint(QDateTime::currentMSecsSinceEpoch() & 0xffffffff));

    bb::device::DisplayInfo display;
    const QSize pixelSize = display.pixelSize();
    if (pixelSize.width() >= 200 && pixelSize.height() >= 200) {
        m_viewWidth = pixelSize.width();
        m_viewHeight = qMax(240, pixelSize.height() - 96);
    }

    QFileInfo sharedDl(kSharedDownloads);
    m_downloadFolder = (sharedDl.isDir() && sharedDl.isWritable())
        ? QString::fromLatin1(kSharedDownloads)
        : QDir::homePath() + "/downloads";
    QDir().mkpath(m_downloadFolder);

    QFile scriptFile(QCoreApplication::applicationDirPath() + "/assets/page.js");
    if (scriptFile.open(QIODevice::ReadOnly))
        m_pageScript = QString::fromUtf8(scriptFile.readAll());

    m_probeTimer->setInterval(350);
    connect(m_probeTimer, SIGNAL(timeout()), this, SLOT(probe()));

    m_progressTimer->setInterval(260);
    connect(m_progressTimer, SIGNAL(timeout()), this, SLOT(creepProgress()));

    m_historyTimer->setSingleShot(true);
    m_historyTimer->setInterval(150);
    connect(m_historyTimer, SIGNAL(timeout()), this, SLOT(refreshHistory()));

    m_titleTimer->setSingleShot(true);
    m_titleTimer->setInterval(300);
    connect(m_titleTimer, SIGNAL(timeout()), this, SLOT(refreshTitle()));

    m_glideTimer->setInterval(16);
    connect(m_glideTimer, SIGNAL(timeout()), this, SLOT(glide()));

    m_downloadReadyTimer->setSingleShot(true);
    m_downloadReadyTimer->setInterval(1500);
    connect(m_downloadReadyTimer, SIGNAL(timeout()), this, SLOT(downloadReadyTimeout()));

    m_browserReconnectTimer->setSingleShot(true);
    m_browserReconnectTimer->setInterval(800);
    connect(m_browserReconnectTimer, SIGNAL(timeout()), this, SLOT(reconnectBrowserTools()));

    if (m_invokeManager) {
        connect(m_invokeManager, SIGNAL(childCardDone(bb::system::CardDoneMessage)),
                this, SLOT(onChildCardDone(bb::system::CardDoneMessage)));
    }

    bb::cascades::Application *app = bb::cascades::Application::instance();
    if (app) {
        connect(app, SIGNAL(thumbnail()), this, SLOT(appHidden()));
        connect(app, SIGNAL(invisible()), this, SLOT(appHidden()));
    }

    connect(m_devtools, SIGNAL(targetsListed(QVariantList)), this, SLOT(targetsListed(QVariantList)));
    connect(m_devtools, SIGNAL(versionFetched(QVariantMap)), this, SLOT(versionFetched(QVariantMap)));
    connect(m_devtools, SIGNAL(targetsFailed()), this, SLOT(targetsFailed()));
    connect(m_devtools, SIGNAL(attached()), this, SLOT(attached()));
    connect(m_devtools, SIGNAL(detached()), this, SLOT(detached()));
    connect(m_devtools, SIGNAL(replied(int,QString,QVariantMap)),
            this, SLOT(replied(int,QString,QVariantMap)));
    connect(m_devtools, SIGNAL(failed(int,QString,QString)),
            this, SLOT(callFailed(int,QString,QString)));
    connect(m_devtools, SIGNAL(eventReceived(QString,QVariantMap)),
            this, SLOT(protocolEvent(QString,QVariantMap)));

    connect(m_downloadTools, SIGNAL(versionFetched(QVariantMap)),
            this, SLOT(browserVersionFetched(QVariantMap)));
    connect(m_downloadTools, SIGNAL(targetsFailed()), this, SLOT(browserDetached()));
    connect(m_downloadTools, SIGNAL(attached()), this, SLOT(browserAttached()));
    connect(m_downloadTools, SIGNAL(detached()), this, SLOT(browserDetached()));
    connect(m_downloadTools, SIGNAL(eventReceived(QString,QVariantMap)),
            this, SLOT(downloadEvent(QString,QVariantMap)));
    connect(m_downloadTools, SIGNAL(replied(int,QString,QVariantMap)),
            this, SLOT(browserReplied(int,QString,QVariantMap)));
    connect(m_downloadTools, SIGNAL(failed(int,QString,QString)),
            this, SLOT(browserCallFailed(int,QString,QString)));

    loadLibrary();
    applyTheme();

    QVariantMap firstTab;
    firstTab.insert("id", m_nextTabId++);
    firstTab.insert("title", trKey("home_tab_title"));
    firstTab.insert("url", QString());
    firstTab.insert("isHome", true);
    m_tabs.append(firstTab);
    m_activeTab = 0;
    if (m_i18n)
        connect(m_i18n, SIGNAL(languageChanged()), this, SLOT(onLanguageChanged()));
}

Engine::~Engine() {
    for (QMap<QString, QFile*>::iterator it = m_saveFiles.begin(); it != m_saveFiles.end(); ++it) {
        if (it.value()) {
            it.value()->close();
            delete it.value();
        }
    }
    m_saveFiles.clear();
    if (m_process && m_process->state() != QProcess::NotRunning) {
        m_process->disconnect(this);
        bb::cascades::Application *app = bb::cascades::Application::instance();
        bool closed = false;
        if (m_devtools->call("Page.close") >= 0) {
            m_devtools->flush();
            for (int i = 0; i < 3 && !closed; ++i) {
                if (app)
                    app->extendTerminationTimeout();
                closed = m_process->waitForFinished(1000);
            }
        }
        if (!closed) {
            if (app)
                app->extendTerminationTimeout();
            m_process->terminate();
            if (!m_process->waitForFinished(500))
                m_process->kill();
        }
    }
}

QString Engine::windowId() const {
    return QLatin1String(kWindowId);
}

int Engine::currentEntryId() const {
    if (m_historyIndex >= 0 && m_historyIndex < m_entries.size())
        return m_entries.at(m_historyIndex).toMap().value("id").toInt();
    return 0;
}

void Engine::resetTabHistoryFloor() {
    m_captureFloor = true;
    m_floorNavigated = false;
    emit historyChanged();
}

bool Engine::canGoBack() const {
    if (activeTabHome() || m_captureFloor || m_historyIndex <= 0)
        return false;
    return currentEntryId() > m_tabFloorEntryId;
}

bool Engine::canGoForward() const {
    return !activeTabHome() && m_historyIndex >= 0 && m_historyIndex < m_entries.size() - 1;
}

QString Engine::trKey(const char *key) const {
    const QString k = QString::fromLatin1(key);
    return m_i18n ? m_i18n->tr(k) : k;
}

QString Engine::trKey1(const char *key, const QString &a0) const {
    const QString k = QString::fromLatin1(key);
    return m_i18n ? m_i18n->tr1(k, a0) : a0;
}

QString Engine::acceptLanguageHeader() const {
    return m_i18n ? m_i18n->meta("http_accept_language", "en-US,en;q=0.9") : QString::fromLatin1("en-US,en;q=0.9");
}

void Engine::onLanguageChanged() {
    for (int i = 0; i < m_tabs.size(); ++i) {
        QVariantMap tab = m_tabs.at(i).toMap();
        if (tab.value("isHome").toBool()) {
            tab.insert("title", trKey("home_tab_title"));
            m_tabs[i] = tab;
        }
    }
    emit tabsChanged();
    emit settingsChanged();
    emit libraryChanged();
    if (m_attached)
        applyUserAgentAndViewport();
}

QString Engine::searchLabel() const {
    const QString raw = QString::fromLatin1(kSearches[searchIndex(m_searchEngine)].label);
    if (raw.startsWith(QLatin1String("search_")))
        return trKey(raw.toLatin1().constData());
    return raw;
}

QString Engine::searchUrlBase() const {
    return QLatin1String(kSearches[searchIndex(m_searchEngine)].base);
}

bool Engine::bookmarked() const {
    if (m_url.isEmpty() || m_url == "about:blank")
        return false;
    for (int i = 0; i < m_bookmarks.size(); ++i) {
        if (m_bookmarks.at(i).toMap().value("url").toString() == m_url)
            return true;
    }
    return false;
}

bool Engine::activeTabHome() const {
    if (m_activeTab < 0 || m_activeTab >= m_tabs.size())
        return true;
    return m_tabs.at(m_activeTab).toMap().value("isHome", true).toBool();
}

void Engine::loadLibrary() {
    QFile file(libraryPath());
    if (!file.open(QIODevice::ReadOnly))
        return;
    bb::data::JsonDataAccess json;
    const QVariantMap root = json.loadFromBuffer(file.readAll()).toMap();
    if (json.hasError())
        return;

    const QString search = root.value("search").toString();
    if (!search.isEmpty())
        m_searchEngine = QLatin1String(kSearches[searchIndex(search)].id);

    m_desktop = root.value("desktop", false).toBool();
    m_nightMode = root.value("nightMode", false).toBool();
    m_noImages = root.value("noImages", false).toBool();
    m_verifyCerts = root.value("verifyCerts", true).toBool();
    const int z = root.value("zoom", 100).toInt();
    if (z == 80 || z == 90 || z == 100 || z == 110 || z == 125 || z == 150)
        m_zoom = z;

    m_visits = root.value("visits").toList();
    m_bookmarks = root.value("bookmarks").toList();
    m_downloads = root.value("downloads").toList();
    bool cleanedDownloads = false;
    const QString dlPrefix = m_downloadFolder + "/";
    int maxSaveNum = 0;
    QSet<QString> seenIds;
    for (int i = 0; i < m_downloads.size(); ++i) {
        QVariantMap item = m_downloads.at(i).toMap();
        const QString id = item.value("id").toString();
        if (id.startsWith("r")) {
            bool okNum = false;
            const int num = id.mid(1).toInt(&okNum);
            if (okNum && num > maxSaveNum)
                maxSaveNum = num;
        }
        if (item.value("state").toString() == "inProgress") {
            item.insert("state", QString("failed"));
            const QString path = item.value("path").toString();
            if (path.startsWith(dlPrefix)) {
                QFile::remove(path);
                QFile::remove(path + ".crdownload");
            }
            const QString guid = item.value("guid").toString();
            if (!guid.isEmpty()) {
                QFile::remove(dlPrefix + guid);
                QFile::remove(dlPrefix + guid + ".crdownload");
            }
            m_downloads[i] = item;
            cleanedDownloads = true;
        }
    }
    m_nextSaveId = qMax(m_nextSaveId, maxSaveNum + 1);
    for (int i = 0; i < m_downloads.size(); ++i) {
        QVariantMap item = m_downloads.at(i).toMap();
        const QString id = item.value("id").toString();
        if (!id.isEmpty() && seenIds.contains(id)) {
            const QString uniqueId = "r" + QString::number(m_nextSaveId++);
            item.insert("id", uniqueId);
            m_downloads[i] = item;
            seenIds.insert(uniqueId);
            cleanedDownloads = true;
        } else if (!id.isEmpty()) {
            seenIds.insert(id);
        }
    }
    if (cleanedDownloads)
        saveLibrary();
}

void Engine::saveLibrary() const {
    QVariantMap root;
    root.insert("search", m_searchEngine);
    root.insert("desktop", m_desktop);
    root.insert("nightMode", m_nightMode);
    root.insert("noImages", m_noImages);
    root.insert("verifyCerts", m_verifyCerts);
    root.insert("zoom", m_zoom);
    root.insert("visits", m_visits);
    root.insert("bookmarks", m_bookmarks);
    root.insert("downloads", m_downloads);

    bb::data::JsonDataAccess json;
    QByteArray body;
    json.saveToBuffer(root, &body);
    if (json.hasError())
        return;
    const QString dst = libraryPath();
    const QString tmp = dst + ".tmp";
    QFile file(tmp);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return;
    const bool ok = (file.write(body) == body.size()) && file.flush();
    file.close();
    if (!ok) {
        QFile::remove(tmp);
        return;
    }
    const QByteArray tmpEnc = QFile::encodeName(tmp);
    const QByteArray dstEnc = QFile::encodeName(dst);
    if (std::rename(tmpEnc.constData(), dstEnc.constData()) != 0) {
        QFile::remove(dst);
        if (!QFile::rename(tmp, dst))
            QFile::remove(tmp);
    }
}

QString Engine::prepareFonts() const {
    const QString dir = QDir::homePath() + "/fonts";
    const QString marker = dir + "/fonts-v4.ok";
    if (QFile::exists(marker)
        && QFileInfo(dir + "/00_sans_regular.ttf").size() > 1000000
        && QFileInfo(dir + "/01_sans_bold.ttf").size() > 1000000) {
        return dir;
    }

    QDir().mkpath(dir);
    // Remove Latin-only font symlinks from older versions so Blink never
    // picks a CJK-less Arial/Times/Slate font for last-resort fallback.
    static const char *const kRemove[] = {
        "arial.ttf", "arialbd.ttf", "ariali.ttf", "arialbi.ttf",
        "times.ttf", "timesbd.ttf", "SlatePro.ttf", "SlatePro-Bold.ttf",
        "fonts-v3.ok",
    };
    const int removeCount = int(sizeof(kRemove) / sizeof(kRemove[0]));
    for (int i = 0; i < removeCount; ++i)
        QFile::remove(dir + "/" + QLatin1String(kRemove[i]));

    const QString mono = "/usr/fonts/font_repository/monotype";
    const bool okReg = (QFileInfo(dir + "/00_sans_regular.ttf").size() > 1000000)
        || installPatchedFace(mono + "/MHeiM.GB18030_200910.ttf", dir + "/00_sans_regular.ttf");
    const bool okBold = (QFileInfo(dir + "/01_sans_bold.ttf").size() > 1000000)
        || installPatchedFace(mono + "/MHeiB.GB18030_200910.ttf", dir + "/01_sans_bold.ttf");
    if (!okReg || !okBold) {
        log("font patch failed, falling back to monotype");
        return mono;
    }

    static const char *const kLinks[] = {
        "MHeiM.GB18030_200910.ttf",
        "MHeiB.GB18030_200910.ttf",
        "NotoColorEmoji.ttf",
        "cour.ttf",
        "courbd.ttf",
        "HeiseiKakuGothW5_213_C.ttf",
        "malgun.ttf",
    };
    const int linkCount = int(sizeof(kLinks) / sizeof(kLinks[0]));
    for (int i = 0; i < linkCount; ++i) {
        const QString src = mono + "/" + QLatin1String(kLinks[i]);
        const QString dst = dir + "/" + QLatin1String(kLinks[i]);
        if (QFile::exists(src) && !QFile::exists(dst))
            QFile::link(src, dst);
    }

    QFile mark(marker);
    if (mark.open(QIODevice::WriteOnly | QIODevice::Truncate))
        mark.write("ok\n");
    return dir;
}

void Engine::watch(QObject *view) {
    m_view = view;
}

void Engine::setViewSize(int width, int height) {
    if (width < 200 || height < 200)
        return;
    m_viewWidth = width;
    m_viewHeight = height;
}

int Engine::viewWidth() const {
    return m_viewWidth > 0 ? m_viewWidth : 720;
}

int Engine::viewHeight() const {
    return m_viewHeight > 0 ? m_viewHeight : 624;
}

double Engine::baseScaleFactor() const {
    return (viewWidth() >= 1080) ? 3.0 : 2.0;
}

QString Engine::engineDir() const {
    return QCoreApplication::applicationDirPath() + "/engine";
}

QString Engine::logPath() const {
    QFileInfo shared(kSharedMisc);
    if (shared.isDir() && shared.isWritable())
        return QString::fromLatin1(kSharedMisc) + "/jianlan-engine.log";
    return QDir::homePath() + "/jianlan-engine.log";
}

void Engine::log(const QString &line) const {
    trimLogFile(logPath());
    QFile file(logPath());
    if (file.open(QIODevice::WriteOnly | QIODevice::Append)) {
        file.write(QString("[bb-chromium %1] %2\n")
                       .arg(QDateTime::currentDateTime().toString("hh:mm:ss"), line)
                       .toUtf8());
    }
}

void Engine::setState(const QString &state) {
    if (m_state == state)
        return;
    m_state = state;
    emit engineStateChanged();
}

void Engine::setLoading(bool loading) {
    if (m_loading == loading)
        return;
    m_loading = loading;
    if (loading) {
        m_glideTimer->stop();
        setProgress(0.08);
        m_progressTimer->start();
    } else {
        m_progressTimer->stop();
        setProgress(1.0);
    }
    emit loadingChanged();
}

void Engine::setProgress(double value) {
    if (qAbs(value - m_progress) < 0.005)
        return;
    m_progress = value;
    emit progressChanged();
}

void Engine::creepProgress() {
    setProgress(m_progress + (0.9 - m_progress) * 0.08);
}

void Engine::updateActiveTab(const QString &url, const QString &title, bool isHome) {
    if (m_activeTab < 0 || m_activeTab >= m_tabs.size())
        return;
    QVariantMap tab = m_tabs.at(m_activeTab).toMap();
    tab.insert("url", url);
    if (!title.isEmpty())
        tab.insert("title", title);
    else if (isHome)
        tab.insert("title", trKey("home_tab_title"));
    else if (!url.isEmpty())
        tab.insert("title", url);
    tab.insert("isHome", isHome);
    m_tabs[m_activeTab] = tab;
    emit tabsChanged();
}

// ---- Navigation & Tabs ---------------------------------------------------

void Engine::clearPendingTabSnapshot() {
    m_pendingTab = PendingTabSnapshot();
}

void Engine::restorePendingDownloadTab() {
    if (!m_pendingTab.valid || m_pendingTab.newTabIndex != m_activeTab)
        return;
    if (m_pendingTab.newTabIndex >= 0 && m_pendingTab.newTabIndex < m_tabs.size())
        m_tabs.removeAt(m_pendingTab.newTabIndex);
    if (m_tabs.isEmpty()) {
        QVariantMap fresh;
        fresh.insert("id", m_nextTabId++);
        fresh.insert("title", trKey("home_tab_title"));
        fresh.insert("url", QString());
        fresh.insert("isHome", true);
        m_tabs.append(fresh);
        m_activeTab = 0;
    } else {
        m_activeTab = qBound(0, m_pendingTab.prevTabIndex, m_tabs.size() - 1);
    }
    m_url = m_pendingTab.prevUrl;
    m_title = m_pendingTab.prevTitle;
    m_wanted = m_pendingTab.prevWanted;
    m_tabFloorEntryId = m_pendingTab.prevFloorEntryId;
    m_captureFloor = m_pendingTab.prevCaptureFloor;
    m_floorNavigated = m_pendingTab.prevFloorNavigated;
    clearPendingTabSnapshot();
    setLoading(false);
    emit tabsChanged();
    emit pageChanged();
    emit historyChanged();
    emit libraryChanged();
}

void Engine::open(const QString &url) {
    if (url.isEmpty())
        return;
    if (isExternalProtocolUri(url)) {
        openExternalUri(url);
        return;
    }
    clearPendingTabSnapshot();
    clearFullscreen();
    closeFilePicker();
    m_wanted = url;
    m_url = url;
    m_title.clear();
    updateActiveTab(url, QString(), false);
    emit pageChanged();
    emit libraryChanged();

    if (m_attached && !m_pendingInitialNav) {
        navigate(url);
        return;
    }
    if (m_state == "starting" || m_pendingInitialNav
        || (m_state == "ready" && m_process && m_process->state() != QProcess::NotRunning)) {
        m_pendingInitialNav = true;
        setLoading(true);
        return;
    }
    QTimer::singleShot(40, this, SLOT(ensureStarted()));
}

void Engine::openFromWindowOpen(const QString &url) {
    if (url.isEmpty())
        return;
    if (m_tabs.size() >= 16) {
        emit note(trKey("note_max_tabs"));
        open(url);
        return;
    }
    const QString referrer = m_url;
    PendingTabSnapshot snap;
    snap.valid = true;
    snap.prevTabIndex = m_activeTab;
    snap.prevUrl = m_url;
    snap.prevTitle = m_title;
    snap.prevWanted = m_wanted;
    snap.prevFloorEntryId = m_tabFloorEntryId;
    snap.prevCaptureFloor = m_captureFloor;
    snap.prevFloorNavigated = m_floorNavigated;

    QVariantMap tab;
    tab.insert("id", m_nextTabId++);
    tab.insert("title", url);
    tab.insert("url", url);
    tab.insert("isHome", false);
    m_tabs.append(tab);
    m_activeTab = m_tabs.size() - 1;
    snap.newTabIndex = m_activeTab;
    m_pendingTab = snap;

    clearFullscreen();
    closeFilePicker();
    resetTabHistoryFloor();
    m_wanted = url;
    m_url = url;
    m_title.clear();
    emit tabsChanged();
    emit pageChanged();
    emit libraryChanged();

    if (m_attached && !m_pendingInitialNav) {
        navigate(url, referrer);
        return;
    }
    if (m_state == "starting" || m_pendingInitialNav
        || (m_state == "ready" && m_process && m_process->state() != QProcess::NotRunning)) {
        m_pendingInitialNav = true;
        setLoading(true);
        return;
    }
    QTimer::singleShot(40, this, SLOT(ensureStarted()));
}

void Engine::goHome() {
    clearPendingTabSnapshot();
    clearFullscreen();
    closeFilePicker();
    m_pendingInitialNav = false;
    m_downloadReadyTimer->stop();
    m_wanted.clear();
    m_url.clear();
    m_title.clear();
    m_lastLoadFailed = false;
    m_historyIndex = -1;
    m_entries.clear();
    m_captureFloor = true;
    m_floorNavigated = false;
    if (m_pageEditing) {
        m_pageEditing = false;
        emit pageEditingChanged();
    }
    updateActiveTab(QString(), trKey("home_tab_title"), true);
    emit pageChanged();
    emit historyChanged();
    emit libraryChanged();
    setLoading(false);

    // Keep Chromium warm at about:blank so reopening any page is instant.
    if (m_attached) {
        QVariantMap params;
        params.insert("url", QString("about:blank"));
        m_devtools->call("Page.navigate", params);
    }
}

void Engine::newTab(const QString &url) {
    if (isExternalProtocolUri(url)) {
        openExternalUri(url);
        return;
    }
    clearPendingTabSnapshot();
    if (m_tabs.size() >= 16) {
        emit note(trKey("note_max_tabs"));
        if (!url.isEmpty())
            open(url);
        return;
    }
    QVariantMap tab;
    tab.insert("id", m_nextTabId++);
    tab.insert("title", url.isEmpty() ? trKey("home_tab_title") : url);
    tab.insert("url", url);
    tab.insert("isHome", url.isEmpty());
    m_tabs.append(tab);
    m_activeTab = m_tabs.size() - 1;
    resetTabHistoryFloor();
    emit tabsChanged();
    if (url.isEmpty())
        goHome();
    else
        open(url);
}

void Engine::switchTab(int index) {
    if (index < 0 || index >= m_tabs.size())
        return;
    if (index == m_activeTab)
        return;
    clearPendingTabSnapshot();
    m_activeTab = index;
    const QVariantMap tab = m_tabs.at(index).toMap();
    const bool isHome = tab.value("isHome", true).toBool();
    const QString tabUrl = tab.value("url").toString();
    resetTabHistoryFloor();
    emit tabsChanged();
    if (isHome || tabUrl.isEmpty()) {
        goHome();
    } else {
        open(tabUrl);
    }
}

void Engine::closeTab(int index) {
    if (index < 0 || index >= m_tabs.size())
        return;
    clearPendingTabSnapshot();
    m_tabs.removeAt(index);
    if (m_tabs.isEmpty()) {
        QVariantMap fresh;
        fresh.insert("id", m_nextTabId++);
        fresh.insert("title", trKey("home_tab_title"));
        fresh.insert("url", QString());
        fresh.insert("isHome", true);
        m_tabs.append(fresh);
        m_activeTab = 0;
        emit tabsChanged();
        goHome();
        return;
    }
    if (index < m_activeTab) {
        --m_activeTab;
        emit tabsChanged();
        return;
    }
    if (index == m_activeTab) {
        if (m_activeTab >= m_tabs.size())
            m_activeTab = m_tabs.size() - 1;
        const QVariantMap tab = m_tabs.at(m_activeTab).toMap();
        resetTabHistoryFloor();
        emit tabsChanged();
        if (tab.value("isHome", true).toBool() || tab.value("url").toString().isEmpty())
            goHome();
        else
            open(tab.value("url").toString());
        return;
    }
    emit tabsChanged();
}

void Engine::closeAllTabs() {
    clearPendingTabSnapshot();
    m_tabs.clear();
    QVariantMap fresh;
    fresh.insert("id", m_nextTabId++);
    fresh.insert("title", trKey("home_tab_title"));
    fresh.insert("url", QString());
    fresh.insert("isHome", true);
    m_tabs.append(fresh);
    m_activeTab = 0;
    emit tabsChanged();
    goHome();
}

void Engine::ensureStarted() {
    if (m_wanted.isEmpty() || m_state == "starting" || m_attached)
        return;
    launch();
}

void Engine::setProxyLaunchHook(ProxyLaunchHook *hook) {
    m_proxyHook = hook;
}

bool Engine::processRunning() const {
    return m_process && m_process->state() != QProcess::NotRunning;
}

void Engine::relaunchForNetwork() {
    if (!processRunning())
        return;
    if (!m_url.isEmpty() && !activeTabHome())
        m_wanted = m_url;
    stopProcess();
    setState("idle");
    launch();
}

void Engine::proxyBecameReady() {
    if (processRunning())
        relaunchForNetwork();
    else if (!m_wanted.isEmpty())
        launch();
}

void Engine::continueDeferredLaunch() {
    if (processRunning() || m_wanted.isEmpty())
        return;
    launch();
}

void Engine::launch() {
    const QString dir = engineDir();
    if (!QFile::exists(dir + "/content_shell.exe")) {
        log("missing " + dir + "/content_shell.exe");
        setState("failed");
        emit note(trKey("note_missing_engine"));
        return;
    }
    QStringList proxyArgs;
    if (m_proxyHook) {
        QString proxyError;
        if (!m_proxyHook->acquire(&proxyArgs, &proxyError))
            return;
    }
    const bool useProxy = m_proxyHook && m_proxyHook->proxyActive();
    bb::cascades::Window *window = bb::cascades::Application::instance()->mainWindow();
    const QString group = window ? window->groupId() : QString();
    if (group.isEmpty()) {
        log("window group is empty");
        setState("failed");
        emit note(trKey("note_window_not_ready"));
        return;
    }

    if (m_process && m_process->state() != QProcess::NotRunning)
        stopProcess();

    const int width = viewWidth();
    const int height = viewHeight();
    m_port = 9300 + (qrand() % 500);
    m_probes = 0;
    m_attached = false;
    m_downloadReady = false;
    m_pendingInitialNav = !activeTabHome() && !m_wanted.isEmpty();
    m_downloadReadyTimer->stop();
    m_browserReconnectTimer->stop();
    clearFullscreen();
    closeFilePicker();
    m_pagePath.clear();
    m_mainFrameId.clear();
    m_lastLoadFailed = false;
    m_historyIndex = -1;
    m_tabFloorEntryId = 0;
    m_captureFloor = true;
    m_floorNavigated = false;
    m_entries.clear();
    m_evals.clear();
    emit historyChanged();

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    QString libraryPath = dir;
    if (!env.value("LD_LIBRARY_PATH").isEmpty())
        libraryPath += ":" + env.value("LD_LIBRARY_PATH");
    env.insert("LD_LIBRARY_PATH", libraryPath);
    QString preload = QCoreApplication::applicationDirPath() + "/lib/libjianlanembed.so";
    if (useProxy)
        preload += ":" + QCoreApplication::applicationDirPath() + "/lib/libproxyhook.so";
    env.insert("LD_PRELOAD", preload);
    if (useProxy) {
        env.insert("BB10_SOCKS", "127.0.0.1:17890");
        env.insert("BB10_PROXY_MODE", m_proxyHook->proxyMode());
        env.insert("BB10_PROXY_RULES", m_proxyHook->proxyRulesPath());
    }
    env.insert("QNX_CA_BUNDLE", dir + "/root_store.certs");
    env.insert("QNX_SCREEN_WIDTH", QString::number(width));
    env.insert("QNX_SCREEN_HEIGHT", QString::number(height));
    env.insert("QNX_SCREEN_OUTPUT_WIDTH", QString::number(width));
    env.insert("QNX_SCREEN_OUTPUT_HEIGHT", QString::number(height));
    env.insert("QNX_SCREEN_ROTATION", "0");
    env.insert("QNX_INPUT_POLL_MS", "1");
    env.insert("QNX_MAX_FPS", "30");
    env.insert("QNX_GPU_PROBE", "0");
    env.insert("QNX_DEVTOOLS", "1");
    env.insert("QNX_FONT_DIR", prepareFonts());
    env.insert("BERRY_APP_MODE", "1");
    env.insert("JIANLAN_EMBED_GROUP", group);
    env.insert("JIANLAN_EMBED_ID", QLatin1String(kWindowId));
    env.insert("JIANLAN_EMBED_ROTATION", "0");
    env.insert("JIANLAN_EMBED_TOUCH", "source");

    if (m_process) {
        m_process->disconnect(this);
        m_process->deleteLater();
    }
    m_process = new QProcess(this);
    m_process->setProcessEnvironment(env);
    m_process->setWorkingDirectory(QDir::homePath());
    m_process->setStandardOutputFile(logPath(), QIODevice::Append);
    m_process->setStandardErrorFile(logPath(), QIODevice::Append);
    connect(m_process, SIGNAL(finished(int,QProcess::ExitStatus)),
            this, SLOT(processFinished(int,QProcess::ExitStatus)));
    connect(m_process, SIGNAL(error(QProcess::ProcessError)),
            this, SLOT(processError(QProcess::ProcessError)));

    const int rasterThreads = qBound(1, QThread::idealThreadCount(), 2);
    QString blink = "hyperlinkAuditingEnabled=false,spellcheckEnabledByDefault=false";
    if (m_noImages)
        blink += ",imagesEnabled=false";

    QStringList args;
    args << "--no-sandbox" << "--no-zygote" << "--single-process"
         << "--disable-background-networking"
         << "--disable-background-timer-throttling"
         << "--disable-renderer-backgrounding"
         << "--disable-backgrounding-occluded-windows"
         << "--disable-client-side-phishing-detection"
         << "--disable-default-apps"
         << "--disable-domain-reliability"
         << "--disable-hang-monitor"
         << "--disable-prompt-on-repost"
         << "--disable-sync"
         << "--disable-translate"
         << "--disable-notifications"
         << "--disable-smooth-scrolling"
         << "--disable-component-update"
         << "--disable-gpu" << "--disable-gpu-compositing"
         << "--disable-quic"
         << "--ozone-platform=qnx_screen"
         << "--use-fake-ui-for-media-stream"
         << "--use-fake-device-for-media-stream"
         << "--disable-renderer-accessibility"
         << "--autoplay-policy=document-user-activation-required"
         << "--disable-accelerated-video-decode"
         << "--hide-scrollbars"
         << "--disable-logging"
         << "--no-first-run"
         << "--no-default-browser-check"
         << QString("--force-device-scale-factor=%1").arg(baseScaleFactor(), 0, 'g', 4)
         << QString("--num-raster-threads=%1").arg(rasterThreads)
         << "--enable-low-end-device-mode"
         << "--enable-features=ImageDecodeConfigurableFeature:DecodedImageWorkingSetBudgetBytesForLowEndDevice/134217728"
         << "--disk-cache-size=134217728"
         << "--js-flags=--max-old-space-size=256 --no-wasm-tier-up --wasm-lazy-validation"
         << "--blink-settings=" + blink
         << "--disable-features=NetworkServiceDedicatedThread,MojoIpcz,Translate,OptimizationHints,MediaRouter,PreconnectToSearch,BackForwardCache,AutofillServerCommunication,HeavyAdPrivacyMitigations,InterestFeedContentSuggestions,ServiceWorker"
         << "--remote-debugging-address=127.0.0.1"
         << QString("--remote-debugging-port=%1").arg(m_port);
    if (!m_verifyCerts)
        args << "--ignore-certificate-errors";
    if (!m_desktop)
        args << "--use-mobile-user-agent";
    args << QString("about:blank");

    log(QString("starting Chromium 120: %1x%2 dsf=%3 port=%4 fonts=%5 wanted=%6")
            .arg(width).arg(height).arg(baseScaleFactor(), 0, 'g', 4)
            .arg(m_port).arg(env.value("QNX_FONT_DIR")).arg(m_wanted));
    log(QString::fromLatin1(useProxy ? "proxy-server=hook" : "proxy-server=off"));
    m_devtools->setPort(m_port);
    m_downloadTools->setPort(m_port);
    m_process->start(dir + "/content_shell.exe", args);
    m_url = m_wanted;
    emit pageChanged();
    setLoading(m_pendingInitialNav);
    setState("starting");
    m_probeTimer->start();
}

void Engine::probe() {
    if (m_attached || !m_process || m_process->state() == QProcess::NotRunning) {
        m_probeTimer->stop();
        return;
    }
    if (++m_probes > 120) {
        m_probeTimer->stop();
        m_pendingSaves.clear();
        log("devtools did not answer after 120 probes");
        setState("failed");
        emit note(trKey("note_engine_timeout"));
        return;
    }
    m_devtools->listTargets();
}

void Engine::targetsListed(const QVariantList &targets) {
    if (m_attached)
        return;
    for (int i = 0; i < targets.size(); ++i) {
        const QVariantMap target = targets.at(i).toMap();
        if (target.value("type").toString() != "page")
            continue;
        const QString ws = target.value("webSocketDebuggerUrl").toString();
        const QString path = socketPath(ws);
        if (path.isEmpty())
            continue;
        m_probeTimer->stop();
        m_pagePath = path;
        log("found page target " + m_pagePath);
        m_devtools->fetchVersion();
        return;
    }
}

void Engine::versionFetched(const QVariantMap &version) {
    const QString browserPath = socketPath(version.value("webSocketDebuggerUrl").toString());
    if (!m_attached && !m_devtools->isConnecting() && !m_pagePath.isEmpty())
        m_devtools->attach(m_pagePath);
    if (!browserPath.isEmpty()) {
        if (!m_downloadTools->isAttached() && !m_downloadTools->isConnecting()) {
            m_downloadTools->setPort(m_port);
            m_downloadTools->attach(browserPath);
        }
    } else if (!m_downloadTools->isAttached() && !m_downloadTools->isConnecting()) {
        browserDetached();
    }
}

void Engine::browserVersionFetched(const QVariantMap &version) {
    if (m_stopping || !m_process || m_process->state() == QProcess::NotRunning)
        return;
    const QString browserPath = socketPath(version.value("webSocketDebuggerUrl").toString());
    if (!browserPath.isEmpty()) {
        if (!m_downloadTools->isAttached() && !m_downloadTools->isConnecting()) {
            m_downloadTools->setPort(m_port);
            m_downloadTools->attach(browserPath);
        }
    } else if (!m_downloadTools->isAttached() && !m_downloadTools->isConnecting()) {
        browserDetached();
    }
}

void Engine::targetsFailed() {
    if (!m_attached && !m_pagePath.isEmpty() && !m_devtools->isConnecting())
        m_devtools->attach(m_pagePath);
    if (!m_stopping && !m_pagePath.isEmpty() && m_process && m_process->state() != QProcess::NotRunning
        && !m_downloadTools->isAttached() && !m_downloadTools->isConnecting()) {
        browserDetached();
    }
}

void Engine::attached() {
    m_attached = true;
    setState("ready");
    log("devtools attached");

    QVariantMap empty;
    m_devtools->call("Page.enable", empty);
    m_devtools->call("Page.getFrameTree", empty);

    QVariantMap chooser;
    chooser.insert("enabled", true);
    m_devtools->call("Page.setInterceptFileChooserDialog", chooser);

    QVariantMap binding;
    binding.insert("name", QString::fromLatin1(kBinding));
    m_devtools->call("Runtime.addBinding", binding);

    if (!m_pageScript.isEmpty()) {
        QVariantMap script;
        script.insert("source", m_pageScript);
        m_devtools->call("Page.addScriptToEvaluateOnNewDocument", script);
        evaluate(m_pageScript);
    }

    applyUserAgentAndViewport();
    applyNightMode();
    applyZoom();
    refreshHistory();

    if (m_pendingInitialNav) {
        if (m_downloadReady) {
            maybeStartInitialNavigation();
        } else {
            m_downloadReadyTimer->start();
        }
    } else if (activeTabHome()) {
        setLoading(false);
        QVariantMap params;
        params.insert("url", QString("about:blank"));
        m_devtools->call("Page.navigate", params);
    }
}

void Engine::maybeStartInitialNavigation() {
    if (!m_pendingInitialNav || !m_attached)
        return;
    m_pendingInitialNav = false;
    m_downloadReadyTimer->stop();
    if (activeTabHome() || m_wanted.isEmpty()) {
        setLoading(false);
        return;
    }
    navigate(m_wanted);
}

void Engine::downloadReadyTimeout() {
    if (!m_pendingInitialNav)
        return;
    log("browser download setup timed out, starting initial navigation");
    maybeStartInitialNavigation();
}

void Engine::browserAttached() {
    m_browserReconnectTimer->stop();
    QDir().mkpath(m_downloadFolder);
    QVariantMap params;
    params.insert("behavior", QString("allowAndName"));
    params.insert("downloadPath", m_downloadFolder);
    params.insert("eventsEnabled", true);
    m_downloadTools->call("Browser.setDownloadBehavior", params);
    log("browser downloads requested: " + m_downloadFolder);
}

void Engine::browserDetached() {
    m_downloadReady = false;
    if (!m_stopping && m_process && m_process->state() != QProcess::NotRunning
        && (m_state == "ready" || m_state == "starting")) {
        log("browser devtools detached, scheduling reconnect");
        if (!m_browserReconnectTimer->isActive())
            m_browserReconnectTimer->start();
    }
}

void Engine::reconnectBrowserTools() {
    if (m_stopping || !m_process || m_process->state() == QProcess::NotRunning)
        return;
    if (m_downloadTools->isAttached() || m_downloadTools->isConnecting())
        return;
    m_downloadTools->setPort(m_port);
    m_downloadTools->fetchVersion();
}

void Engine::browserReplied(int, const QString &method, const QVariantMap &) {
    if (method == "Browser.setDownloadBehavior") {
        m_downloadReady = true;
        m_downloadReadyTimer->stop();
        log("browser downloads ready: " + m_downloadFolder);
        maybeStartInitialNavigation();
    }
}

void Engine::browserCallFailed(int, const QString &method, const QString &message) {
    log("browser " + method + " failed: " + message);
    if (method == "Browser.setDownloadBehavior") {
        m_downloadReadyTimer->stop();
        maybeStartInitialNavigation();
    }
}

void Engine::detached() {
    m_attached = false;
    failAllActiveSaves(trKey("note_engine_disconnected"));
    clearFullscreen();
    closeFilePicker();
    if ((m_state == "ready" || m_state == "starting")
        && !m_stopping && m_process && m_process->state() != QProcess::NotRunning) {
        if (m_state == "ready")
            m_probes = 0;
        m_pagePath.clear();
        if (!m_probeTimer->isActive())
            m_probeTimer->start();
    }
}

void Engine::applyUserAgentAndViewport() {
    if (!m_attached)
        return;
    if (m_desktop) {
        m_devtools->call("Emulation.setUserAgentOverride", desktopUserAgent(acceptLanguageHeader()));
        const double desktopW = 980.0;
        const int desktopH = qRound(desktopW * viewHeight() / qMax(1, viewWidth()));
        QVariantMap metrics;
        metrics.insert("width", int(desktopW));
        metrics.insert("height", desktopH);
        metrics.insert("deviceScaleFactor", double(viewWidth()) / desktopW);
        metrics.insert("mobile", false);
        m_devtools->call("Emulation.setDeviceMetricsOverride", metrics);
        QVariantMap touch;
        touch.insert("enabled", true);
        touch.insert("maxTouchPoints", 5);
        m_devtools->call("Emulation.setTouchEmulationEnabled", touch);
    } else {
        m_devtools->call("Emulation.setUserAgentOverride", mobileUserAgent(acceptLanguageHeader()));
        QVariantMap metrics;
        metrics.insert("width", 0);
        metrics.insert("height", 0);
        metrics.insert("deviceScaleFactor", 0);
        metrics.insert("mobile", true);
        m_devtools->call("Emulation.setDeviceMetricsOverride", metrics);
        QVariantMap touch;
        touch.insert("enabled", true);
        touch.insert("maxTouchPoints", 5);
        m_devtools->call("Emulation.setTouchEmulationEnabled", touch);
    }
}

void Engine::applyNightMode() {
    if (!m_attached)
        return;
    QVariantMap params;
    params.insert("enabled", m_nightMode);
    m_devtools->call("Emulation.setAutoDarkModeOverride", params);
}

void Engine::applyTheme() {
    bb::cascades::Application *app = bb::cascades::Application::instance();
    if (app && app->themeSupport()) {
        app->themeSupport()->setVisualStyle(
            m_nightMode ? bb::cascades::VisualStyle::Dark : bb::cascades::VisualStyle::Bright);
    }
}

void Engine::applyZoom() {
    if (!m_attached)
        return;
    const QString expr = (m_zoom == 100)
        ? QString("if(document.documentElement)document.documentElement.style.zoom='';")
        : QString("if(document.documentElement)document.documentElement.style.zoom='%1%';").arg(m_zoom);
    evaluate(expr);
}

void Engine::navigate(const QString &url, const QString &referrer) {
    QVariantMap params;
    params.insert("url", url);
    if (referrer.startsWith("http://") || referrer.startsWith("https://"))
        params.insert("referrer", referrer);
    m_devtools->call("Page.navigate", params);
    m_url = url;
    emit pageChanged();
    emit libraryChanged();
    setLoading(true);
}

int Engine::evaluate(const QString &expression, const QString &purpose, bool userGesture) {
    if (!m_attached)
        return -1;
    QVariantMap params;
    params.insert("expression", expression);
    params.insert("returnByValue", true);
    if (userGesture)
        params.insert("userGesture", true);
    const int id = m_devtools->call("Runtime.evaluate", params);
    if (id >= 0 && !purpose.isEmpty())
        m_evals.insert(id, purpose);
    return id;
}

void Engine::refreshHistory() {
    if (m_attached)
        m_devtools->call("Page.getNavigationHistory");
}

void Engine::refreshTitle() {
    if (m_attached && !activeTabHome())
        evaluate("document.title", "title");
}

void Engine::appHidden() {
    m_glideTimer->stop();
    if (m_attached && !activeTabHome())
        evaluate("window.__bb&&window.__bb.pauseMutedVideos()");
}

void Engine::clearFullscreen() {
    if (!m_pageFullscreen && m_fullscreenMediaUrl.isEmpty())
        return;
    m_pageFullscreen = false;
    m_fullscreenMediaUrl.clear();
    emit pageFullscreenChanged();
}

void Engine::exitFullscreen() {
    if (m_attached)
        evaluate("window.__bb&&window.__bb.exitFullscreen()");
    clearFullscreen();
}

void Engine::setCardOpen(bool open) {
    if (m_cardOpen == open)
        return;
    const bool before = nativeOverlayOpen();
    m_cardOpen = open;
    if (before != nativeOverlayOpen())
        emit nativeOverlayOpenChanged();
}

void Engine::setFilePickerOpen(bool open) {
    if (m_filePickerOpen == open)
        return;
    const bool before = nativeOverlayOpen();
    m_filePickerOpen = open;
    if (before != nativeOverlayOpen())
        emit nativeOverlayOpenChanged();
}

void Engine::protocolEvent(const QString &method, const QVariantMap &params) {
    const QString frameId = params.value("frameId").toString();
    const bool mainFrame = m_mainFrameId.isEmpty() || frameId.isEmpty() || frameId == m_mainFrameId;

    if (method == "Page.frameStartedLoading") {
        if (mainFrame && !activeTabHome())
            setLoading(true);
    } else if (method == "Page.frameStoppedLoading") {
        if (mainFrame && !m_pendingInitialNav) {
            setLoading(false);
            m_historyTimer->start();
        }
    } else if (method == "Page.frameNavigated") {
        const QVariantMap frame = params.value("frame").toMap();
        if (frame.contains("parentId"))
            return;
        m_mainFrameId = frame.value("id").toString();
        QString url = frame.value("url").toString();
        const QString unreachable = frame.value("unreachableUrl").toString();
        const bool isErrorPage = (url == "chrome-error://chromewebdata/") || !unreachable.isEmpty();
        m_lastLoadFailed = isErrorPage;
        if (isErrorPage && !unreachable.isEmpty())
            url = unreachable;
        if (url == "about:blank" && (activeTabHome() || m_pendingInitialNav)) {
            drainPendingSaves();
            return;
        }
        clearPendingTabSnapshot();
        clearFullscreen();
        closeFilePicker();
        drainPendingSaves();
        if (!url.isEmpty() && url != "chrome-error://chromewebdata/") {
            m_url = url;
            if (m_captureFloor && url != "about:blank")
                m_floorNavigated = true;
            emit pageChanged();
            emit libraryChanged();
            updateActiveTab(url, isErrorPage ? QString() : m_title, false);
            if (!isErrorPage)
                recordVisit(url);
        }
        if (m_loading)
            setProgress(qMax(m_progress, 0.35));
        QVariantMap binding;
        binding.insert("name", QString::fromLatin1(kBinding));
        m_devtools->call("Runtime.addBinding", binding);
        if (m_pageEditing) {
            m_pageEditing = false;
            emit pageEditingChanged();
        }
        m_historyTimer->start();
    } else if (method == "Page.domContentEventFired") {
        if (m_pendingInitialNav)
            return;
        if (m_loading)
            setProgress(qMax(m_progress, 0.72));
        applyZoom();
        m_historyTimer->start();
    } else if (method == "Page.loadEventFired") {
        if (m_pendingInitialNav)
            return;
        setLoading(false);
        applyZoom();
        m_historyTimer->start();
        if (!activeTabHome())
            evaluate("document.title", "title");
    } else if (method == "Page.navigatedWithinDocument") {
        const QString url = params.value("url").toString();
        if (!url.isEmpty() && url != "about:blank") {
            m_url = url;
            emit pageChanged();
            emit libraryChanged();
            updateActiveTab(url, m_title, false);
            recordVisit(url);
            m_titleTimer->start();
        }
        m_historyTimer->start();
    } else if (method == "Page.javascriptDialogOpening") {
        emit jsDialogRequested(
            params.value("type").toString(),
            params.value("message").toString(),
            params.value("defaultPrompt").toString());
    } else if (method == "Page.fileChooserOpened") {
        const int backendNodeId = params.value("backendNodeId").toInt();
        if (backendNodeId <= 0 || m_filePickerOpen || m_cardOpen || m_filePicker)
            return;
        m_pendingFileNodeId = backendNodeId;
        m_pendingFileMultiple = (params.value("mode").toString() == "selectMultiple");
        setFilePickerOpen(true);
        QTimer::singleShot(20, this, SLOT(openPendingFilePicker()));
    } else if (method == "Runtime.bindingCalled") {
        if (params.value("name").toString() == QLatin1String(kBinding)) {
            bb::data::JsonDataAccess json;
            const QVariant ev = json.loadFromBuffer(params.value("payload").toString().toUtf8());
            if (!json.hasError())
                pageEvent(ev.toMap());
        }
    } else if (method == "Page.windowOpen") {
        const QString targetUrl = params.value("url").toString();
        if (targetUrl.startsWith("http://") || targetUrl.startsWith("https://"))
            openFromWindowOpen(targetUrl);
    } else if (method == "Inspector.targetCrashed") {
        setLoading(false);
        clearPendingTabSnapshot();
        clearFullscreen();
        closeFilePicker();
        failAllActiveSaves(trKey("note_page_crashed"));
        emit note(trKey("note_page_crashed_reload"));
    }
}

void Engine::pageEvent(const QVariantMap &event) {
    const QString type = event.value("t").toString();
    if (type == "touch") {
        m_glideTimer->stop();
        emit pageTouched();
    } else if (type == "editing") {
        const bool on = event.value("on").toBool();
        const QString kind = event.value("kind").toString();
        if (on != m_pageEditing || kind != m_fieldKind) {
            m_pageEditing = on;
            m_fieldKind = kind.isEmpty() ? QString("text") : kind;
            emit pageEditingChanged();
        }
    } else if (type == "fullscreen") {
        const bool on = event.value("on").toBool();
        const QString media = event.value("media").toString();
        if (!on) {
            clearFullscreen();
        } else {
            const QString nextMedia = (!media.isEmpty())
                ? media
                : (m_pageFullscreen ? m_fullscreenMediaUrl : QString());
            if (!m_pageFullscreen || nextMedia != m_fullscreenMediaUrl) {
                m_pageFullscreen = true;
                m_fullscreenMediaUrl = nextMedia;
                emit pageFullscreenChanged();
            }
        }
    } else if (type == "menu") {
        emit contextMenuRequested(
            event.value("link").toString(),
            event.value("text").toString(),
            event.value("image").toString(),
            event.value("media").toString(),
            event.value("mediaKind").toString());
    } else if (type == "openNewTab") {
        const QString targetUrl = event.value("url").toString();
        if (!targetUrl.isEmpty())
            openFromWindowOpen(targetUrl);
    } else if (type == "externalUri") {
        const QString targetUrl = event.value("url").toString();
        if (isExternalProtocolUri(targetUrl))
            openExternalUri(targetUrl);
    } else if (type == "note") {
        const QString code = event.value("code").toString();
        if (!code.isEmpty() && m_i18n && m_i18n->hasKey(code)) {
            emit note(m_i18n->tr(code));
        } else {
            const QString text = event.value("text").toString();
            if (!text.isEmpty())
                emit note(text);
        }
    }
}

void Engine::replied(int id, const QString &method, const QVariantMap &result) {
    if (m_saves.contains(id)) {
        const QStringList info = m_saves.take(id);
        const QString dlId = info.at(0);
        if (method == "Network.loadNetworkResource") {
            const QVariantMap res = result.value("resource").toMap();
            const QString stream = res.value("stream").toString();
            const int status = res.value("httpStatusCode").toInt();
            const int idx = findDownloadIndex(dlId);
            if (idx < 0 || m_downloads.at(idx).toMap().value("state").toString() != "inProgress") {
                closeIoStream(stream);
                return;
            }
            if (res.value("success").toBool() && status < 400 && !stream.isEmpty()) {
                m_saveStreams.insert(dlId, stream);
                QVariantMap item = m_downloads.at(idx).toMap();
                const QVariantMap headers = res.value("headers").toMap();

                const QString enc = headerValue(headers, "content-encoding").trimmed().toLower();
                if (enc.isEmpty() || enc == "identity") {
                    const qint64 contentLen = headerValue(headers, "content-length").trimmed().toLongLong();
                    if (contentLen > 0)
                        item.insert("total", contentLen);
                }

                QString bestName = parseContentDispositionFilename(
                    headerValue(headers, "content-disposition"));
                if (bestName.isEmpty())
                    bestName = item.value("filename").toString();
                const QString mimeExt = extFromMime(headerValue(headers, "content-type"));
                if (!mimeExt.isEmpty()) {
                    const QFileInfo fi(bestName);
                    const QString curSuffix = fi.suffix();
                    if (curSuffix.isEmpty() || !isPlausibleExtension(curSuffix)) {
                        bestName += "." + mimeExt;
                    } else if (isDynamicScriptExt(curSuffix)) {
                        const QString base = fi.completeBaseName().isEmpty() ? QString("download") : fi.completeBaseName();
                        bestName = base + "." + mimeExt;
                    } else if (!isKnownMediaOrDocExt(curSuffix)) {
                        bestName += "." + mimeExt;
                    }
                }
                const QString typedPath = uniqueDownloadPath(bestName, dlId);
                item.insert("path", typedPath);
                item.insert("filename", QFileInfo(typedPath).fileName());
                m_downloads[idx] = item;
                emitDownloadsChanged(true);
                readSavedChunk(dlId, stream);
            } else {
                closeIoStream(stream);
                QString err;
                if (status == 403)
                    err = trKey("note_http_403");
                else if (status >= 400)
                    err = QString("HTTP %1").arg(status);
                else
                    err = res.value("netErrorName").toString();
                if (err.isEmpty())
                    err = trKey("note_read_resource_failed");
                finishSaved(dlId, err);
            }
            return;
        }
        const QByteArray chunk = result.value("base64Encoded").toBool()
            ? QByteArray::fromBase64(result.value("data").toByteArray())
            : result.value("data").toString().toUtf8();
        const bool eof = result.value("eof").toBool();
        const int idx = findDownloadIndex(dlId);
        bool keepReading = false;
        bool stillRunning = false;
        if (idx >= 0) {
            QVariantMap item = m_downloads.at(idx).toMap();
            if (item.value("state").toString() == "inProgress") {
                stillRunning = true;
                QFile *out = m_saveFiles.value(dlId, 0);
                if (!out) {
                    out = new QFile(item.value("path").toString());
                    if (out->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                        m_saveFiles.insert(dlId, out);
                    } else {
                        delete out;
                        out = 0;
                    }
                }
                if (out && (chunk.isEmpty() || out->write(chunk) == chunk.size())) {
                    const qint64 got = item.value("received").toLongLong() + chunk.size();
                    item.insert("received", got);
                    m_downloads[idx] = item;
                    emitDownloadsChanged(false);
                    keepReading = !eof;
                } else {
                    finishSaved(dlId, trKey("note_write_file_failed"));
                    stillRunning = false;
                }
            }
        }
        if (keepReading) {
            readSavedChunk(dlId, info.at(1));
        } else {
            const QString streamToClose = m_saveStreams.take(dlId);
            if (!streamToClose.isEmpty())
                closeIoStream(streamToClose);
            closeSaveFile(dlId);
            if (eof && stillRunning)
                finishSaved(dlId, QString());
        }
        return;
    }

    if (method == "Page.getFrameTree") {
        m_mainFrameId = result.value("frameTree").toMap().value("frame").toMap().value("id").toString();
        drainPendingSaves();
    } else if (method == "Page.getNavigationHistory") {
        rememberHistory(result);
    } else if (method == "Runtime.evaluate") {
        const QString purpose = m_evals.take(id);
        const QVariant val = result.value("result").toMap().value("value");
        if (purpose == "title") {
            const QString t = val.toString().trimmed();
            if (!t.isEmpty() && !activeTabHome()) {
                m_title = t;
                emit pageChanged();
                updateActiveTab(m_url, t, false);
                noteTitle(t);
            }
        } else if (purpose == "find") {
            const QVariantMap found = val.toMap();
            emit findResult(found.value("found").toBool(), found.value("count").toInt());
        }
    }
}

void Engine::rememberHistory(const QVariantMap &result) {
    if (activeTabHome())
        return;
    m_historyIndex = result.value("currentIndex").toInt();
    m_entries = result.value("entries").toList();
    if (m_entries.isEmpty())
        m_historyIndex = -1;

    if (m_historyIndex >= 0 && m_historyIndex < m_entries.size()) {
        const QVariantMap entry = m_entries.at(m_historyIndex).toMap();
        const QString url = entry.value("url").toString();
        const QString title = entry.value("title").toString().trimmed();
        if (m_captureFloor && m_floorNavigated && !url.isEmpty() && url != "about:blank") {
            m_tabFloorEntryId = entry.value("id").toInt();
            m_captureFloor = false;
            m_floorNavigated = false;
        }
        if (!url.isEmpty() && url != "about:blank" && url != "chrome-error://chromewebdata/") {
            const bool changed = (url != m_url) || (!title.isEmpty() && title != m_title);
            m_url = url;
            if (!title.isEmpty() && !m_lastLoadFailed)
                m_title = title;
            if (changed) {
                emit pageChanged();
                emit libraryChanged();
                updateActiveTab(m_url, m_title, false);
            }
            if (!m_loading && !m_lastLoadFailed)
                recordVisit(m_url, m_title);
        }
    }
    emit historyChanged();
}

void Engine::callFailed(int id, const QString &method, const QString &message) {
    m_evals.remove(id);
    if (m_saves.contains(id))
        finishSaved(m_saves.take(id).at(0), message);
    if (method == "DOM.setFileInputFiles")
        emit note(trKey("note_upload_picker_failed"));
    log(method + " failed: " + message);
}

void Engine::back() {
    if (!canGoBack())
        return;
    const QVariantMap prev = m_entries.at(m_historyIndex - 1).toMap();
    if (prev.value("url").toString() == "about:blank") {
        goHome();
        return;
    }
    QVariantMap params;
    params.insert("entryId", prev.value("id").toInt());
    m_devtools->call("Page.navigateToHistoryEntry", params);
    setLoading(true);
}

void Engine::forward() {
    if (!canGoForward())
        return;
    const int entryId = m_entries.at(m_historyIndex + 1).toMap().value("id").toInt();
    QVariantMap params;
    params.insert("entryId", entryId);
    m_devtools->call("Page.navigateToHistoryEntry", params);
    setLoading(true);
}

void Engine::reload() {
    if (activeTabHome())
        return;
    if (m_attached) {
        if (m_lastLoadFailed && !m_url.isEmpty()) {
            navigate(m_url);
        } else {
            m_devtools->call("Page.reload");
            setLoading(true);
        }
    } else if (!m_url.isEmpty()) {
        open(m_url);
    }
}

void Engine::stopLoad() {
    if (!m_attached) {
        setLoading(false);
        return;
    }
    m_devtools->call("Page.stopLoading");
    setLoading(false);
}

void Engine::restartEngine() {
    m_restart = false;
    stopProcess();
    setState("idle");
    if (m_url.isEmpty() || activeTabHome()) {
        emit note(trKey("note_engine_reset"));
        return;
    }
    m_wanted = m_url;
    launch();
}

void Engine::shutdown() {
    m_restart = false;
    m_pendingInitialNav = false;
    m_pendingSaves.clear();
    m_downloadReadyTimer->stop();
    m_browserReconnectTimer->stop();
    clearPendingTabSnapshot();
    clearFullscreen();
    closeFilePicker();
    m_wanted.clear();
    stopProcess();
    m_attached = false;
    m_url.clear();
    m_title.clear();
    m_historyIndex = -1;
    m_entries.clear();
    emit pageChanged();
    emit historyChanged();
    setLoading(false);
    setState("idle");
}

// ---- Settings ------------------------------------------------------------

void Engine::setSearchEngine(const QString &id) {
    const QString next = QLatin1String(kSearches[searchIndex(id)].id);
    if (m_searchEngine == next)
        return;
    m_searchEngine = next;
    saveLibrary();
    emit libraryChanged();
    emit note(trKey1("note_search_switched", searchLabel()));
}

void Engine::setDesktop(bool enabled) {
    if (m_desktop == enabled)
        return;
    m_desktop = enabled;
    saveLibrary();
    emit settingsChanged();
    if (m_attached && !activeTabHome()) {
        applyUserAgentAndViewport();
        reload();
    }
    emit note(enabled ? trKey("note_desktop_on") : trKey("note_desktop_off"));
}

void Engine::setNightMode(bool enabled) {
    if (m_nightMode == enabled)
        return;
    m_nightMode = enabled;
    saveLibrary();
    applyTheme();
    emit settingsChanged();
    applyNightMode();
    emit note(enabled ? trKey("note_night_on") : trKey("note_night_off"));
}

void Engine::setNoImages(bool enabled) {
    if (m_noImages == enabled)
        return;
    m_noImages = enabled;
    saveLibrary();
    emit settingsChanged();
    emit note(enabled ? trKey("note_noimages_on") : trKey("note_noimages_off"));
    if (m_state != "idle")
        restartEngine();
}

void Engine::setZoom(int percent) {
    if (percent != 80 && percent != 90 && percent != 100
        && percent != 110 && percent != 125 && percent != 150)
        percent = 100;
    if (m_zoom == percent)
        return;
    m_zoom = percent;
    saveLibrary();
    emit settingsChanged();
    applyZoom();
    emit note(trKey1("note_zoom_fmt", QString::number(percent)));
}

void Engine::setVerifyCerts(bool enabled) {
    if (m_verifyCerts == enabled)
        return;
    m_verifyCerts = enabled;
    saveLibrary();
    emit settingsChanged();
    if (m_state != "idle")
        restartEngine();
}

// ---- History, Bookmarks & Suggestions ------------------------------------

QVariantList Engine::topBookmarks(int limit) const {
    QVariantList out;
    const int n = qMin(limit, m_bookmarks.size());
    for (int i = 0; i < n; ++i)
        out.append(m_bookmarks.at(i));
    return out;
}

QVariantList Engine::suggest(const QString &query) const {
    const QString needle = query.trimmed().toLower();
    QVariantList out;
    if (needle.isEmpty())
        return out;
    QStringList seen;

    for (int i = 0; i < m_bookmarks.size() && out.size() < 3; ++i) {
        const QVariantMap item = m_bookmarks.at(i).toMap();
        const QString u = item.value("url").toString();
        const QString t = item.value("title").toString();
        if (u.toLower().contains(needle) || t.toLower().contains(needle)) {
            QVariantMap row = item;
            row.insert("kind", QString("bookmark"));
            out.append(row);
            seen.append(u);
        }
    }
    for (int i = 0; i < m_visits.size() && out.size() < 6; ++i) {
        const QVariantMap item = m_visits.at(i).toMap();
        const QString u = item.value("url").toString();
        if (seen.contains(u))
            continue;
        const QString t = item.value("title").toString();
        if (u.toLower().contains(needle) || t.toLower().contains(needle)) {
            QVariantMap row = item;
            row.insert("kind", QString("history"));
            out.append(row);
            seen.append(u);
        }
    }
    return out;
}

void Engine::recordVisit(const QString &url, const QString &title) {
    if (!url.startsWith("http://") && !url.startsWith("https://"))
        return;
    if (!m_visits.isEmpty()) {
        const QVariantMap first = m_visits.at(0).toMap();
        if (first.value("url").toString() == url) {
            const QString existing = first.value("title").toString();
            const QString nextTitle = title.isEmpty() ? existing : title;
            if (nextTitle == existing)
                return;
        }
    }
    const QString cleanTitle = title.isEmpty() ? url : title;
    // Deduplicate recent identical URL to keep history clean & ordered by recency.
    for (int i = 0; i < m_visits.size(); ++i) {
        if (m_visits.at(i).toMap().value("url").toString() == url) {
            const QString existingTitle = m_visits.at(i).toMap().value("title").toString();
            QVariantMap updated;
            updated.insert("url", url);
            updated.insert("title", (!title.isEmpty()) ? title : existingTitle);
            updated.insert("at", QDateTime::currentMSecsSinceEpoch());
            m_visits.removeAt(i);
            m_visits.prepend(updated);
            saveLibrary();
            emit libraryChanged();
            return;
        }
    }
    QVariantMap item;
    item.insert("url", url);
    item.insert("title", cleanTitle);
    item.insert("at", QDateTime::currentMSecsSinceEpoch());
    m_visits.prepend(item);
    while (m_visits.size() > 300)
        m_visits.removeLast();
    saveLibrary();
    emit libraryChanged();
}

void Engine::noteTitle(const QString &title) {
    if (title.isEmpty() || m_visits.isEmpty())
        return;
    for (int i = 0; i < qMin(5, m_visits.size()); ++i) {
        QVariantMap item = m_visits.at(i).toMap();
        if (item.value("url").toString() == m_url) {
            if (item.value("title").toString() == title)
                return;
            item.insert("title", title);
            m_visits[i] = item;
            saveLibrary();
            emit libraryChanged();
            return;
        }
    }
}

void Engine::removeVisit(const QString &url) {
    for (int i = m_visits.size() - 1; i >= 0; --i) {
        if (m_visits.at(i).toMap().value("url").toString() == url)
            m_visits.removeAt(i);
    }
    saveLibrary();
    emit libraryChanged();
}

void Engine::clearVisits() {
    m_visits.clear();
    saveLibrary();
    emit libraryChanged();
    emit note(trKey("note_history_cleared"));
}

void Engine::toggleBookmark() {
    if (m_url.isEmpty() || activeTabHome())
        return;
    if (bookmarked()) {
        removeBookmark(m_url);
        emit note(trKey("note_bookmark_removed"));
    } else {
        addBookmark();
    }
}

void Engine::addBookmark() {
    if (m_url.isEmpty() || activeTabHome() || bookmarked())
        return;
    QString title = m_title;
    if (title.isEmpty() && !m_visits.isEmpty()
        && m_visits.first().toMap().value("url").toString() == m_url) {
        title = m_visits.first().toMap().value("title").toString();
    }
    if (title.isEmpty())
        title = m_url;
    QVariantMap item;
    item.insert("url", m_url);
    item.insert("title", title);
    m_bookmarks.prepend(item);
    saveLibrary();
    emit libraryChanged();
    emit note(trKey("note_bookmark_added"));
}

void Engine::removeBookmark(const QString &url) {
    for (int i = m_bookmarks.size() - 1; i >= 0; --i) {
        if (m_bookmarks.at(i).toMap().value("url").toString() == url)
            m_bookmarks.removeAt(i);
    }
    saveLibrary();
    emit libraryChanged();
}

// ---- Downloads, External Media & Native File Picker ----------------------

void Engine::emitDownloadsChanged(bool force) {
    if (force || !m_downloadEmitClock.isValid() || m_downloadEmitClock.elapsed() >= 250) {
        m_downloadEmitClock.start();
        emit downloadsChanged();
    }
}

int Engine::findDownloadIndex(const QString &id) const {
    if (id.isEmpty())
        return -1;
    for (int i = 0; i < m_downloads.size(); ++i) {
        const QVariantMap item = m_downloads.at(i).toMap();
        if (item.value("id").toString() == id || item.value("guid").toString() == id)
            return i;
    }
    return -1;
}

QString Engine::uniqueDownloadPath(const QString &name, const QString &excludeId) const {
    const QString safe = sanitizeFileName(name);
    const QFileInfo info(safe);
    const QString rawSuffix = info.suffix();
    QString base;
    QString suffixWithDot;
    if (isPlausibleExtension(rawSuffix)) {
        base = info.completeBaseName();
        suffixWithDot = "." + rawSuffix;
    } else {
        base = safe;
    }
    if (base.isEmpty())
        base = QLatin1String("download");
    const int maxBaseBytes = qMax(16, 185 - suffixWithDot.toUtf8().size());
    base = truncateUtf8Safe(base, maxBaseBytes);
    if (base.isEmpty())
        base = QLatin1String("download");

    QSet<QString> activePaths;
    for (int i = 0; i < m_downloads.size(); ++i) {
        const QVariantMap item = m_downloads.at(i).toMap();
        if (item.value("state").toString() != "inProgress")
            continue;
        const QString itemId = item.value("id").toString();
        const QString itemGuid = item.value("guid").toString();
        if (!excludeId.isEmpty() && (itemId == excludeId || itemGuid == excludeId))
            continue;
        const QString p = item.value("path").toString();
        if (!p.isEmpty())
            activePaths.insert(p);
    }

    QString path = m_downloadFolder + "/" + base + suffixWithDot;
    for (int n = 1; QFile::exists(path) || activePaths.contains(path); ++n)
        path = QString("%1/%2-%3%4").arg(m_downloadFolder, base).arg(n).arg(suffixWithDot);
    return path;
}

void Engine::downloadEvent(const QString &method, const QVariantMap &params) {
    const QString guid = params.value("guid").toString();
    if (method == "Browser.downloadWillBegin") {
        restorePendingDownloadTab();
        QVariantMap item;
        item.insert("id", guid);
        item.insert("guid", guid);
        const QString dlUrl = params.value("url").toString();
        const QString storedUrl = dlUrl.startsWith(QLatin1String("data:"), Qt::CaseInsensitive)
            ? dlUrl.left(120) : dlUrl;
        item.insert("url", storedUrl);
        const QString suggested = params.value("suggestedFilename").toString();
        QString cleanName;
        if (!suggested.isEmpty()) {
            cleanName = sanitizeFileName(suggested);
        } else if (dlUrl.startsWith(QLatin1String("data:"), Qt::CaseInsensitive)) {
            const int comma = dlUrl.indexOf(',');
            const QString mime = (comma > 5) ? dlUrl.mid(5, comma - 5).section(';', 0, 0).trimmed() : QString();
            const QString ext = extFromMime(mime);
            cleanName = ext.isEmpty() ? QString("download") : ("download." + ext);
        } else if (dlUrl.startsWith(QLatin1String("blob:"), Qt::CaseInsensitive)) {
            cleanName = QString("download");
        } else {
            cleanName = nameFromUrl(QUrl(dlUrl));
        }
        item.insert("filename", cleanName);
        item.insert("path", m_downloadFolder + "/" + guid);
        item.insert("received", qint64(0));
        item.insert("total", qint64(0));
        item.insert("state", QString("inProgress"));
        m_downloads.prepend(item);
        while (m_downloads.size() > 60)
            m_downloads.removeLast();
        saveLibrary();
        emitDownloadsChanged(true);
        emit note(trKey1("note_download_started", cleanName));
        log("download began: " + cleanName + " " + storedUrl);
        return;
    }
    if (method != "Browser.downloadProgress")
        return;
    const QString state = params.value("state").toString();
    const int idx = findDownloadIndex(guid);
    if (idx < 0) {
        if (state == "canceled") {
            m_userCanceledDownloads.remove(guid);
            const QString guidPath = m_downloadFolder + "/" + guid;
            QFile::remove(guidPath);
            QFile::remove(guidPath + ".crdownload");
        }
        return;
    }
    QVariantMap item = m_downloads.at(idx).toMap();
    const bool wasRunning = item.value("state").toString() == "inProgress";
    if (!wasRunning)
        return;
    item.insert("received", params.value("receivedBytes").toLongLong());
    item.insert("total", params.value("totalBytes").toLongLong());

    if (wasRunning && state == "completed") {
        const QString wantedName = item.value("filename").toString();
        const QString guidPath = m_downloadFolder + "/" + guid;
        const QString srcPath = QFile::exists(guidPath) ? guidPath : (guidPath + ".crdownload");
        const QString finalPath = uniqueDownloadPath(wantedName, guid);
        bool moved = QFile::rename(srcPath, finalPath);
        if (!moved && QFile::exists(srcPath)) {
            if (QFile::exists(finalPath))
                QFile::remove(finalPath);
            if (QFile::copy(srcPath, finalPath)) {
                QFile::remove(srcPath);
                moved = true;
            }
        }
        if (!moved && QFile::exists(srcPath)) {
            const QString rawExt = QFileInfo(wantedName).suffix();
            const QString ext = isPlausibleExtension(rawExt) ? ("." + rawExt) : QString();
            const QString asciiPath = uniqueDownloadPath(
                QString("download-%1%2").arg(QDateTime::currentMSecsSinceEpoch()).arg(ext), guid);
            moved = QFile::rename(srcPath, asciiPath);
            if (!moved && QFile::copy(srcPath, asciiPath)) {
                QFile::remove(srcPath);
                moved = true;
            }
            if (moved) {
                item.insert("path", asciiPath);
                item.insert("filename", QFileInfo(asciiPath).fileName());
            } else {
                log("could not move download " + srcPath + " to " + finalPath);
            }
        } else if (moved) {
            item.insert("path", finalPath);
            item.insert("filename", QFileInfo(finalPath).fileName());
        }
        if (moved) {
            item.insert("state", QString("completed"));
            emit note(trKey1("note_download_done", item.value("filename").toString()));
            log("download completed: " + item.value("path").toString());
        } else if (!QFile::exists(srcPath)) {
            item.insert("state", QString("failed"));
            emit note(trKey("note_download_no_disk"));
            log("download missing after complete: " + srcPath);
        } else {
            item.insert("state", QString("completed"));
            emit note(trKey1("note_download_done", item.value("filename").toString()));
            log("download completed (unrenamed): " + item.value("path").toString());
        }
    } else if (wasRunning && state == "canceled") {
        const bool userCanceled = m_userCanceledDownloads.remove(guid);
        const QString guidPath = m_downloadFolder + "/" + guid;
        QFile::remove(guidPath);
        QFile::remove(guidPath + ".crdownload");
        if (userCanceled) {
            item.insert("state", QString("canceled"));
            emit note(trKey1("note_download_canceled", item.value("filename").toString()));
        } else {
            item.insert("state", QString("failed"));
            emit note(trKey1("note_download_failed", item.value("filename").toString()));
        }
    } else {
        item.insert("state", state);
    }

    m_downloads[idx] = item;
    if (item.value("state").toString() != "inProgress") {
        saveLibrary();
        emitDownloadsChanged(true);
    } else {
        emitDownloadsChanged(false);
    }
}

void Engine::triggerInPageDownload(const QString &url, const QString &suggestedName, bool isBlob) {
    if (!m_attached) {
        emit note(trKey("note_engine_not_ready_dl"));
        return;
    }
    const QString fn = isBlob ? QLatin1String("saveBlob") : QLatin1String("triggerDownload");
    const QString expr = QString("window.__bb&&window.__bb.%1(%2,%3)")
        .arg(fn, jsQuote(url), jsQuote(suggestedName));
    evaluate(expr, QString(), true);
}

void Engine::saveResource(const QString &url, const QString &suggestedName) {
    if (url.isEmpty())
        return;
    QDir().mkpath(m_downloadFolder);

    if (url == QLatin1String("__bb_big_data__") || url == QLatin1String("__bb_big_media__")) {
        triggerInPageDownload(url, suggestedName, false);
        return;
    }

    if (url.startsWith(QLatin1String("data:"), Qt::CaseInsensitive)) {
        const QString id = "r" + QString::number(m_nextSaveId++);
        const QByteArray raw = url.toUtf8();
        const int comma = raw.indexOf(',');
        if (comma < 5) {
            emit note(trKey("note_invalid_data_uri"));
            return;
        }
        const QByteArray header = raw.mid(5, comma - 5);
        QByteArray body = percentDecodeStrict(raw.mid(comma + 1));
        if (dataUriHasBase64(header))
            body = QByteArray::fromBase64(body);
        if (body.isEmpty()) {
            emit note(trKey("note_empty_data_uri"));
            return;
        }
        const QString mime = QString::fromUtf8(header.split(';').first()).trimmed();
        QString ext = extFromMime(mime);
        if (ext.isEmpty()) {
            ext = mime.section('/', 1).section('+', 0, 0).toLower();
            if (!isPlausibleExtension(ext))
                ext = QLatin1String("bin");
        }
        const QString base = mime.startsWith("image/", Qt::CaseInsensitive) ? QLatin1String("image")
            : mime.startsWith("audio/", Qt::CaseInsensitive) ? QLatin1String("audio")
            : mime.startsWith("video/", Qt::CaseInsensitive) ? QLatin1String("video")
            : QLatin1String("download");
        const QString wanted = suggestedName.isEmpty() ? (base + "." + ext) : suggestedName;
        const QString path = uniqueDownloadPath(wanted, id);
        QFile file(path);
        const bool ok = file.open(QIODevice::WriteOnly | QIODevice::Truncate)
            && file.write(body) == body.size();
        file.close();
        if (!ok)
            QFile::remove(path);
        QVariantMap item;
        item.insert("id", id);
        item.insert("url", url.left(120));
        item.insert("filename", QFileInfo(path).fileName());
        item.insert("path", path);
        item.insert("received", qint64(body.size()));
        item.insert("total", qint64(body.size()));
        item.insert("state", ok ? QString("completed") : QString("failed"));
        m_downloads.prepend(item);
        while (m_downloads.size() > 60)
            m_downloads.removeLast();
        saveLibrary();
        emitDownloadsChanged(true);
        emit note(ok ? trKey1("note_saved_file", item.value("filename").toString())
                     : trKey("note_save_failed"));
        return;
    }

    if (url.startsWith(QLatin1String("blob:"), Qt::CaseInsensitive)) {
        triggerInPageDownload(url, suggestedName, true);
        return;
    }

    const QUrl parsed(url);
    const QString scheme = parsed.scheme().toLower();
    if (scheme != "http" && scheme != "https") {
        emit note(trKey("note_cannot_download"));
        return;
    }
    if (!m_attached || m_mainFrameId.isEmpty()) {
        if (m_state == "idle" || m_state == "stopped" || m_state == "failed")
            launch();
        if (m_state == "failed")
            return;
        m_pendingSaves.append(qMakePair(url, suggestedName));
        emit note(trKey("note_starting_for_dl"));
        return;
    }

    if (m_downloadReady && !activeTabHome() && !m_lastLoadFailed && sameOriginUrls(url, m_url)) {
        triggerInPageDownload(url, suggestedName, false);
        return;
    }

    const QString id = "r" + QString::number(m_nextSaveId++);
    const QString initialName = suggestedName.isEmpty() ? nameFromUrl(parsed) : sanitizeFileName(suggestedName);
    const QString path = uniqueDownloadPath(initialName, id);
    QVariantMap item;
    item.insert("id", id);
    item.insert("url", url);
    item.insert("filename", QFileInfo(path).fileName());
    item.insert("path", path);
    item.insert("received", qint64(0));
    item.insert("total", qint64(0));
    item.insert("state", QString("inProgress"));
    m_downloads.prepend(item);
    while (m_downloads.size() > 60)
        m_downloads.removeLast();
    emitDownloadsChanged(true);
    emit note(trKey1("note_saving_started", item.value("filename").toString()));

    QVariantMap options;
    options.insert("disableCache", false);
    options.insert("includeCredentials", true);
    QVariantMap params;
    params.insert("frameId", m_mainFrameId);
    params.insert("url", url);
    params.insert("options", options);
    const int callId = m_devtools->call("Network.loadNetworkResource", params);
    if (callId < 0)
        finishSaved(id, trKey("note_conn_lost"));
    else
        m_saves.insert(callId, QStringList() << id << QString());
}

void Engine::readSavedChunk(const QString &id, const QString &stream) {
    QVariantMap params;
    params.insert("handle", stream);
    params.insert("size", 131072);
    const int callId = m_devtools->call("IO.read", params);
    if (callId < 0)
        finishSaved(id, trKey("note_read_interrupted"));
    else
        m_saves.insert(callId, QStringList() << id << stream);
}

void Engine::closeSaveFile(const QString &id) {
    QFile *file = m_saveFiles.take(id);
    if (file) {
        file->close();
        delete file;
    }
}

void Engine::closeIoStream(const QString &stream) {
    if (stream.isEmpty() || !m_attached)
        return;
    QVariantMap params;
    params.insert("handle", stream);
    m_devtools->call("IO.close", params);
}

void Engine::finishSaved(const QString &id, const QString &error) {
    closeSaveFile(id);
    const QString stream = m_saveStreams.take(id);
    if (!error.isEmpty())
        closeIoStream(stream);
    const int idx = findDownloadIndex(id);
    if (idx < 0)
        return;
    QVariantMap item = m_downloads.at(idx).toMap();
    if (item.value("state").toString() != "inProgress")
        return;
    item.insert("state", error.isEmpty() ? QString("completed") : QString("failed"));
    if (error.isEmpty() || item.value("total").toLongLong() <= 0)
        item.insert("total", item.value("received"));
    m_downloads[idx] = item;
    if (!error.isEmpty())
        QFile::remove(item.value("path").toString());
    saveLibrary();
    emitDownloadsChanged(true);
    emit note(error.isEmpty()
                  ? trKey1("note_saved_file", item.value("filename").toString())
                  : trKey1("note_save_failed_err", error));
}

void Engine::failAllActiveSaves(const QString &reason) {
    QStringList ids;
    for (int i = 0; i < m_downloads.size(); ++i) {
        const QVariantMap item = m_downloads.at(i).toMap();
        const QString id = item.value("id").toString();
        if (id.startsWith("r") && item.value("state").toString() == "inProgress")
            ids.append(id);
    }
    m_saves.clear();
    m_saveStreams.clear();
    for (int i = 0; i < ids.size(); ++i)
        finishSaved(ids.at(i), reason);
}

void Engine::failAllInProgressNativeDownloads() {
    bool changed = false;
    const QString dlPrefix = m_downloadFolder + "/";
    for (int i = 0; i < m_downloads.size(); ++i) {
        QVariantMap item = m_downloads.at(i).toMap();
        if (item.value("state").toString() != "inProgress")
            continue;
        item.insert("state", QString("failed"));
        const QString guid = item.value("guid").toString();
        if (!guid.isEmpty()) {
            QFile::remove(dlPrefix + guid);
            QFile::remove(dlPrefix + guid + ".crdownload");
        }
        m_downloads[i] = item;
        changed = true;
    }
    m_userCanceledDownloads.clear();
    if (changed) {
        saveLibrary();
        emitDownloadsChanged(true);
    }
}

void Engine::cancelDownload(const QString &id) {
    const int idx = findDownloadIndex(id);
    if (idx < 0)
        return;
    QVariantMap item = m_downloads.at(idx).toMap();
    if (item.value("state").toString() != "inProgress")
        return;
    if (id.startsWith("r")) {
        item.insert("state", QString("canceled"));
        m_downloads[idx] = item;
        closeSaveFile(id);
        closeIoStream(m_saveStreams.take(id));
        QFile::remove(item.value("path").toString());
        saveLibrary();
        emitDownloadsChanged(true);
        emit note(trKey1("note_download_canceled", item.value("filename").toString()));
        return;
    }
    m_userCanceledDownloads.insert(id);
    QVariantMap params;
    params.insert("guid", id);
    if (m_downloadTools->call("Browser.cancelDownload", params) < 0) {
        m_userCanceledDownloads.remove(id);
        item.insert("state", QString("canceled"));
        m_downloads[idx] = item;
        const QString guidPath = m_downloadFolder + "/" + id;
        QFile::remove(guidPath);
        QFile::remove(guidPath + ".crdownload");
        saveLibrary();
        emitDownloadsChanged(true);
        emit note(trKey1("note_download_canceled", item.value("filename").toString()));
    }
}

void Engine::retryDownload(const QString &id) {
    const int idx = findDownloadIndex(id);
    if (idx < 0)
        return;
    const QVariantMap item = m_downloads.at(idx).toMap();
    const QString st = item.value("state").toString();
    if (st != "failed" && st != "canceled")
        return;
    const QString url = item.value("url").toString();
    if (!url.startsWith("http://", Qt::CaseInsensitive)
        && !url.startsWith("https://", Qt::CaseInsensitive)) {
        emit note(trKey("note_retry_unsupported"));
        return;
    }
    saveResource(url, item.value("filename").toString());
}

void Engine::invokeDownloadOpen(const QString &path, bool fallbackView, bool alreadyRetried) {
    if (!m_invokeManager)
        return;
    if (!alreadyRetried && (m_cardOpen || m_filePickerOpen || !m_invokeMeta.isEmpty()))
        return;
    bb::system::InvokeRequest request;
    request.setAction(fallbackView ? QLatin1String("bb.action.VIEW") : QLatin1String("bb.action.OPEN"));
    request.setUri(QUrl::fromLocalFile(path));
    if (!fallbackView) {
        const QString mime = canonicalMimeForExtension(QFileInfo(path).suffix());
        if (!mime.isEmpty())
            request.setMimeType(mime);
    }
    setCardOpen(true);
    bb::system::InvokeTargetReply *reply = m_invokeManager->invoke(request);
    if (!reply) {
        setCardOpen(false);
        emit note(trKey("note_open_app_failed"));
        return;
    }
    InvokeMeta meta;
    meta.kind = QLatin1String("download");
    meta.path = path;
    meta.retried = alreadyRetried;
    m_invokeMeta.insert(reply, meta);
    connect(reply, SIGNAL(finished()), this, SLOT(onInvokeFinished()));
}

void Engine::openDownload(const QString &id) {
    const int idx = findDownloadIndex(id);
    if (idx < 0)
        return;
    const QVariantMap item = m_downloads.at(idx).toMap();
    if (item.value("state").toString() != "completed")
        return;
    const QString path = item.value("path").toString();
    if (path.isEmpty() || !QFile::exists(path)) {
        emit note(trKey("note_file_missing"));
        return;
    }
    invokeDownloadOpen(path, false, false);
}

void Engine::openExternalMedia(const QString &url, const QString &kind) {
    if (!m_invokeManager || m_cardOpen || m_filePickerOpen || !m_invokeMeta.isEmpty())
        return;
    if (!url.startsWith("http://", Qt::CaseInsensitive)
        && !url.startsWith("https://", Qt::CaseInsensitive)) {
        emit note(trKey("note_media_http_only"));
        return;
    }
    if (m_attached)
        evaluate("window.__bb&&window.__bb.pauseAllMedia()");

    QUrl uri = QUrl::fromEncoded(url.toUtf8());
    if (!uri.isValid())
        uri = QUrl(url);
    bb::system::InvokeRequest request;
    request.setTarget(QLatin1String("sys.mediaplayer.previewer"));
    request.setAction(QLatin1String("bb.action.VIEW"));
    request.setUri(uri);
    const QString mime = canonicalMimeForExtension(QFileInfo(uri.path()).suffix());
    if (!mime.isEmpty())
        request.setMimeType(mime);
    else if (kind == "audio")
        request.setMimeType(QLatin1String("audio/*"));
    else
        request.setMimeType(QLatin1String("video/*"));

    setCardOpen(true);
    bb::system::InvokeTargetReply *reply = m_invokeManager->invoke(request);
    if (!reply) {
        setCardOpen(false);
        emit note(trKey("note_player_launch_failed"));
        return;
    }
    InvokeMeta meta;
    meta.kind = QLatin1String("media");
    meta.path = url;
    meta.retried = true;
    m_invokeMeta.insert(reply, meta);
    connect(reply, SIGNAL(finished()), this, SLOT(onInvokeFinished()));
}

void Engine::drainPendingSaves() {
    if (!m_attached || m_mainFrameId.isEmpty() || m_pendingSaves.isEmpty())
        return;
    const QList<QPair<QString, QString> > queue = m_pendingSaves;
    m_pendingSaves.clear();
    for (int i = 0; i < queue.size(); ++i)
        saveResource(queue.at(i).first, queue.at(i).second);
}

void Engine::invokeExternalUri(const QString &uri, const QString &action, bool alreadyRetried) {
    if (!m_invokeManager || uri.isEmpty() || !isExternalProtocolUri(uri))
        return;
    if (!alreadyRetried && (m_cardOpen || m_filePickerOpen || !m_invokeMeta.isEmpty()))
        return;
    QUrl parsed = QUrl::fromEncoded(uri.toUtf8());
    if (!parsed.isValid())
        parsed = QUrl(uri);
    bb::system::InvokeRequest request;
    request.setAction(action);
    request.setUri(parsed);
    setCardOpen(true);
    bb::system::InvokeTargetReply *reply = m_invokeManager->invoke(request);
    if (!reply) {
        setCardOpen(false);
        emit note(trKey("note_uri_launch_failed"));
        return;
    }
    InvokeMeta meta;
    meta.kind = QLatin1String("uri");
    meta.path = uri;
    meta.retried = alreadyRetried;
    m_invokeMeta.insert(reply, meta);
    connect(reply, SIGNAL(finished()), this, SLOT(onInvokeFinished()));
}

void Engine::openExternalUri(const QString &uri) {
    invokeExternalUri(uri, QLatin1String("bb.action.OPEN"), false);
}

void Engine::shareText(const QString &text) {
    if (!m_invokeManager || text.isEmpty())
        return;
    if (m_cardOpen || m_filePickerOpen || !m_invokeMeta.isEmpty())
        return;
    bb::system::InvokeRequest request;
    request.setAction(QLatin1String("bb.action.SHARE"));
    request.setMimeType(QLatin1String("text/plain"));
    request.setData(text.toUtf8());
    setCardOpen(true);
    bb::system::InvokeTargetReply *reply = m_invokeManager->invoke(request);
    if (!reply) {
        setCardOpen(false);
        emit note(trKey("note_share_failed"));
        return;
    }
    InvokeMeta meta;
    meta.kind = QLatin1String("share");
    meta.retried = true;
    m_invokeMeta.insert(reply, meta);
    connect(reply, SIGNAL(finished()), this, SLOT(onInvokeFinished()));
}

void Engine::onInvokeFinished() {
    bb::system::InvokeTargetReply *reply = qobject_cast<bb::system::InvokeTargetReply*>(sender());
    if (!reply)
        return;
    const InvokeMeta meta = m_invokeMeta.take(reply);
    const bb::system::InvokeReplyError::Type err = reply->error();
    const bb::system::InvokeTarget::Type targetType = reply->targetType();
    reply->deleteLater();

    if (err != bb::system::InvokeReplyError::None) {
        if (meta.kind == "download" && !meta.retried && err == bb::system::InvokeReplyError::NoTarget) {
            invokeDownloadOpen(meta.path, true, true);
            return;
        }
        if (meta.kind == "uri" && !meta.retried && err == bb::system::InvokeReplyError::NoTarget) {
            QString fallback = QLatin1String("bb.action.VIEW");
            if (meta.path.startsWith("tel:", Qt::CaseInsensitive))
                fallback = QLatin1String("bb.action.DIAL");
            else if (meta.path.startsWith("mailto:", Qt::CaseInsensitive))
                fallback = QLatin1String("bb.action.SENDEMAIL");
            else if (meta.path.startsWith("sms:", Qt::CaseInsensitive))
                fallback = QLatin1String("bb.action.COMPOSE");
            invokeExternalUri(meta.path, fallback, true);
            return;
        }
        setCardOpen(false);
        if (meta.kind == "media")
            emit note(trKey("note_media_player_fallback"));
        else if (meta.kind == "uri")
            emit note(trKey("note_no_uri_app"));
        else if (meta.kind == "share")
            emit note(trKey("note_share_failed"));
        else
            emit note(trKey("note_no_file_app"));
        return;
    }
    const bool isCard = (targetType == bb::system::InvokeTarget::Card)
        || (meta.kind == "media" && targetType == bb::system::InvokeTarget::Unspecified);
    if (!isCard)
        setCardOpen(false);
}

void Engine::onChildCardDone(const bb::system::CardDoneMessage &) {
    setCardOpen(false);
}

void Engine::openPendingFilePicker() {
    if (!m_filePickerOpen || m_pendingFileNodeId <= 0 || !m_attached || m_filePicker) {
        if (!m_filePicker)
            setFilePickerOpen(false);
        return;
    }
    using namespace bb::cascades::pickers;
    m_filePicker = new FilePicker(this);
    m_filePicker->setTitle(trKey("picker_upload_title"));
    m_filePicker->setType(FileType::Picture | FileType::Document | FileType::Music | FileType::Video | FileType::Other);
    m_filePicker->setDefaultType(FileType::Other);
    m_filePicker->setMode(m_pendingFileMultiple ? FilePickerMode::PickerMultiple : FilePickerMode::Picker);
    connect(m_filePicker, SIGNAL(fileSelected(QStringList)),
            this, SLOT(onFilePickerSelected(QStringList)));
    connect(m_filePicker, SIGNAL(canceled()),
            this, SLOT(onFilePickerCanceled()));
    connect(m_filePicker, SIGNAL(error(bb::cascades::pickers::FilePickerError::Type)),
            this, SLOT(onFilePickerError(bb::cascades::pickers::FilePickerError::Type)));
    connect(m_filePicker, SIGNAL(pickerClosed()),
            this, SLOT(onFilePickerClosed()));
    m_filePicker->open();
}

void Engine::onFilePickerSelected(const QStringList &files) {
    const int nodeId = m_pendingFileNodeId;
    m_pendingFileNodeId = 0;
    QVariantList cleaned;
    for (int i = 0; i < files.size(); ++i) {
        QString p = files.at(i);
        if (p.startsWith("file://", Qt::CaseInsensitive)) {
            QUrl u = p.contains('%') ? QUrl::fromEncoded(p.toUtf8()) : QUrl(p);
            if (!u.isValid())
                u = QUrl(p);
            p = u.toLocalFile();
        }
        if (!p.isEmpty())
            cleaned.append(p);
    }
    if (nodeId > 0 && !cleaned.isEmpty() && m_attached) {
        QVariantMap params;
        params.insert("backendNodeId", nodeId);
        params.insert("files", cleaned);
        m_devtools->call("DOM.setFileInputFiles", params);
    }
    closeFilePicker();
}

void Engine::onFilePickerCanceled() {
    m_pendingFileNodeId = 0;
    closeFilePicker();
}

void Engine::onFilePickerError(bb::cascades::pickers::FilePickerError::Type error) {
    log(QString("file picker error %1").arg(int(error)));
    m_pendingFileNodeId = 0;
    closeFilePicker();
    emit note(trKey("note_picker_open_failed"));
}

void Engine::onFilePickerClosed() {
    closeFilePicker();
}

void Engine::closeFilePicker() {
    m_pendingFileNodeId = 0;
    m_pendingFileMultiple = false;
    if (m_filePicker) {
        bb::cascades::pickers::FilePicker *picker = m_filePicker;
        m_filePicker = 0;
        picker->disconnect(this);
        picker->close();
        picker->deleteLater();
    }
    setFilePickerOpen(false);
}

void Engine::removeDownload(const QString &id) {
    deleteDownload(id, false);
}

void Engine::deleteDownload(const QString &id, bool deleteFile) {
    const int idx = findDownloadIndex(id);
    if (idx < 0)
        return;
    const QVariantMap item = m_downloads.at(idx).toMap();
    if (item.value("state").toString() == "inProgress")
        cancelDownload(id);
    if (deleteFile) {
        const QString dlPrefix = m_downloadFolder + "/";
        const QString path = item.value("path").toString();
        if (path.startsWith(dlPrefix)) {
            QFile::remove(path);
            QFile::remove(path + ".crdownload");
        }
        const QString guid = item.value("guid").toString();
        if (!guid.isEmpty()) {
            QFile::remove(dlPrefix + guid);
            QFile::remove(dlPrefix + guid + ".crdownload");
        }
    }
    const int freshIdx = findDownloadIndex(id);
    if (freshIdx >= 0)
        m_downloads.removeAt(freshIdx);
    saveLibrary();
    emitDownloadsChanged(true);
    if (deleteFile)
        emit note(trKey("note_dl_and_file_deleted"));
}

void Engine::clearFinishedDownloads() {
    for (int i = m_downloads.size() - 1; i >= 0; --i) {
        if (m_downloads.at(i).toMap().value("state").toString() != "inProgress")
            m_downloads.removeAt(i);
    }
    saveLibrary();
    emitDownloadsChanged(true);
    emit note(trKey("note_dl_finished_cleared"));
}

// ---- Cache & Data --------------------------------------------------------

void Engine::clearCache() {
    if (m_attached) {
        m_devtools->call("Network.clearBrowserCache");
    } else if (!m_process || m_process->state() == QProcess::NotRunning) {
        const QString dataDir = QDir::homePath() + "/content_shell_data";
        removeDirRecursively(dataDir + "/Cache");
        removeDirRecursively(dataDir + "/Default/Cache");
        removeDirRecursively(dataDir + "/Code Cache");
        removeDirRecursively(dataDir + "/Default/Code Cache");
        removeDirRecursively(dataDir + "/GPUCache");
        removeDirRecursively(dataDir + "/DawnCache");
    } else {
        emit note(trKey("note_engine_busy_retry"));
        return;
    }
    emit note(trKey("note_cache_cleared"));
}

void Engine::clearCookies() {
    if (m_attached) {
        m_devtools->call("Network.clearBrowserCookies");
    } else if (!m_process || m_process->state() == QProcess::NotRunning) {
        const QString dataDir = QDir::homePath() + "/content_shell_data";
        static const char *const kCookieFiles[] = {
            "/Cookies", "/Cookies-journal", "/Cookies-wal", "/Cookies-shm",
            "/Network/Cookies", "/Network/Cookies-journal", "/Network/Cookies-wal", "/Network/Cookies-shm",
            "/Default/Cookies", "/Default/Cookies-journal",
            "/Default/Network/Cookies", "/Default/Network/Cookies-journal",
            "/Default/Network/Cookies-wal", "/Default/Network/Cookies-shm",
        };
        const int n = int(sizeof(kCookieFiles) / sizeof(kCookieFiles[0]));
        for (int i = 0; i < n; ++i)
            QFile::remove(dataDir + QLatin1String(kCookieFiles[i]));
    } else {
        emit note(trKey("note_engine_busy_retry"));
        return;
    }
    emit note(trKey("note_cookies_cleared"));
}

void Engine::clearAllData() {
    bool clearedBrowserData = true;
    if (m_attached) {
        m_devtools->call("Network.clearBrowserCache");
        m_devtools->call("Network.clearBrowserCookies");
    } else if (!m_process || m_process->state() == QProcess::NotRunning) {
        const QString dataDir = QDir::homePath() + "/content_shell_data";
        removeDirRecursively(dataDir + "/Cache");
        removeDirRecursively(dataDir + "/Default/Cache");
        removeDirRecursively(dataDir + "/Code Cache");
        removeDirRecursively(dataDir + "/Default/Code Cache");
        removeDirRecursively(dataDir + "/GPUCache");
        removeDirRecursively(dataDir + "/DawnCache");
        static const char *const kCookieFiles[] = {
            "/Cookies", "/Cookies-journal", "/Cookies-wal", "/Cookies-shm",
            "/Network/Cookies", "/Network/Cookies-journal", "/Network/Cookies-wal", "/Network/Cookies-shm",
            "/Default/Cookies", "/Default/Cookies-journal",
            "/Default/Network/Cookies", "/Default/Network/Cookies-journal",
            "/Default/Network/Cookies-wal", "/Default/Network/Cookies-shm",
        };
        const int n = int(sizeof(kCookieFiles) / sizeof(kCookieFiles[0]));
        for (int i = 0; i < n; ++i)
            QFile::remove(dataDir + QLatin1String(kCookieFiles[i]));
    } else {
        clearedBrowserData = false;
    }
    m_visits.clear();
    saveLibrary();
    emit libraryChanged();
    emit note(clearedBrowserData
                  ? trKey("note_all_cleared")
                  : trKey("note_all_partial_cleared"));
}

// ---- Find, Keyboard, Trackpad, Dialogs -----------------------------------

void Engine::findInPage(const QString &query, bool backwards) {
    if (!m_attached)
        return;
    evaluate(QString("window.__bb?window.__bb.find(%1,%2):{found:false,count:0}")
                 .arg(jsQuote(query), backwards ? "true" : "false"),
             "find");
}

void Engine::stopFind() {
    if (m_attached)
        evaluate("window.__bb&&window.__bb.stopFind()");
}

void Engine::keyEvent(const QString &type, const QVariantMap &fields) {
    QVariantMap params = fields;
    params.insert("type", type);
    m_devtools->call("Input.dispatchKeyEvent", params);
}

void Engine::typeText(const QString &text) {
    if (!m_attached || text.isEmpty())
        return;
    QVariantMap params;
    params.insert("text", text);
    m_devtools->call("Input.insertText", params);
}

void Engine::sendKey(int key) {
    if (!m_attached)
        return;
    struct Special { int key; int alt; const char *name; int vk; const char *text; };
    static const Special kSpecials[] = {
        {0xF008, 8,   "Backspace",  8,  0},
        {0xF00D, 13,  "Enter",      13, "\r"},
        {0xF009, 9,   "Tab",        9,  0},
        {0xF01B, 27,  "Escape",     27, 0},
        {0xF051, -1,  "ArrowLeft",  37, 0},
        {0xF052, -1,  "ArrowUp",    38, 0},
        {0xF053, -1,  "ArrowRight", 39, 0},
        {0xF054, -1,  "ArrowDown",  40, 0},
        {0xF050, -1,  "Home",       36, 0},
        {0xF057, -1,  "End",        35, 0},
        {0xF055, -1,  "PageUp",     33, 0},
        {0xF056, -1,  "PageDown",   34, 0},
        {0xF0FF, 127, "Delete",     46, 0},
    };
    const int n = int(sizeof(kSpecials) / sizeof(kSpecials[0]));
    for (int i = 0; i < n; ++i) {
        const Special &s = kSpecials[i];
        if (key != s.key && key != s.alt && !(s.vk == 13 && key == 10))
            continue;
        QVariantMap fields;
        fields.insert("key", QString::fromLatin1(s.name));
        fields.insert("code", QString::fromLatin1(s.name));
        fields.insert("windowsVirtualKeyCode", s.vk);
        fields.insert("nativeVirtualKeyCode", s.vk);
        if (s.text) {
            fields.insert("text", QString::fromLatin1(s.text));
            keyEvent("keyDown", fields);
        } else {
            keyEvent("rawKeyDown", fields);
        }
        fields.remove("text");
        keyEvent("keyUp", fields);
        return;
    }
    if (key < 0x20 || key >= 0xE000)
        return;
    const QString text = QString(QChar(key));
    int vk = 0;
    const QChar upper = QChar(key).toUpper();
    if ((upper >= 'A' && upper <= 'Z') || (upper >= '0' && upper <= '9') || key == ' ')
        vk = upper.unicode();
    QVariantMap fields;
    fields.insert("key", text);
    fields.insert("text", text);
    fields.insert("unmodifiedText", text);
    fields.insert("windowsVirtualKeyCode", vk);
    fields.insert("nativeVirtualKeyCode", vk);
    keyEvent("keyDown", fields);
    fields.remove("text");
    fields.remove("unmodifiedText");
    keyEvent("keyUp", fields);
}

void Engine::paste() {
    if (!m_attached)
        return;
    bb::system::Clipboard clipboard;
    const QString text = QString::fromUtf8(clipboard.value(QLatin1String("text/plain")));
    if (text.isEmpty()) {
        emit note(trKey("toast_clipboard_empty"));
        return;
    }
    typeText(text);
}

void Engine::scrollPage(double dx, double dy) {
    if (!m_attached || activeTabHome())
        return;
    // Q20 trackpad delta tuned for comfortable scrolling (faster in desktop viewport).
    const double scale = m_desktop ? 5.0 : 2.4;
    const double wheelX = dx * scale;
    const double wheelY = dy * scale;
    const qint64 ms = m_scrollClock.isValid() ? m_scrollClock.restart() : -1;
    if (ms < 0)
        m_scrollClock.start();
    if (ms < 0 || ms > kSwipeGapMs || m_glideTimer->isActive()) {
        m_scrollVX = 0.0;
        m_scrollVY = 0.0;
    } else {
        const double t = qMax<qint64>(ms, 4);
        m_scrollVX = 0.6 * wheelX / t + 0.4 * m_scrollVX;
        m_scrollVY = 0.6 * wheelY / t + 0.4 * m_scrollVY;
    }
    m_glideTimer->stop();
    wheel(wheelX, wheelY);
}

void Engine::endScroll() {
    if (!m_scrollClock.isValid() || m_scrollClock.elapsed() > kStillMs
        || qAbs(m_scrollVX) + qAbs(m_scrollVY) < kMinGlide) {
        return;
    }
    m_scrollClock.restart();
    m_glideTimer->start();
}

void Engine::glide() {
    if (!m_attached || activeTabHome()) {
        m_glideTimer->stop();
        return;
    }
    const double ms = qMax<qint64>(1, m_scrollClock.restart());
    const double left = qExp(-ms / kGlideMs);
    wheel(m_scrollVX * kGlideMs * (1.0 - left), m_scrollVY * kGlideMs * (1.0 - left));
    m_scrollVX *= left;
    m_scrollVY *= left;
    if (qAbs(m_scrollVX) + qAbs(m_scrollVY) < kMinGlide)
        m_glideTimer->stop();
}

void Engine::wheel(double dx, double dy) {
    const double cssW = m_desktop ? 980.0 : (viewWidth() / baseScaleFactor());
    const double cssH = m_desktop
        ? (980.0 * viewHeight() / qMax(1, viewWidth()))
        : (viewHeight() / baseScaleFactor());
    QVariantMap params;
    params.insert("type", QString("mouseWheel"));
    params.insert("x", cssW / 2.0);
    params.insert("y", cssH / 2.0);
    params.insert("deltaX", dx);
    params.insert("deltaY", dy);
    m_devtools->call("Input.dispatchMouseEvent", params);
}

void Engine::handleJsDialog(bool accept, const QString &promptText) {
    if (!m_attached)
        return;
    QVariantMap params;
    params.insert("accept", accept);
    if (!promptText.isEmpty())
        params.insert("promptText", promptText);
    m_devtools->call("Page.handleJavaScriptDialog", params);
}

// ---- Process Management --------------------------------------------------

void Engine::stopProcess() {
    m_probeTimer->stop();
    m_progressTimer->stop();
    m_historyTimer->stop();
    m_titleTimer->stop();
    m_glideTimer->stop();
    m_downloadReadyTimer->stop();
    m_browserReconnectTimer->stop();
    m_pendingInitialNav = false;
    m_downloadReady = false;
    clearPendingTabSnapshot();
    clearFullscreen();
    closeFilePicker();
    m_evals.clear();
    failAllActiveSaves(trKey("note_engine_stopped"));
    failAllInProgressNativeDownloads();
    m_attached = false;
    if (!m_process) {
        m_devtools->close();
        m_downloadTools->close();
        return;
    }
    m_stopping = true;
    m_process->disconnect(this);
    if (m_process->state() != QProcess::NotRunning) {
        if (m_devtools->call("Page.close") >= 0) {
            m_devtools->flush();
            m_process->waitForFinished(800);
        }
    }
    m_devtools->close();
    m_downloadTools->close();
    if (m_process->state() != QProcess::NotRunning) {
        m_process->terminate();
        if (!m_process->waitForFinished(1000)) {
            m_process->kill();
            m_process->waitForFinished(500);
        }
    }
    m_stopping = false;
}

void Engine::processFinished(int exitCode, QProcess::ExitStatus status) {
    log(QString("engine exited status=%1 code=%2").arg(int(status)).arg(exitCode));
    m_attached = false;
    m_downloadReady = false;
    m_pendingInitialNav = false;
    m_probeTimer->stop();
    m_progressTimer->stop();
    m_glideTimer->stop();
    m_downloadReadyTimer->stop();
    m_browserReconnectTimer->stop();
    clearPendingTabSnapshot();
    clearFullscreen();
    closeFilePicker();
    failAllActiveSaves(trKey("note_engine_exited"));
    failAllInProgressNativeDownloads();
    if (m_restart) {
        m_restart = false;
        setState("idle");
        ensureStarted();
        return;
    }
    if (!m_stopping && m_state == "starting") {
        m_pendingSaves.clear();
        setState("failed");
        emit note(trKey("note_engine_start_crash"));
    } else if (!m_stopping) {
        m_pendingSaves.clear();
        setLoading(false);
        setState("stopped");
    }
}

void Engine::processError(QProcess::ProcessError error) {
    log(QString("engine process error %1").arg(int(error)));
    if (error == QProcess::FailedToStart) {
        m_pendingSaves.clear();
        m_probeTimer->stop();
        setState("failed");
        emit note(trKey("note_engine_launch_failed"));
    }
}
