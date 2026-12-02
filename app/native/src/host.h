#ifndef BB10_BROWSER_HOST_H
#define BB10_BROWSER_HOST_H

#include <QObject>
#include <QString>
#include <bb/system/InvokeManager>
#include <bb/system/InvokeRequest>

class Host : public QObject {
    Q_OBJECT

public:
    explicit Host(QObject *parent = 0);

    Q_INVOKABLE void copyText(const QString &text);
    Q_INVOKABLE QString clipboardText() const;
    Q_INVOKABLE void shareText(const QString &text);
    Q_INVOKABLE QString takePending();
    bb::system::InvokeManager *invokeManager() { return &m_manager; }

signals:
    void openRequested(const QString &url);

private slots:
    void onInvoked(const bb::system::InvokeRequest &request);

private:
    bb::system::InvokeManager m_manager;
    QString m_pending;
};

#endif
