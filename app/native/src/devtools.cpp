#include "devtools.h"

#include <bb/data/JsonDataAccess>
#include <QCryptographicHash>
#include <QDateTime>
#include <QtGlobal>

namespace {

const char kHost[] = "127.0.0.1";
const char kWsGuid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

QVariant parseJson(const QByteArray &bytes) {
    bb::data::JsonDataAccess json;
    QVariant value = json.loadFromBuffer(bytes);
    return json.hasError() ? QVariant() : value;
}

QByteArray toJson(const QVariant &value) {
    bb::data::JsonDataAccess json;
    QByteArray bytes;
    json.saveToBuffer(value, &bytes);
    return bytes;
}

int bodyOffset(const QByteArray &response, int *length) {
    const int end = response.indexOf("\r\n\r\n");
    if (end < 0)
        return -1;
    *length = -1;
    const QList<QByteArray> lines = response.left(end).split('\n');
    for (int i = 0; i < lines.size(); ++i) {
        const QByteArray &line = lines.at(i);
        const int colon = line.indexOf(':');
        if (colon > 0 && line.left(colon).trimmed().toLower() == "content-length")
            *length = line.mid(colon + 1).trimmed().toInt();
    }
    return end + 4;
}

}  // namespace

DevTools::DevTools(QObject *parent)
    : QObject(parent),
      m_port(0),
      m_http(0),
      m_httpDone(false),
      m_ws(0),
      m_handshaken(false),
      m_nextId(1) {
    qsrand(uint(QDateTime::currentMSecsSinceEpoch() & 0xffffffff));
}

void DevTools::setPort(int port) {
    m_port = port;
}

bool DevTools::isAttached() const {
    return m_ws && m_handshaken;
}

bool DevTools::isConnecting() const {
    return m_ws && !m_handshaken;
}

void DevTools::listTargets() {
    beginHttp("/json/list");
}

void DevTools::fetchVersion() {
    beginHttp("/json/version");
}

void DevTools::beginHttp(const QByteArray &path) {
    if (m_http) {
        if (!m_httpTimer.isValid() || m_httpTimer.elapsed() < 5000)
            return;
        QTcpSocket *stale = m_http;
        m_http = 0;
        m_httpDone = true;
        stale->disconnect(this);
        stale->abort();
        stale->deleteLater();
    }
    m_httpPath = path;
    m_httpBuffer.clear();
    m_httpDone = false;
    m_httpTimer.start();
    m_http = new QTcpSocket(this);
    connect(m_http, SIGNAL(connected()), this, SLOT(httpConnected()));
    connect(m_http, SIGNAL(readyRead()), this, SLOT(httpReadyRead()));
    connect(m_http, SIGNAL(disconnected()), this, SLOT(httpFinished()));
    connect(m_http, SIGNAL(error(QAbstractSocket::SocketError)), this, SLOT(httpFinished()));
    m_http->connectToHost(QLatin1String(kHost), m_port);
}

void DevTools::httpConnected() {
    QByteArray request = "GET " + m_httpPath + " HTTP/1.1\r\nHost: ";
    request += kHost;
    request += ':' + QByteArray::number(m_port) + "\r\nConnection: close\r\n\r\n";
    m_http->write(request);
}

void DevTools::httpReadyRead() {
    if (!m_http)
        return;
    m_httpBuffer += m_http->readAll();
    int length = -1;
    const int offset = bodyOffset(m_httpBuffer, &length);
    if (offset >= 0 && length >= 0 && m_httpBuffer.size() - offset >= length)
        httpFinished();
}

void DevTools::httpFinished() {
    if (!m_http || m_httpDone)
        return;
    m_httpDone = true;
    QTcpSocket *http = m_http;
    m_http = 0;
    http->disconnect(this);
    http->abort();
    http->deleteLater();

    int length = -1;
    const int offset = bodyOffset(m_httpBuffer, &length);
    QVariant body;
    if (offset >= 0 && m_httpBuffer.startsWith("HTTP/1.1 200")) {
        const QByteArray payload = (length >= 0) ? m_httpBuffer.mid(offset, length) : m_httpBuffer.mid(offset);
        body = parseJson(payload);
    }
    if (m_httpPath == "/json/version" && body.type() == QVariant::Map)
        emit versionFetched(body.toMap());
    else if (m_httpPath == "/json/list" && body.type() == QVariant::List)
        emit targetsListed(body.toList());
    else
        emit targetsFailed();
}

void DevTools::attach(const QString &path) {
    close();
    m_wsPath = path.toUtf8();
    m_wsBuffer.clear();
    m_fragments.clear();
    m_handshaken = false;
    QByteArray nonce(16, 0);
    for (int i = 0; i < nonce.size(); ++i)
        nonce[i] = char(qrand() & 0xff);
    m_wsKey = nonce.toBase64();

    m_ws = new QTcpSocket(this);
    connect(m_ws, SIGNAL(connected()), this, SLOT(wsConnected()));
    connect(m_ws, SIGNAL(readyRead()), this, SLOT(wsReadyRead()));
    connect(m_ws, SIGNAL(disconnected()), this, SLOT(wsClosed()));
    connect(m_ws, SIGNAL(error(QAbstractSocket::SocketError)), this, SLOT(wsClosed()));
    m_ws->connectToHost(QLatin1String(kHost), m_port);
}

