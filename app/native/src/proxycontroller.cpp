#include "proxycontroller.h"

#include "i18n.h"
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

bool isAllDigits(const std::string &s) {
    if (s.empty())
        return false;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] < '0' || s[i] > '9')
            return false;
    }
    return true;
}

bool allowedStatus(const std::string &message) {
    if (message.empty())
        return false;
    static const char *exact[] = {
        "proxy_err_no_nodes", "proxy_err_too_many_nodes", "proxy_err_share_list",
        "proxy_err_parse", "proxy_err_dup_name", "proxy_err_missing_name",
        "proxy_err_yaml_anchor", "proxy_err_yaml_merge", "proxy_err_yaml_literal", "proxy_err_tab_indent",
        0
    };
    for (int i = 0; exact[i]; ++i) {
        if (message == exact[i])
            return true;
    }
    const std::string prefix("proxy_err_line|");
    if (message.compare(0, prefix.size(), prefix) != 0)
        return false;
    size_t bar = message.find('|', prefix.size());
    if (bar == std::string::npos)
        return false;
    if (!isAllDigits(message.substr(prefix.size(), bar - prefix.size())))
        return false;
    std::string tail = message.substr(bar + 1);
    for (int i = 3; exact[i]; ++i) {
        if (tail == exact[i])
            return true;
    }
    return false;
}

QString safeParseStatus(const std::string &message) {
    if (allowedStatus(message))
        return QString::fromLatin1(message.c_str());
    return QString::fromLatin1("proxy_status_parse_failed");
}

bool badHost(const QString &host) {
    QByteArray utf = host.toUtf8();
    return hostForbidden(std::string(utf.constData(), utf.size()));
}

}  // namespace

ProxyController::ProxyController(Engine *engine, I18n *i18n, QObject *parent)
    : QObject(parent),
      m_engine(engine),
      m_i18n(i18n),
      m_net(new QNetworkAccessManager(this)),
      m_reply(0),
      m_refreshTimer(new QTimer(this)),
      m_proc(0),
      m_startTimer(new QTimer(this)),
      m_status(QString::fromLatin1("proxy_status_off")),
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
        setStatus(QString::fromLatin1("proxy_status_off"));
    else if (m_mode == QLatin1String("direct"))
        setStatus(QString::fromLatin1("proxy_status_direct"));
    else
        setStatus(QString::fromLatin1("proxy_status_no_node_direct"));
    if (m_i18n)
        connect(m_i18n, SIGNAL(languageChanged()), this, SLOT(onLanguageChanged()));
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
            setStatus(QString::fromLatin1("proxy_status_off"));
        else if (m_mode == QLatin1String("direct"))
            setStatus(QString::fromLatin1("proxy_status_direct"));
        else
            setStatus(QString::fromLatin1("proxy_status_no_node_direct"));
        return;
    }
    if (m_ready) {
        setStatus(m_mode == QLatin1String("global") ? QString::fromLatin1("proxy_status_mode_global")
                                                    : QString::fromLatin1("proxy_status_mode_rule"));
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

QString ProxyController::trStatus(const QString &code) const {
    if (!m_i18n || code.isEmpty())
        return code;
    if (code.startsWith(QLatin1String("proxy_err_line|"))) {
        const QStringList parts = code.split(QLatin1Char('|'));
        if (parts.size() == 3)
            return m_i18n->tr2(QLatin1String("proxy_err_line"), parts.at(1), m_i18n->tr(parts.at(2)));
    }
    if (m_i18n->hasKey(code))
        return m_i18n->tr(code);
    return code;
}

void ProxyController::onLanguageChanged() {
    emit stateChanged();
    emit nodesChanged();
}

QString ProxyController::statusText() const {
    return trStatus(m_status);
}

QString ProxyController::menuLabel() const {
    if (!m_enabled)
        return trStatus(QString::fromLatin1("proxy_menu_off"));
    if (m_mode == QLatin1String("direct"))
        return trStatus(QString::fromLatin1("proxy_menu_direct"));
    if (m_ready) {
        int index = selectedIndex();
        if (index >= 0) {
            const QString key = (m_mode == QLatin1String("global"))
                ? QString::fromLatin1("proxy_menu_global")
                : QString::fromLatin1("proxy_menu_rule");
            return m_i18n ? m_i18n->tr1(key, m_nodes.at(index).name) : m_nodes.at(index).name;
        }
    }
    return trStatus(QString::fromLatin1("proxy_menu_disconnected"));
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
        row.insert(QString::fromLatin1("reason"), trStatus(node.reason));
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
        setStatus(QString::fromLatin1("proxy_status_bad_url"));
        return;
    }
    QNetworkRequest request(url);
    request.setRawHeader("User-Agent", "clash-meta/1.0");
    m_reply = m_net->get(request);
    connect(m_reply, SIGNAL(finished()), this, SLOT(replyFinished()));
    m_refreshTimer->start();
    setStatus(QString::fromLatin1("proxy_status_updating"));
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
        setStatus(QString::fromLatin1("proxy_status_body_too_large"));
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
        setStatus(QString::fromLatin1("proxy_status_body_too_large"));
        return;
    }
    if (status >= 300) {
        setStatus(QString::fromLatin1("proxy_status_http_error"));
        return;
    }
    if (err == QNetworkReply::SslHandshakeFailedError) {
        setStatus(QString::fromLatin1("proxy_status_ssl_error"));
        return;
    }
    if (err != QNetworkReply::NoError) {
        setStatus(QString::fromLatin1("proxy_status_timeout"));
        return;
    }
    if (body.size() > 2 * 1024 * 1024) {
        setStatus(QString::fromLatin1("proxy_status_body_too_large"));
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
            setStatus(QString::fromLatin1("proxy_status_prev_node_missing"));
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
    setStatus(QString::fromLatin1("proxy_status_updated"));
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
    setStatus(QString::fromLatin1("proxy_status_rules_saved"));
}

