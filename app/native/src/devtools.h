#ifndef BB10_BROWSER_DEVTOOLS_H
#define BB10_BROWSER_DEVTOOLS_H

#include <QByteArray>
#include <QElapsedTimer>
#include <QMap>
#include <QObject>
#include <QString>
#include <QVariant>
#include <QtNetwork/QTcpSocket>

class DevTools : public QObject {
    Q_OBJECT

public:
    explicit DevTools(QObject *parent = 0);

    void setPort(int port);
    void listTargets();
    void fetchVersion();
    void attach(const QString &path);
    void close();
    void flush();
    bool isAttached() const;
    bool isConnecting() const;
    int call(const QString &method, const QVariantMap &params = QVariantMap());

signals:
    void targetsListed(const QVariantList &targets);
    void versionFetched(const QVariantMap &version);
    void targetsFailed();
    void attached();
    void detached();
    void replied(int id, const QString &method, const QVariantMap &result);
    void failed(int id, const QString &method, const QString &message);
    void eventReceived(const QString &method, const QVariantMap &params);

private slots:
    void httpConnected();
    void httpReadyRead();
    void httpFinished();
    void wsConnected();
    void wsReadyRead();
    void wsClosed();

private:
    void beginHttp(const QByteArray &path);
    void sendFrame(int opcode, const QByteArray &payload);
    void handleText(const QByteArray &text);
    bool parseFrame();

    int m_port;
    QTcpSocket *m_http;
    QElapsedTimer m_httpTimer;
    QByteArray m_httpPath;
    QByteArray m_httpBuffer;
    bool m_httpDone;

    QTcpSocket *m_ws;
    QByteArray m_wsPath;
    QByteArray m_wsKey;
    QByteArray m_wsBuffer;
    QByteArray m_fragments;
    bool m_handshaken;
    int m_nextId;
    QMap<int, QString> m_pending;
};

#endif
