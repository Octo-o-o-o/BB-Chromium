#ifndef BB10_BROWSER_ENGINE_H
#define BB10_BROWSER_ENGINE_H

#include <QElapsedTimer>
#include <QFile>
#include <QList>
#include <QMap>
#include <QObject>
#include <QPair>
#include <QProcess>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <bb/cascades/pickers/FilePickerError>
#include <bb/system/CardDoneMessage>
#include <bb/system/InvokeManager>

class QTimer;
class DevTools;
class I18n;

class ProxyLaunchHook {
public:
    virtual ~ProxyLaunchHook() {}
    virtual bool acquire(QStringList *extraArgs, QString *error) = 0;
    virtual bool proxyActive() const = 0;
    virtual QString proxyMode() const = 0;
    virtual QString proxyRulesPath() const = 0;
};

namespace bb {
namespace cascades {
namespace pickers {
class FilePicker;
}
}
}

class Engine : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString url READ url NOTIFY pageChanged)
    Q_PROPERTY(QString title READ title NOTIFY pageChanged)
    Q_PROPERTY(QString engineState READ engineState NOTIFY engineStateChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(double progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(bool canGoBack READ canGoBack NOTIFY historyChanged)
    Q_PROPERTY(bool canGoForward READ canGoForward NOTIFY historyChanged)
    Q_PROPERTY(bool desktop READ desktop NOTIFY settingsChanged)
    Q_PROPERTY(bool nightMode READ nightMode NOTIFY settingsChanged)
    Q_PROPERTY(bool noImages READ noImages NOTIFY settingsChanged)
    Q_PROPERTY(bool verifyCerts READ verifyCerts NOTIFY settingsChanged)
    Q_PROPERTY(int zoom READ zoom NOTIFY settingsChanged)
    Q_PROPERTY(bool pageEditing READ pageEditing NOTIFY pageEditingChanged)
    Q_PROPERTY(QString fieldKind READ fieldKind NOTIFY pageEditingChanged)
    Q_PROPERTY(bool pageFullscreen READ pageFullscreen NOTIFY pageFullscreenChanged)
    Q_PROPERTY(QString fullscreenMediaUrl READ fullscreenMediaUrl NOTIFY pageFullscreenChanged)
    Q_PROPERTY(bool nativeOverlayOpen READ nativeOverlayOpen NOTIFY nativeOverlayOpenChanged)
    Q_PROPERTY(QString windowId READ windowId CONSTANT)
    Q_PROPERTY(QString searchEngine READ searchEngine NOTIFY libraryChanged)
    Q_PROPERTY(QString searchLabel READ searchLabel NOTIFY libraryChanged)
    Q_PROPERTY(QString searchUrlBase READ searchUrlBase NOTIFY libraryChanged)
    Q_PROPERTY(QVariantList visits READ visits NOTIFY libraryChanged)
    Q_PROPERTY(QVariantList bookmarks READ bookmarks NOTIFY libraryChanged)
    Q_PROPERTY(QVariantList downloads READ downloads NOTIFY downloadsChanged)
    Q_PROPERTY(int visitCount READ visitCount NOTIFY libraryChanged)
    Q_PROPERTY(int bookmarkCount READ bookmarkCount NOTIFY libraryChanged)
    Q_PROPERTY(int downloadCount READ downloadCount NOTIFY downloadsChanged)
    Q_PROPERTY(QString downloadFolder READ downloadFolder CONSTANT)
    Q_PROPERTY(bool bookmarked READ bookmarked NOTIFY libraryChanged)
    Q_PROPERTY(QVariantList tabs READ tabs NOTIFY tabsChanged)
    Q_PROPERTY(int activeTabIndex READ activeTabIndex NOTIFY tabsChanged)
    Q_PROPERTY(int tabCount READ tabCount NOTIFY tabsChanged)
    Q_PROPERTY(bool activeTabHome READ activeTabHome NOTIFY tabsChanged)

public:
    explicit Engine(bb::system::InvokeManager *invokeManager, I18n *i18n = 0, QObject *parent = 0);
    ~Engine();

    QString url() const { return m_url; }
    QString title() const { return m_title; }
    QString engineState() const { return m_state; }
    bool loading() const { return m_loading; }
    double progress() const { return m_progress; }
    bool canGoBack() const;
    bool canGoForward() const;
    bool desktop() const { return m_desktop; }
    bool nightMode() const { return m_nightMode; }
    bool noImages() const { return m_noImages; }
    bool verifyCerts() const { return m_verifyCerts; }
    int zoom() const { return m_zoom; }
    bool pageEditing() const { return m_pageEditing; }
    QString fieldKind() const { return m_fieldKind; }
    bool pageFullscreen() const { return m_pageFullscreen; }
    QString fullscreenMediaUrl() const { return m_fullscreenMediaUrl; }
    bool nativeOverlayOpen() const { return m_filePickerOpen || m_cardOpen; }
    QString windowId() const;
    QString searchEngine() const { return m_searchEngine; }
    QString searchLabel() const;
    QString searchUrlBase() const;
    QVariantList visits() const { return m_visits; }
    QVariantList bookmarks() const { return m_bookmarks; }
    QVariantList downloads() const { return m_downloads; }
    int visitCount() const { return m_visits.size(); }
    int bookmarkCount() const { return m_bookmarks.size(); }
    int downloadCount() const { return m_downloads.size(); }
    QString downloadFolder() const { return m_downloadFolder; }
    bool bookmarked() const;
    QVariantList tabs() const { return m_tabs; }
    int activeTabIndex() const { return m_activeTab; }
    int tabCount() const { return m_tabs.size(); }
    bool activeTabHome() const;

    Q_INVOKABLE void watch(QObject *view);
    Q_INVOKABLE void setViewSize(int width, int height);
    Q_INVOKABLE void open(const QString &url);
    Q_INVOKABLE void goHome();
    Q_INVOKABLE void back();
    Q_INVOKABLE void forward();
    Q_INVOKABLE void reload();
    Q_INVOKABLE void stopLoad();
    Q_INVOKABLE void restartEngine();
    Q_INVOKABLE void shutdown();
    void setProxyLaunchHook(ProxyLaunchHook *hook);
    void relaunchForNetwork();
    void proxyBecameReady();
    void continueDeferredLaunch();
    bool processRunning() const;

    Q_INVOKABLE void newTab(const QString &url = QString());
    Q_INVOKABLE void switchTab(int index);
    Q_INVOKABLE void closeTab(int index);
    Q_INVOKABLE void closeAllTabs();

    Q_INVOKABLE void setDesktop(bool enabled);
    Q_INVOKABLE void setNightMode(bool enabled);
    Q_INVOKABLE void setNoImages(bool enabled);
    Q_INVOKABLE void setZoom(int percent);
    Q_INVOKABLE void setVerifyCerts(bool enabled);
    Q_INVOKABLE void setSearchEngine(const QString &id);

    Q_INVOKABLE QVariantList suggest(const QString &query) const;
    Q_INVOKABLE QVariantList topBookmarks(int limit = 8) const;
    Q_INVOKABLE void clearVisits();
    Q_INVOKABLE void removeVisit(const QString &url);
    Q_INVOKABLE void toggleBookmark();
    Q_INVOKABLE void addBookmark();
    Q_INVOKABLE void removeBookmark(const QString &url);

    Q_INVOKABLE void saveResource(const QString &url, const QString &suggestedName = QString());
    Q_INVOKABLE void cancelDownload(const QString &id);
    Q_INVOKABLE void retryDownload(const QString &id);
    Q_INVOKABLE void openDownload(const QString &id);
    Q_INVOKABLE void removeDownload(const QString &id);
    Q_INVOKABLE void deleteDownload(const QString &id, bool deleteFile);
    Q_INVOKABLE void clearFinishedDownloads();

    Q_INVOKABLE void exitFullscreen();
    Q_INVOKABLE void openExternalMedia(const QString &url, const QString &kind = QString());
    Q_INVOKABLE void openExternalUri(const QString &uri);
    Q_INVOKABLE void shareText(const QString &text);

    Q_INVOKABLE void clearCache();
    Q_INVOKABLE void clearCookies();
    Q_INVOKABLE void clearAllData();

    Q_INVOKABLE void findInPage(const QString &query, bool backwards);
    Q_INVOKABLE void stopFind();
    Q_INVOKABLE void typeText(const QString &text);
    Q_INVOKABLE void sendKey(int key);
    Q_INVOKABLE void paste();
    Q_INVOKABLE void scrollPage(double dx, double dy);
    Q_INVOKABLE void endScroll();
    Q_INVOKABLE void handleJsDialog(bool accept, const QString &promptText = QString());

signals:
    void pageChanged();
    void engineStateChanged();
    void loadingChanged();
    void progressChanged();
    void historyChanged();
    void settingsChanged();
    void libraryChanged();
    void downloadsChanged();
    void tabsChanged();
    void pageEditingChanged();
    void pageFullscreenChanged();
    void nativeOverlayOpenChanged();
    void pageTouched();
    void contextMenuRequested(const QString &link, const QString &text,
                              const QString &image, const QString &media,
                              const QString &mediaKind);
    void findResult(bool found, int count);
    void jsDialogRequested(const QString &type, const QString &message, const QString &defaultPrompt);
    void note(const QString &text);

private slots:
    void ensureStarted();
    void probe();
    void creepProgress();
    void refreshHistory();
    void refreshTitle();
    void appHidden();
    void glide();
    void targetsListed(const QVariantList &targets);
    void versionFetched(const QVariantMap &version);
    void targetsFailed();
    void attached();
    void browserVersionFetched(const QVariantMap &version);
    void browserAttached();
    void browserDetached();
    void browserReplied(int id, const QString &method, const QVariantMap &result);
    void browserCallFailed(int id, const QString &method, const QString &message);
    void reconnectBrowserTools();
    void downloadReadyTimeout();
    void downloadEvent(const QString &method, const QVariantMap &params);
    void detached();
    void replied(int id, const QString &method, const QVariantMap &result);
    void callFailed(int id, const QString &method, const QString &message);
    void protocolEvent(const QString &method, const QVariantMap &params);
    void processFinished(int exitCode, QProcess::ExitStatus status);
    void processError(QProcess::ProcessError error);
    void onInvokeFinished();
    void onChildCardDone(const bb::system::CardDoneMessage &message);
    void openPendingFilePicker();
    void onFilePickerSelected(const QStringList &files);
    void onFilePickerCanceled();
    void onFilePickerError(bb::cascades::pickers::FilePickerError::Type error);
    void onFilePickerClosed();
    void onLanguageChanged();

private:
    QString trKey(const char *key) const;
    QString trKey1(const char *key, const QString &a0) const;
    QString acceptLanguageHeader() const;
    struct PendingTabSnapshot {
        bool valid;
        int newTabIndex;
        int prevTabIndex;
        QString prevUrl;
        QString prevTitle;
        QString prevWanted;
        int prevFloorEntryId;
        bool prevCaptureFloor;
        bool prevFloorNavigated;
        PendingTabSnapshot()
            : valid(false), newTabIndex(-1), prevTabIndex(-1),
              prevFloorEntryId(0), prevCaptureFloor(true), prevFloorNavigated(false) {}
    };

    struct InvokeMeta {
        QString kind;
        QString path;
        bool retried;
        InvokeMeta() : retried(false) {}
    };

    void launch();
    void stopProcess();
    void setState(const QString &state);
    void setLoading(bool loading);
    void setProgress(double value);
    void maybeStartInitialNavigation();
    void navigate(const QString &url, const QString &referrer = QString());
    void openFromWindowOpen(const QString &url);
    void clearPendingTabSnapshot();
    void restorePendingDownloadTab();
    void applyUserAgentAndViewport();
    void applyNightMode();
    void applyTheme();
    void applyZoom();
    void clearFullscreen();
    void setCardOpen(bool open);
    void setFilePickerOpen(bool open);
    void closeFilePicker();
    int currentEntryId() const;
    void resetTabHistoryFloor();
    void rememberHistory(const QVariantMap &result);
    void updateActiveTab(const QString &url, const QString &title, bool isHome);
    void recordVisit(const QString &url, const QString &title = QString());
    void noteTitle(const QString &title);
    void pageEvent(const QVariantMap &event);
    int evaluate(const QString &expression, const QString &purpose = QString(), bool userGesture = false);
    void keyEvent(const QString &type, const QVariantMap &fields);
    void wheel(double dx, double dy);
    void emitDownloadsChanged(bool force = true);
    void triggerInPageDownload(const QString &url, const QString &suggestedName, bool isBlob);
    void readSavedChunk(const QString &id, const QString &stream);
    void finishSaved(const QString &id, const QString &error);
    void closeSaveFile(const QString &id);
    void closeIoStream(const QString &stream);
    void failAllActiveSaves(const QString &reason);
    void failAllInProgressNativeDownloads();
    void drainPendingSaves();
    void invokeDownloadOpen(const QString &path, bool fallbackView, bool alreadyRetried);
    void invokeExternalUri(const QString &uri, const QString &action, bool alreadyRetried);
    QString uniqueDownloadPath(const QString &name, const QString &excludeId = QString()) const;
    int findDownloadIndex(const QString &id) const;
    void loadLibrary();
    void saveLibrary() const;
    QString prepareFonts() const;
    void log(const QString &line) const;
    QString engineDir() const;
    QString logPath() const;
    int viewWidth() const;
    int viewHeight() const;
    double baseScaleFactor() const;

    ProxyLaunchHook *m_proxyHook;
    DevTools *m_devtools;
    DevTools *m_downloadTools;
    QProcess *m_process;
    QTimer *m_probeTimer;
    QTimer *m_progressTimer;
    QTimer *m_historyTimer;
    QTimer *m_titleTimer;
    QTimer *m_glideTimer;
    QTimer *m_downloadReadyTimer;
    QTimer *m_browserReconnectTimer;
    QElapsedTimer m_scrollClock;
    QElapsedTimer m_downloadEmitClock;
    bb::system::InvokeManager *m_invokeManager;
    I18n *m_i18n;
    QObject *m_view;

    QString m_pageScript;
    QString m_downloadFolder;
    QString m_state;
    QString m_url;
    QString m_title;
    QString m_wanted;
    QString m_mainFrameId;
    QString m_pagePath;

    int m_viewWidth;
    int m_viewHeight;
    double m_progress;
    double m_scrollVX;
    double m_scrollVY;

    bool m_loading;
    bool m_desktop;
    bool m_nightMode;
    bool m_noImages;
    bool m_verifyCerts;
    int m_zoom;
    bool m_pageEditing;
    QString m_fieldKind;
    bool m_pageFullscreen;
    QString m_fullscreenMediaUrl;
    bool m_filePickerOpen;
    bool m_cardOpen;
    int m_pendingFileNodeId;
    bool m_pendingFileMultiple;
    bb::cascades::pickers::FilePicker *m_filePicker;

    bool m_attached;
    bool m_downloadReady;
    bool m_pendingInitialNav;
    bool m_restart;
    bool m_stopping;
    bool m_lastLoadFailed;
    bool m_captureFloor;
    bool m_floorNavigated;
    int m_port;
    int m_probes;
    int m_historyIndex;
    int m_tabFloorEntryId;
    QVariantList m_entries;
    QMap<int, QString> m_evals;
    QMap<int, QStringList> m_saves;
    QList<QPair<QString, QString> > m_pendingSaves;
    QMap<QString, QFile*> m_saveFiles;
    QMap<QString, QString> m_saveStreams;
    QSet<QString> m_userCanceledDownloads;
    QMap<QObject*, InvokeMeta> m_invokeMeta;
    PendingTabSnapshot m_pendingTab;
    int m_nextSaveId;
    int m_nextTabId;

    QString m_searchEngine;
    QVariantList m_visits;
    QVariantList m_bookmarks;
    QVariantList m_downloads;
    QVariantList m_tabs;
    int m_activeTab;
};

#endif
