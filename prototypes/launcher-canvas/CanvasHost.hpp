#pragma once

#include <QObject>
#include <QUrl>
#include <QWindow>
#include <QPointer>
#include <QFile>
#include <QTextStream>
#include <QTemporaryDir>
#include <WebView2.h>

#include <memory>

class CanvasHost final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QWindow *webWindow READ webWindow CONSTANT)
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    Q_PROPERTY(QString address READ address NOTIFY addressChanged)
    Q_PROPERTY(QString message READ message NOTIFY messageChanged)

public:
    explicit CanvasHost(QUrl address, QString profileDirectory, bool running, QObject *parent = nullptr);
    void setEventLogPath(QString path);
    ~CanvasHost() override;

    QWindow *webWindow() const;
    bool running() const;
    QString address() const;
    QString message() const;

    Q_INVOKABLE void setRunning(bool running);
    Q_INVOKABLE void setAddress(const QString &address);

signals:
    void runningChanged();
    void addressChanged();
    void messageChanged();
    void externalNavigationRequested(const QString &url);

private:
    void setMessage(QString message);
    void updateBounds();
    void createController(quint64 generation);
    bool attachEvents(quint64 generation);
    void handleNavigation(const QString &url, bool isMainFrame, bool *cancel);
    void closeController();
    void logEvent(const QString &kind, const QString &detail = {});

    QWindow *window_ = nullptr;
    QUrl address_;
    QString profileDirectory_;
    QString message_;
    QString eventLogPath_;
    std::unique_ptr<QTemporaryDir> temporaryProfile_;
    bool running_ = false;
    quint64 generation_ = 0;
    ICoreWebView2Environment *environment_ = nullptr;
    ICoreWebView2Controller *controller_ = nullptr;
    ICoreWebView2 *webView_ = nullptr;
    EventRegistrationToken navigationToken_{};
    EventRegistrationToken frameNavigationToken_{};
    EventRegistrationToken newWindowToken_{};
    EventRegistrationToken permissionToken_{};
    EventRegistrationToken navigationCompletedToken_{};
};