void DevTools::wsConnected() {
    QByteArray request = "GET " + m_wsPath + " HTTP/1.1\r\n";
    request += "Host: " + QByteArray(kHost) + ':' + QByteArray::number(m_port) + "\r\n";
    request += "Upgrade: websocket\r\n";
    request += "Connection: Upgrade\r\n";
    request += "Sec-WebSocket-Key: " + m_wsKey + "\r\n";
    request += "Sec-WebSocket-Version: 13\r\n\r\n";
    m_ws->write(request);
}

void DevTools::sendFrame(int opcode, const QByteArray &payload) {
    if (!m_ws)
        return;
    const int n = payload.size();
    QByteArray frame;
    frame.reserve(n + 14);
    frame.append(char(0x80 | opcode));
    if (n < 126) {
        frame.append(char(0x80 | n));
    } else if (n < 65536) {
        frame.append(char(0x80 | 126));
        frame.append(char((n >> 8) & 0xff));
        frame.append(char(n & 0xff));
    } else {
        frame.append(char(0x80 | 127));
        for (int shift = 56; shift >= 0; shift -= 8)
            frame.append(char((quint64(n) >> shift) & 0xff));
    }
    char mask[4];
    for (int i = 0; i < 4; ++i)
        mask[i] = char(qrand() & 0xff);
    frame.append(mask, 4);
    for (int i = 0; i < n; ++i)
        frame.append(char(payload.at(i) ^ mask[i % 4]));
    m_ws->write(frame);
}

int DevTools::call(const QString &method, const QVariantMap &params) {
    if (!isAttached())
        return -1;
    const int id = m_nextId++;
    m_pending.insert(id, method);
    QVariantMap message;
    message.insert("id", id);
    message.insert("method", method);
    if (!params.isEmpty())
        message.insert("params", params);
    sendFrame(0x1, toJson(message));
    return id;
}

void DevTools::flush() {
    if (m_ws)
        m_ws->flush();
}

void DevTools::wsReadyRead() {
    if (!m_ws)
        return;
    m_wsBuffer += m_ws->readAll();
    if (!m_handshaken) {
        const int split = m_wsBuffer.indexOf("\r\n\r\n");
        if (split < 0)
            return;
        const QByteArray header = m_wsBuffer.left(split);
        m_wsBuffer.remove(0, split + 4);
        const QByteArray accept = QCryptographicHash::hash(
            m_wsKey + kWsGuid, QCryptographicHash::Sha1).toBase64();
        if (!header.startsWith("HTTP/1.1 101") || !header.contains(accept)) {
            wsClosed();
            return;
        }
        m_handshaken = true;
        emit attached();
    }
    while (m_ws && parseFrame()) {
    }
}

bool DevTools::parseFrame() {
    const QByteArray &b = m_wsBuffer;
    if (b.size() < 2)
        return false;
    const quint8 b0 = quint8(b.at(0));
    const quint8 b1 = quint8(b.at(1));
    const bool fin = (b0 & 0x80) != 0;
    const int opcode = b0 & 0x0f;
    const bool masked = (b1 & 0x80) != 0;
    quint64 length = b1 & 0x7f;
    int header = 2;
    if (length == 126) {
        if (b.size() < 4)
            return false;
        length = (quint64(quint8(b.at(2))) << 8) | quint8(b.at(3));
        header = 4;
    } else if (length == 127) {
        if (b.size() < 10)
            return false;
        length = 0;
        for (int i = 2; i < 10; ++i)
            length = (length << 8) | quint8(b.at(i));
        header = 10;
    }
    if (masked)
        header += 4;
    if (length > quint64(64 * 1024 * 1024)) {
        wsClosed();
        return false;
    }
    if (b.size() < header || quint64(b.size() - header) < length)
        return false;

    QByteArray payload = b.mid(header, int(length));
    if (masked) {
        for (int i = 0; i < payload.size(); ++i)
            payload[i] = char(payload.at(i) ^ b.at(header - 4 + (i % 4)));
    }
    m_wsBuffer.remove(0, header + int(length));

    switch (opcode) {
    case 0x0:
    case 0x1:
        m_fragments += payload;
        if (fin) {
            QByteArray message = m_fragments;
            m_fragments.clear();
            handleText(message);
        }
        break;
    case 0x8:
        wsClosed();
        return false;
    case 0x9:
        sendFrame(0xA, payload);
        break;
    default:
        break;
    }
    return true;
}

void DevTools::handleText(const QByteArray &text) {
    const QVariantMap message = parseJson(text).toMap();
    if (message.contains("id")) {
        const int id = message.value("id").toInt();
        const QString method = m_pending.take(id);
        if (message.contains("error")) {
            emit failed(id, method, message.value("error").toMap().value("message").toString());
            return;
        }
        emit replied(id, method, message.value("result").toMap());
        return;
    }
    if (message.contains("method")) {
        emit eventReceived(message.value("method").toString(), message.value("params").toMap());
    }
}

void DevTools::wsClosed() {
    close();
}

void DevTools::close() {
    if (m_http) {
        QTcpSocket *http = m_http;
        m_http = 0;
        m_httpDone = true;
        http->disconnect(this);
        http->abort();
        http->deleteLater();
    }
    if (m_ws) {
        QTcpSocket *ws = m_ws;
        m_ws = 0;
        ws->disconnect(this);
        ws->abort();
        ws->deleteLater();
        m_pending.clear();
        m_fragments.clear();
        m_wsBuffer.clear();
        m_handshaken = false;
        emit detached();
    } else {
        m_handshaken = false;
        m_pending.clear();
    }
}
