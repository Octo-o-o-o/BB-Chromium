#include "proxycontroller.h"

#include "netcheck.h"
#include "subscription.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>

#include <bb/data/JsonDataAccess>

#include <sys/stat.h>
#include <unistd.h>

#include <vector>

namespace {

bool atomicWrite(const QString &path, const QByteArray &data) {
    QString tmp = path + QString::fromLatin1(".tmp");
    QFile file(tmp);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    qint64 wrote = file.write(data);
    file.flush();
    int fd = file.handle();
    if (fd >= 0)
        ::fsync(fd);
    file.close();
    if (wrote != data.size()) {
        QFile::remove(tmp);
        return false;
    }
    ::chmod(tmp.toUtf8().constData(), 0600);
    if (::rename(tmp.toUtf8().constData(), path.toUtf8().constData()) != 0) {
        QFile::remove(tmp);
        return false;
    }
    return true;
}

QString jsonEscape(const QString &text) {
    QString out;
    for (int i = 0; i < text.size(); ++i) {
        QChar c = text.at(i);
        if (c == QLatin1Char('\\') || c == QLatin1Char('"'))
            out += QLatin1Char('\\');
        if (c == QLatin1Char('\n')) {
            out += QLatin1String("\\n");
            continue;
        }
        out += c;
    }
    return out;
}

bool allowedStatus(const std::string &message) {
    if (message.empty())
        return false;
    static const char *exact[] = {
        "没有节点", "节点过多", "这是分享链接列表，不是 Clash YAML",
        "订阅格式无法解析", "节点名称重复", "节点缺少名称",
        "不支持 YAML 锚点", "不支持 YAML 合并", "不支持字面块", "不支持 Tab 缩进",
        0
    };
    for (int i = 0; exact[i]; ++i) {
        if (message == exact[i])
            return true;
        std::string prefix = "：";
        // line-numbered form is checked below
        (void)prefix;
    }
    std::string mark = "\xe8\xa1\x8c\xef\xbc\x9a";
    size_t at = message.find(mark);
    if (at == std::string::npos)
        return false;
    std::string tail = message.substr(at + mark.size());
    for (int i = 3; exact[i]; ++i) {
        if (tail == exact[i])
            return true;
    }
    return false;
}

QString safeParseStatus(const std::string &message) {
    if (allowedStatus(message))
        return QString::fromUtf8(message.c_str());
    return QString::fromUtf8("解析失败");
}

bool badHost(const QString &host) {
    QByteArray utf = host.toUtf8();
    return hostForbidden(std::string(utf.constData(), utf.size()));
}

}  // namespace

ProxyController::ProxyController(Engine *engine, QObject *parent)
    : QObject(parent),
      m_engine(engine),
      m_net(new QNetworkAccessManager(this)),
      m_reply(0),
      m_refreshTimer(new QTimer(this)),
      m_proc(0),
      m_startTimer(new QTimer(this)),
      m_status(QString::fromUtf8("代理关闭")),
      m_enabled(false),
      m_ready(false),
      m_starting(false),
      m_sessionDirect(false),
      m_stopRequested(false),
      m_browserHooked(false),
      m_revision(0),
      m_mode(QLatin1String("rule")),
      m_rulesCustom(false) {
    if (m_engine)
        m_engine->setProxyLaunchHook(this);
    m_refreshTimer->setSingleShot(true);
    m_refreshTimer->setInterval(20000);
    connect(m_refreshTimer, SIGNAL(timeout()), this, SLOT(refreshTimedOut()));
    m_startTimer->setSingleShot(true);
    m_startTimer->setInterval(3000);
    connect(m_startTimer, SIGNAL(timeout()), this, SLOT(sidecarTimedOut()));
    connect(QCoreApplication::instance(), SIGNAL(aboutToQuit()), this, SLOT(stopSidecar()));
    QDir().mkpath(dataDir());
    loadProfile();
    if (tunnelWanted())
        startSidecar();
    else if (!m_enabled)
        setStatus(QString::fromUtf8("代理关闭"));
    else if (m_mode == QLatin1String("direct"))
        setStatus(QString::fromUtf8("当前为直连"));
    else
        setStatus(QString::fromUtf8("未选择节点，当前直连"));
}

