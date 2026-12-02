#include "host.h"

#include <QUrl>
#include <bb/system/Clipboard>
#include <bb/system/InvokeRequest>
#include <bb/system/InvokeTargetReply>

Host::Host(QObject *parent)
    : QObject(parent), m_manager(this) {
    connect(&m_manager,
            SIGNAL(invoked(const bb::system::InvokeRequest&)),
            this,
            SLOT(onInvoked(const bb::system::InvokeRequest&)));
}

void Host::onInvoked(const bb::system::InvokeRequest &request) {
    QString url = request.uri().toString();
    if (url.isEmpty())
        url = QString::fromUtf8(request.data()).trimmed();
    if (url.isEmpty())
        return;
    m_pending = url;
    emit openRequested(url);
}

QString Host::takePending() {
    const QString url = m_pending;
    m_pending.clear();
    return url;
}

void Host::copyText(const QString &text) {
    bb::system::Clipboard clipboard;
    clipboard.clear();
    clipboard.insert(QLatin1String("text/plain"), text.toUtf8());
}

QString Host::clipboardText() const {
    bb::system::Clipboard clipboard;
    return QString::fromUtf8(clipboard.value(QLatin1String("text/plain")));
}

void Host::shareText(const QString &text) {
    if (text.isEmpty())
        return;
    bb::system::InvokeRequest request;
    request.setAction(QLatin1String("bb.action.SHARE"));
    request.setMimeType(QLatin1String("text/plain"));
    request.setData(text.toUtf8());
    bb::system::InvokeTargetReply *reply = m_manager.invoke(request);
    if (reply)
        connect(reply, SIGNAL(finished()), reply, SLOT(deleteLater()));
}
