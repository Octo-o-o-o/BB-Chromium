#ifndef BB10_BROWSER_PROXYCONTROLLER_H
#define BB10_BROWSER_PROXYCONTROLLER_H

#include "engine.h"

#include <QList>
#include <QProcess>
#include <QStringList>
#include <QVariantList>

struct StoredProxy {
    QString name;
    QString type;
    QString server;
    QString cipher;
    QString password;
    QString sni;
    QString alpn;
    QString reason;
    int port;
    bool supported;
    bool insecure;
    StoredProxy() : port(0), supported(false), insecure(false) {}
};

class QNetworkAccessManager;
class QNetworkReply;
class QTimer;
class I18n;

class ProxyController : public QObject, public ProxyLaunchHook {
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled NOTIFY stateChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY stateChanged)
    Q_PROPERTY(QString subscriptionUrl READ subscriptionUrl NOTIFY stateChanged)
    Q_PROPERTY(QString menuLabel READ menuLabel NOTIFY stateChanged)
    Q_PROPERTY(QString mode READ mode NOTIFY stateChanged)
    Q_PROPERTY(QString rulesText READ rulesText NOTIFY stateChanged)
    Q_PROPERTY(QVariantList nodes READ nodes NOTIFY nodesChanged)
    Q_PROPERTY(int revision READ revision NOTIFY nodesChanged)

public:
    explicit ProxyController(Engine *engine, I18n *i18n = 0, QObject *parent = 0);
    ~ProxyController();

    bool enabled() const { return m_enabled; }
    QString statusText() const;
    QString subscriptionUrl() const { return m_url; }
    QString menuLabel() const;
    QString mode() const { return m_mode; }
    QString rulesText() const { return m_rules; }
    QVariantList nodes() const;
    int revision() const { return m_revision; }
    bool acquire(QStringList *extraArgs, QString *error);
    bool proxyActive() const;
    QString proxyMode() const;
    QString proxyRulesPath() const;

    Q_INVOKABLE void setSubscriptionUrl(const QString &url);
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void selectNode(const QString &name);
    Q_INVOKABLE void setEnabled(bool on);
    Q_INVOKABLE void setMode(const QString &mode);
    Q_INVOKABLE void setRulesText(const QString &text);
    Q_INVOKABLE void resetSubscriptionRules();

signals:
    void stateChanged();
    void nodesChanged();

private slots:
    void replyFinished();
    void refreshTimedOut();
    void sidecarOutput();
    void sidecarFinished(int code, QProcess::ExitStatus status);
    void sidecarTimedOut();
    void stopSidecar();
    void onLanguageChanged();

private:
    QString trStatus(const QString &code) const;
    QString dataDir() const;
    QString profilePath() const;
    QString runtimePath() const;
    void loadProfile();
    void saveProfile() const;
    bool writeRuntime() const;
    void writeRulesFile() const;
    QString rulesPath() const;
    void applyRouting();
    bool tunnelWanted() const;
    void setStatus(const QString &text);
    void startSidecar();
    void failStart(const QString &text);
    void markReady();
    int selectedIndex() const;

    Engine *m_engine;
    I18n *m_i18n;
    QNetworkAccessManager *m_net;
    QNetworkReply *m_reply;
    QTimer *m_refreshTimer;
    QProcess *m_proc;
    QTimer *m_startTimer;
    QString m_url;
    QString m_selected;
    QString m_status;
    QByteArray m_stdout;
    QByteArray m_stderr;
    bool m_enabled;
    bool m_ready;
    bool m_starting;
    bool m_sessionDirect;
    bool m_stopRequested;
    bool m_browserHooked;
    int m_revision;
    QString m_mode;
    QString m_rules;
    QString m_subscriptionRules;
    bool m_rulesCustom;
    QList<StoredProxy> m_nodes;
};

#endif
