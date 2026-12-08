#include "engine.h"
#include "host.h"
#include "i18n.h"
#include "keyboardinset.h"
#include "proxycontroller.h"

#include <bb/cascades/AbstractPane>
#include <bb/cascades/Application>
#include <bb/cascades/QmlDocument>
#include <QtDeclarative/qdeclarative.h>
#include <QDeclarativeError>
#include <QFile>
#include <QList>
#include <QTextCodec>
#include <QTimer>

static void writeQmlErrors(bb::cascades::QmlDocument *document, const char *why) {
    QFile file("/tmp/bb10browser-qml.txt");
    file.open(QIODevice::WriteOnly | QIODevice::Truncate);
    file.write(why);
    file.write("\n");
    if (!document)
        return;
    QList<QDeclarativeError> errors = document->errors();
    for (int i = 0; i < errors.size(); ++i) {
        file.write(errors.at(i).toString().toUtf8());
        file.write("\n");
    }
}

int main(int argc, char **argv) {
    bb::cascades::Application app(argc, argv);
    QTextCodec::setCodecForLocale(QTextCodec::codecForName("UTF-8"));
    qmlRegisterType<QTimer>("bbchromium", 1, 0, "Timer");
    I18n i18n(QString("OctoLab"), QString("BBChromium"), &app);
    i18n.loadFromDirectory(QCoreApplication::applicationDirPath() + "/assets/i18n");
    Host host(&app);
    KeyboardInset keyboardInset(&app);
    Engine engine(host.invokeManager(), &i18n, &app);
    ProxyController proxy(&engine, &i18n, &app);
    bb::cascades::QmlDocument *document = bb::cascades::QmlDocument::create("asset:///main.qml").parent(&app);
    if (!document || document->hasErrors()) {
        writeQmlErrors(document, "load");
        return 1;
    }
    document->documentContext()->setContextProperty("i18n", &i18n);
    document->documentContext()->setContextProperty("host", &host);
    document->documentContext()->setContextProperty("keyboardInset", &keyboardInset);
    document->documentContext()->setContextProperty("engine", &engine);
    document->documentContext()->setContextProperty("proxy", &proxy);
    bb::cascades::AbstractPane *scene = document->createRootObject<bb::cascades::AbstractPane>();
    if (!scene) {
        writeQmlErrors(document, "scene");
        return 1;
    }
    QFile::remove("/tmp/bb10browser-qml.txt");
    app.setScene(scene);
    return bb::cascades::Application::exec();
}
