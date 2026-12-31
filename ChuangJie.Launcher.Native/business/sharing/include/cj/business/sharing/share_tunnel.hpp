#pragma once

#include <QDateTime>
#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <chrono>
#include <functional>
#include <memory>

namespace cj::sharing {

struct TunnelDistribution {
    QUrl url;
    QString sha256;
};

struct TunnelStartResult {
    QUrl address;
    QString error;
    bool cancelled = false;
    bool timedOut = false;
};

struct TunnelInvocation {
    QString executable;
    QStringList arguments;
    QString workingDirectory;
};

class TunnelProcess {
public:
    virtual ~TunnelProcess() = default;
    virtual bool start(const TunnelInvocation& invocation) = 0;
    virtual bool isRunning() const = 0;
    virtual void stop() = 0;
    virtual QByteArray takeOutput() = 0;
    virtual bool waitForOutput(std::chrono::milliseconds timeout) = 0;
};

class TunnelProcessFactory {
public:
    virtual ~TunnelProcessFactory() = default;
    virtual std::unique_ptr<TunnelProcess> create() = 0;
};

class ShareTunnel final {
public:
    explicit ShareTunnel(TunnelProcessFactory* factory = nullptr);
    ~ShareTunnel();

    ShareTunnel(const ShareTunnel&) = delete;
    ShareTunnel& operator=(const ShareTunnel&) = delete;

    bool start(const QUrl& origin, const QString& cacheDirectory, const TunnelDistribution& distribution,
        QString* error = nullptr, std::chrono::milliseconds timeout = std::chrono::minutes(2),
        std::chrono::milliseconds pollInterval = std::chrono::milliseconds(50),
        const std::function<bool()>& cancelled = {});
    void stop();
    QUrl address() const;
    bool running() const;
    static QString cacheFileName(const TunnelDistribution& distribution);
    static QString publicAddress(const QByteArray& output);

private:
    QString locate(const QString& cacheDirectory, const TunnelDistribution& distribution,
        QString* error) const;

    TunnelProcessFactory* factory_ = nullptr;
    std::unique_ptr<TunnelProcess> process_;
    QUrl address_;
};

} // namespace cj::sharing