ProxyController::~ProxyController() {
    stopSidecar();
}

QString ProxyController::dataDir() const {
    return QDir::homePath() + QString::fromLatin1("/bbchromium");
}

QString ProxyController::profilePath() const {
    return dataDir() + QString::fromLatin1("/proxy-profile.json");
}

QString ProxyController::runtimePath() const {
    return dataDir() + QString::fromLatin1("/proxy-runtime.json");
}

QString ProxyController::rulesPath() const {
    return dataDir() + QString::fromLatin1("/proxy-rules.txt");
}

bool ProxyController::tunnelWanted() const {
    return m_enabled && m_mode != QLatin1String("direct") && selectedIndex() >= 0;
}

void ProxyController::writeRulesFile() const {
    QString body = QString::fromLatin1("MODE ") + m_mode + QLatin1Char('\n') + m_rules;
    if (!body.endsWith(QLatin1Char('\n')))
        body += QLatin1Char('\n');
    atomicWrite(rulesPath(), body.toUtf8());
}

void ProxyController::applyRouting() {
    writeRulesFile();
    saveProfile();
    if (!tunnelWanted()) {
        stopSidecar();
        if (m_browserHooked && m_engine && m_engine->processRunning()) {
            m_browserHooked = false;
            m_engine->relaunchForNetwork();
        }
        if (!m_enabled)
            setStatus(QString::fromUtf8("代理关闭"));
        else if (m_mode == QLatin1String("direct"))
            setStatus(QString::fromUtf8("当前为直连"));
        else
            setStatus(QString::fromUtf8("未选择节点，当前直连"));
        return;
    }
    if (m_ready) {
        setStatus(m_mode == QLatin1String("global") ? QString::fromUtf8("全局模式")
                                                    : QString::fromUtf8("规则模式"));
        if (!m_browserHooked && m_engine) {
            m_browserHooked = true;
            m_engine->proxyBecameReady();
        }
        return;
    }
    if (!m_starting)
        startSidecar();
}

QString ProxyController::proxyMode() const {
    return m_mode;
}

QString ProxyController::proxyRulesPath() const {
    return rulesPath();
}

QString ProxyController::menuLabel() const {
    if (!m_enabled)
        return QString::fromUtf8("代理：关");
    if (m_mode == QLatin1String("direct"))
        return QString::fromUtf8("代理：直连");
    if (m_ready) {
        int index = selectedIndex();
        QString prefix = m_mode == QLatin1String("global")
                             ? QString::fromUtf8("代理：全局 ")
                             : QString::fromUtf8("代理：规则 ");
        if (index >= 0)
            return prefix + m_nodes.at(index).name;
    }
    return QString::fromUtf8("代理：未连接");
}

QVariantList ProxyController::nodes() const {
    QVariantList list;
    for (int i = 0; i < m_nodes.size(); ++i) {
        const StoredProxy &node = m_nodes.at(i);
        QVariantMap row;
        row.insert(QString::fromLatin1("name"), node.name);
        row.insert(QString::fromLatin1("type"), node.type);
        row.insert(QString::fromLatin1("server"), node.server);
        row.insert(QString::fromLatin1("port"), node.port);
        row.insert(QString::fromLatin1("supported"), node.supported);
        row.insert(QString::fromLatin1("reason"), node.reason);
        row.insert(QString::fromLatin1("selected"), node.name == m_selected);
        list.append(row);
    }
    return list;
}

int ProxyController::selectedIndex() const {
    for (int i = 0; i < m_nodes.size(); ++i) {
        if (m_nodes.at(i).supported && m_nodes.at(i).name == m_selected)
            return i;
    }
    return -1;
}

void ProxyController::setStatus(const QString &text) {
    m_status = text;
    emit stateChanged();
}