void ProxyController::resetSubscriptionRules() {
    m_rules = m_subscriptionRules;
    m_rulesCustom = false;
    writeRulesFile();
    saveProfile();
    ++m_revision;
    emit stateChanged();
    setStatus(QString::fromLatin1("proxy_status_rules_restored"));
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
        failStart(QString::fromLatin1("proxy_status_no_connectable_node"));
        return;
    }
    QString program = QCoreApplication::applicationDirPath() + QString::fromLatin1("/bb10proxy");
    if (!QFile::exists(program)) {
        failStart(QString::fromLatin1("proxy_status_proc_exited"));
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
    setStatus(QString::fromLatin1("proxy_status_connecting"));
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
    setStatus(m_mode == QLatin1String("global") ? QString::fromLatin1("proxy_status_mode_global")
                                                : QString::fromLatin1("proxy_status_mode_rule"));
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
    failStart(line == QLatin1String("proxy_err_port_in_use")
                  ? QString::fromLatin1("proxy_status_port_in_use")
                  : QString::fromLatin1("proxy_status_proc_exited"));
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
            "proxy_err_port_in_use", "proxy_err_bad_server", "proxy_err_bad_listen", "proxy_err_bad_port",
            "proxy_err_bad_cfg_path", "proxy_err_cfg_unreadable", "proxy_reason_cipher", "proxy_err_no_pass",
            "proxy_err_cert", "proxy_reason_protocol", "proxy_err_bad_args", 0
        };
        QString shown = QString::fromLatin1("proxy_status_proc_exited");
        for (int i = 0; known[i]; ++i) {
            if (line == QLatin1String(known[i]))
                shown = line;
        }
        if (shown == QLatin1String("proxy_err_port_in_use"))
            shown = QString::fromLatin1("proxy_status_port_in_use");
        failStart(shown);
        return;
    }
    m_sessionDirect = true;
    m_browserHooked = false;
    setStatus(QString::fromLatin1("proxy_status_exited_fallback_direct"));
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