void ProxyController::loadProfile() {
    QFile file(profilePath());
    if (!file.open(QIODevice::ReadOnly))
        return;
    QByteArray bytes = file.readAll();
    file.close();
    bb::data::JsonDataAccess access;
    QVariant parsed = access.loadFromBuffer(bytes);
    if (access.hasError())
        return;
    QVariantMap root = parsed.toMap();
    m_url = root.value(QString::fromLatin1("subscriptionUrl")).toString();
    m_selected = root.value(QString::fromLatin1("selected")).toString();
    m_enabled = root.value(QString::fromLatin1("enabled")).toBool();
    m_mode = root.value(QString::fromLatin1("mode")).toString();
    if (m_mode != QLatin1String("global") && m_mode != QLatin1String("direct") && m_mode != QLatin1String("rule"))
        m_mode = QLatin1String("rule");
    m_rules = root.value(QString::fromLatin1("rules")).toString();
    m_subscriptionRules = root.value(QString::fromLatin1("subscriptionRules")).toString();
    m_rulesCustom = root.value(QString::fromLatin1("rulesCustom")).toBool();
    QVariantList list = root.value(QString::fromLatin1("proxies")).toList();
    m_nodes.clear();
    for (int i = 0; i < list.size() && i < 300; ++i) {
        QVariantMap item = list.at(i).toMap();
        StoredProxy node;
        node.name = item.value(QString::fromLatin1("name")).toString();
        node.type = item.value(QString::fromLatin1("type")).toString();
        node.server = item.value(QString::fromLatin1("server")).toString();
        node.cipher = item.value(QString::fromLatin1("cipher")).toString();
        node.password = item.value(QString::fromLatin1("password")).toString();
        node.sni = item.value(QString::fromLatin1("sni")).toString();
        node.alpn = item.value(QString::fromLatin1("alpn")).toString();
        node.reason = item.value(QString::fromLatin1("reason")).toString();
        node.port = item.value(QString::fromLatin1("port")).toInt();
        node.supported = item.value(QString::fromLatin1("supported")).toBool();
        node.insecure = item.value(QString::fromLatin1("insecure")).toBool();
        if (!node.name.isEmpty())
            m_nodes.append(node);
    }
    if (selectedIndex() < 0)
        m_selected.clear();
}

void ProxyController::saveProfile() const {
    QVariantList list;
    for (int i = 0; i < m_nodes.size(); ++i) {
        const StoredProxy &node = m_nodes.at(i);
        QVariantMap item;
        item.insert(QString::fromLatin1("name"), node.name);
        item.insert(QString::fromLatin1("type"), node.type);
        item.insert(QString::fromLatin1("server"), node.server);
        item.insert(QString::fromLatin1("cipher"), node.cipher);
        item.insert(QString::fromLatin1("password"), node.password);
        item.insert(QString::fromLatin1("sni"), node.sni);
        item.insert(QString::fromLatin1("alpn"), node.alpn);
        item.insert(QString::fromLatin1("reason"), node.reason);
        item.insert(QString::fromLatin1("port"), node.port);
        item.insert(QString::fromLatin1("supported"), node.supported);
        item.insert(QString::fromLatin1("insecure"), node.insecure);
        list.append(item);
    }
    QVariantMap root;
    root.insert(QString::fromLatin1("subscriptionUrl"), m_url);
    root.insert(QString::fromLatin1("selected"), m_selected);
    root.insert(QString::fromLatin1("enabled"), m_enabled);
    root.insert(QString::fromLatin1("mode"), m_mode);
    root.insert(QString::fromLatin1("rules"), m_rules);
    root.insert(QString::fromLatin1("subscriptionRules"), m_subscriptionRules);
    root.insert(QString::fromLatin1("rulesCustom"), m_rulesCustom);
    root.insert(QString::fromLatin1("updatedAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    root.insert(QString::fromLatin1("proxies"), list);
    bb::data::JsonDataAccess access;
    QByteArray bytes;
    access.saveToBuffer(root, &bytes);
    atomicWrite(profilePath(), bytes);
}

bool ProxyController::writeRuntime() const {
    int index = selectedIndex();
    if (index < 0)
        return false;
    const StoredProxy &node = m_nodes.at(index);
    QString kind = node.type == QLatin1String("anytls") ? QString::fromLatin1("anytls") : QString::fromLatin1("ss");
    QString json = QString::fromLatin1("{\"listen\":\"127.0.0.1\",\"port\":17890,\"node\":{");
    json += QString::fromLatin1("\"type\":\"") + kind + QString::fromLatin1("\",");
    json += QString::fromLatin1("\"server\":\"") + jsonEscape(node.server) + QString::fromLatin1("\",");
    json += QString::fromLatin1("\"port\":") + QString::number(node.port) + QString::fromLatin1(",");
    json += QString::fromLatin1("\"cipher\":\"") + jsonEscape(node.cipher) + QString::fromLatin1("\",");
    json += QString::fromLatin1("\"password\":\"") + jsonEscape(node.password) + QString::fromLatin1("\",");
    json += QString::fromLatin1("\"sni\":\"") + jsonEscape(node.sni) + QString::fromLatin1("\",");
    json += QString::fromLatin1("\"alpn\":\"") + jsonEscape(node.alpn) + QString::fromLatin1("\",");
    json += QString::fromLatin1("\"skipVerify\":") + (node.insecure ? QString::fromLatin1("true") : QString::fromLatin1("false"));
    json += QString::fromLatin1("}}");
    return atomicWrite(runtimePath(), json.toUtf8());
}

void ProxyController::setSubscriptionUrl(const QString &url) {
    m_url = url.trimmed();
    saveProfile();
    emit stateChanged();
}

void ProxyController::refresh() {
    if (m_reply)
        return;
    QUrl url = QUrl::fromEncoded(m_url.toUtf8(), QUrl::StrictMode);
    QString scheme = url.scheme().toLower();
    if (!url.isValid() || url.host().isEmpty() || (scheme != QLatin1String("http") && scheme != QLatin1String("https")) ||
        !url.userName().isEmpty() || !url.password().isEmpty() || badHost(url.host())) {
        setStatus(QString::fromUtf8("地址无效"));
        return;
    }
    QNetworkRequest request(url);
    request.setRawHeader("User-Agent", "clash-meta/1.0");
    m_reply = m_net->get(request);
    connect(m_reply, SIGNAL(finished()), this, SLOT(replyFinished()));
    m_refreshTimer->start();
    setStatus(QString::fromUtf8("正在更新"));
}

void ProxyController::refreshTimedOut() {
    if (!m_reply)
        return;
    m_reply->abort();
}

void ProxyController::replyFinished() {
    m_refreshTimer->stop();
    QNetworkReply *reply = m_reply;
    m_reply = 0;
    if (!reply)
        return;
    int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    QNetworkReply::NetworkError err = reply->error();
    qlonglong announced = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
    QByteArray body;
    if (announced > 2 * 1024 * 1024) {
        reply->deleteLater();
        setStatus(QString::fromUtf8("正文过大"));
        return;
    }
    while (body.size() <= 2 * 1024 * 1024) {
        QByteArray chunk = reply->read(65536);
        if (chunk.isEmpty())
            break;
        body += chunk;
    }
    reply->deleteLater();
    if (body.size() > 2 * 1024 * 1024) {
        setStatus(QString::fromUtf8("正文过大"));
        return;
    }
    if (status >= 300) {
        setStatus(QString::fromUtf8("HTTP 非 2xx"));
        return;
    }
    if (err == QNetworkReply::SslHandshakeFailedError) {
        setStatus(QString::fromUtf8("证书失败"));
        return;
    }
    if (err != QNetworkReply::NoError) {
        setStatus(QString::fromUtf8("超时"));
        return;
    }
    if (body.size() > 2 * 1024 * 1024) {
        setStatus(QString::fromUtf8("正文过大"));
        return;
    }
    Subscription sub;
    YamlError error;
    std::string text(body.constData(), body.size());
    if (!interpretSubscription(text, &sub, &error)) {
        setStatus(safeParseStatus(error.message));
        return;
    }
    m_nodes.clear();
    for (size_t i = 0; i < sub.nodes.size(); ++i) {
        const ProxyNode &src = sub.nodes[i];
        StoredProxy node;
        node.name = QString::fromUtf8(src.name.c_str());
        node.type = QString::fromUtf8(src.type.c_str());
        node.server = QString::fromUtf8(src.server.c_str());
        node.cipher = QString::fromUtf8(src.cipher.c_str());
        node.password = QString::fromUtf8(src.password.c_str());
        node.sni = QString::fromUtf8(src.sni.c_str());
        node.alpn = QString::fromUtf8(src.alpn.c_str());
        node.reason = QString::fromUtf8(src.reason.c_str());
        node.port = src.port;
        node.supported = src.supported;
        node.insecure = src.insecure;
        m_nodes.append(node);
    }
    {
        QString fetched;
        for (size_t i = 0; i < sub.rules.size(); ++i) {
            if (!fetched.isEmpty())
                fetched += QLatin1Char('\n');
            fetched += QString::fromUtf8(sub.rules[i].c_str());
        }
        m_subscriptionRules = fetched;
        if (!m_rulesCustom)
            m_rules = fetched;
        writeRulesFile();
    }
    if (selectedIndex() < 0) {
        bool was = m_enabled;
        m_selected.clear();
        if (was) {
            m_enabled = false;
            m_browserHooked = false;
            stopSidecar();
            setStatus(QString::fromUtf8("原来的节点不在订阅里"));
            saveProfile();
            if (m_engine && m_engine->processRunning())
                m_engine->relaunchForNetwork();
            ++m_revision;
            emit nodesChanged();
            if (m_engine)
                m_engine->continueDeferredLaunch();
            return;
        }
    }
    saveProfile();
    setStatus(QString::fromUtf8("已更新"));
    ++m_revision;
    emit nodesChanged();
    if (tunnelWanted()) {
        m_sessionDirect = false;
        if (m_ready || m_starting) {
            stopSidecar();
            startSidecar();
        } else {
            startSidecar();
        }
    }
}

void ProxyController::selectNode(const QString &name) {
    for (int i = 0; i < m_nodes.size(); ++i) {
        if (m_nodes.at(i).name == name && m_nodes.at(i).supported) {
            m_selected = name;
            saveProfile();
            ++m_revision;
            emit nodesChanged();
            emit stateChanged();
            if (tunnelWanted()) {
                m_sessionDirect = false;
                stopSidecar();
                startSidecar();
            }
            return;
        }
    }
}

void ProxyController::setEnabled(bool on) {
    m_enabled = on;
    if (on)
        m_sessionDirect = false;
    applyRouting();
}

void ProxyController::setMode(const QString &mode) {
    if (mode != QLatin1String("global") && mode != QLatin1String("direct") && mode != QLatin1String("rule"))
        return;
    m_mode = mode;
    applyRouting();
}

void ProxyController::setRulesText(const QString &text) {
    m_rules = text;
    m_rulesCustom = true;
    writeRulesFile();
    saveProfile();
    setStatus(QString::fromUtf8("规则已保存"));
}

void ProxyController::resetSubscriptionRules() {
    m_rules = m_subscriptionRules;
    m_rulesCustom = false;
    writeRulesFile();
    saveProfile();
    ++m_revision;
    emit stateChanged();
    setStatus(QString::fromUtf8("已恢复订阅规则"));
}

bool ProxyController::acquire(QStringList *extraArgs, QString *error) {
    Q_UNUSED(error);
    if (!extraArgs)
        return true;
    extraArgs->clear();
    if (!m_enabled || m_sessionDirect || !m_ready)
        return !m_enabled || m_sessionDirect;
    return true;
}

bool ProxyController::proxyActive() const {
    return m_enabled && m_ready && !m_sessionDirect && m_mode != QLatin1String("direct");
}

void ProxyController::startSidecar() {
    if (m_starting || m_ready)
        return;
    if (!writeRuntime()) {
        failStart(QString::fromUtf8("没有可连接节点"));
        return;
    }
    QString program = QCoreApplication::applicationDirPath() + QString::fromLatin1("/bb10proxy");
    if (!QFile::exists(program)) {
        failStart(QString::fromUtf8("代理进程退出"));
        return;
    }
    m_proc = new QProcess(this);
    m_proc->setProcessChannelMode(QProcess::SeparateChannels);
    connect(m_proc, SIGNAL(readyReadStandardOutput()), this, SLOT(sidecarOutput()));
    connect(m_proc, SIGNAL(readyReadStandardError()), this, SLOT(sidecarOutput()));
    connect(m_proc, SIGNAL(finished(int,QProcess::ExitStatus)), this, SLOT(sidecarFinished(int,QProcess::ExitStatus)));
    QStringList args;
    args << QString::fromLatin1("--config") << runtimePath();
    m_stdout.clear();
    m_stderr.clear();
    m_starting = true;
    m_stopRequested = false;
    m_proc->start(program, args);
    m_startTimer->start();
    setStatus(QString::fromUtf8("正在连接"));
}

void ProxyController::failStart(const QString &text) {
    const bool restoreDirect = m_browserHooked && m_engine && m_engine->processRunning();
    m_enabled = false;
    m_ready = false;
    m_starting = false;
    m_sessionDirect = false;
    m_browserHooked = false;
    m_startTimer->stop();
    saveProfile();
    setStatus(text);
    if (!m_engine)
        return;
    if (restoreDirect)
        m_engine->relaunchForNetwork();
    else
        m_engine->continueDeferredLaunch();
}

void ProxyController::markReady() {
    const bool already = m_browserHooked;
    m_ready = true;
    m_starting = false;
    m_startTimer->stop();
    writeRulesFile();
    setStatus(m_mode == QLatin1String("global") ? QString::fromUtf8("全局模式")
                                                : QString::fromUtf8("规则模式"));
    if (!already && m_engine) {
        m_browserHooked = true;
        m_engine->proxyBecameReady();
    }
}

void ProxyController::sidecarOutput() {
    if (!m_proc)
        return;
    m_stdout += m_proc->readAllStandardOutput();
    m_stderr += m_proc->readAllStandardError();
    if (!m_ready && m_stdout.indexOf("READY") >= 0)
        markReady();
}

void ProxyController::sidecarTimedOut() {
    if (m_ready || !m_starting)
        return;
    if (m_proc)
        m_stderr += m_proc->readAllStandardError();
    QString line = QString::fromUtf8(m_stderr).trimmed();
    stopSidecar();
    failStart(line == QString::fromUtf8("本机端口 17890 被占用")
                  ? QString::fromUtf8("端口被占用")
                  : QString::fromUtf8("代理进程退出"));
}

void ProxyController::sidecarFinished(int code, QProcess::ExitStatus status) {
    Q_UNUSED(code);
    Q_UNUSED(status);
    m_startTimer->stop();
    if (m_proc)
        m_stderr += m_proc->readAllStandardError();
    QString line = QString::fromUtf8(m_stderr).trimmed();
    bool requested = m_stopRequested;
    bool wasReady = m_ready;
    m_starting = false;
    m_ready = false;
    if (m_proc) {
        m_proc->deleteLater();
        m_proc = 0;
    }
    if (requested || !m_enabled)
        return;
    if (!wasReady) {
        static const char *known[] = {
            "本机端口 17890 被占用", "节点地址无效", "监听地址无效", "监听端口无效",
            "配置路径无效", "配置无法读取", "暂不支持这种加密", "缺少密码", "参数无效", 0
        };
        QString shown = QString::fromUtf8("代理进程退出");
        for (int i = 0; known[i]; ++i) {
            if (line == QString::fromUtf8(known[i]))
                shown = line;
        }
        if (shown == QString::fromUtf8("本机端口 17890 被占用"))
            shown = QString::fromUtf8("端口被占用");
        failStart(shown);
        return;
    }
    m_sessionDirect = true;
    m_browserHooked = false;
    setStatus(QString::fromUtf8("代理进程已退出，已改回直连"));
    if (m_engine && m_engine->processRunning())
        m_engine->relaunchForNetwork();
}

void ProxyController::stopSidecar() {
    m_startTimer->stop();
    m_starting = false;
    m_ready = false;
    if (!m_proc)
        return;
    m_stopRequested = true;
    if (m_proc->state() != QProcess::NotRunning) {
        m_proc->terminate();
        if (!m_proc->waitForFinished(1000)) {
            if (m_proc)
                m_proc->kill();
            if (m_proc)
                m_proc->waitForFinished(500);
        }
    }
    if (m_proc) {
        m_proc->deleteLater();
        m_proc = 0;
    }
}
