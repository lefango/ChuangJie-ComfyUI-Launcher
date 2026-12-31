#include "cj/business/sharing/share_tunnel.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QThread>

namespace cj::sharing {
namespace {

constexpr qint64 kMaxTunnelExecutableBytes = 128LL * 1024 * 1024;

class QtTunnelProcess final : public TunnelProcess {
public:
    ~QtTunnelProcess() override { stop(); }

    bool start(const TunnelInvocation& invocation) override
    {
        if (process_ != nullptr) {
            stop();
        }
        process_ = std::make_unique<QProcess>();
        process_->setProgram(invocation.executable);
        process_->setArguments(invocation.arguments);
        if (!invocation.workingDirectory.isEmpty()) {
            process_->setWorkingDirectory(invocation.workingDirectory);
        }
        process_->setProcessChannelMode(QProcess::MergedChannels);
        process_->start();
        return process_->waitForStarted(5000);
    }

    bool isRunning() const override
    {
        return process_ != nullptr && process_->state() != QProcess::NotRunning;
    }

    void stop() override
    {
        if (process_ == nullptr) {
            return;
        }
        if (process_->state() != QProcess::NotRunning) {
            process_->terminate();
            if (!process_->waitForFinished(1500)) {
                process_->kill();
                process_->waitForFinished(1500);
            }
        }
        process_.reset();
    }

    QByteArray takeOutput() override
    {
        return process_ == nullptr ? QByteArray() : process_->readAllStandardOutput();
    }

    bool waitForOutput(std::chrono::milliseconds timeout) override
    {
        if (process_ == nullptr) {
            return false;
        }
        return process_->waitForReadyRead(static_cast<int>(timeout.count()));
    }

private:
    std::unique_ptr<QProcess> process_;
};

class QtTunnelProcessFactory final : public TunnelProcessFactory {
public:
    std::unique_ptr<TunnelProcess> create() override { return std::make_unique<QtTunnelProcess>(); }
};

QtTunnelProcessFactory& defaultFactory()
{
    static QtTunnelProcessFactory factory;
    return factory;
}

bool verifySha256(const QString& path, const QString& expected, QString* actual = nullptr)
{
    if (expected.trimmed().isEmpty()) {
        return false;
    }
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile() || info.isSymLink() || info.size() <= 0
        || info.size() > kMaxTunnelExecutableBytes) {
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file)) {
        return false;
    }
    const QString digest = QString::fromLatin1(hash.result().toHex());
    if (actual != nullptr) {
        *actual = digest;
    }
    return digest.compare(expected.trimmed(), Qt::CaseInsensitive) == 0;
}

bool writeBytes(const QString& path, const QByteArray& bytes, QString* error)
{
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        *error = QStringLiteral("无法创建隧道程序临时文件。");
        return false;
    }
    if (file.write(bytes) != bytes.size() || !file.flush()) {
        file.cancelWriting();
        *error = QStringLiteral("写入隧道程序失败。");
        return false;
    }
    if (!file.commit()) {
        *error = QStringLiteral("提交隧道程序失败。");
        return false;
    }
    return true;
}

} // namespace

ShareTunnel::ShareTunnel(TunnelProcessFactory* factory)
    : factory_(factory != nullptr ? factory : &defaultFactory())
{
}

ShareTunnel::~ShareTunnel()
{
    stop();
}

QString ShareTunnel::cacheFileName(const TunnelDistribution& distribution)
{
    const QString digest = distribution.sha256.trimmed().toLower();
    if (digest.size() != 64) {
        return {};
    }
    return QStringLiteral("cloudflared-") + digest.left(12) + QStringLiteral(".exe");
}

QString ShareTunnel::publicAddress(const QByteArray& output)
{
    static const QRegularExpression pattern(
        QStringLiteral(R"(https://[a-z0-9]+(?:-[a-z0-9]+)*\.trycloudflare\.com(?=\s|/|$))"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch match = pattern.match(QString::fromUtf8(output));
    return match.hasMatch() ? match.captured(0).toLower() : QString();
}

QString ShareTunnel::locate(const QString& cacheDirectory, const TunnelDistribution& distribution,
    QString* error) const
{
    const QString expected = distribution.sha256.trimmed().toLower();
    if (expected.size() != 64 || distribution.url.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Cloudflare 隧道发行清单无效。");
        }
        return {};
    }
    const QStringList bundledCandidates{
        QDir(cacheDirectory).filePath(QStringLiteral("../../app/dependencies/cloudflared.exe")),
        QDir(cacheDirectory).filePath(QStringLiteral("../../dependencies/cloudflared.exe")),
        QDir(cacheDirectory).filePath(QStringLiteral("../dependencies/cloudflared.exe")),
    };
    for (const QString& bundled : bundledCandidates) {
        if (verifySha256(bundled, expected)) {
            return QDir::cleanPath(bundled);
        }
    }
    if (!QDir().mkpath(cacheDirectory)) {
        if (error != nullptr) {
            *error = QStringLiteral("无法创建隧道缓存目录。");
        }
        return {};
    }
    const QString cached = QDir(cacheDirectory).filePath(cacheFileName(distribution));
    if (verifySha256(cached, expected)) {
        return cached;
    }
    if (error != nullptr) {
        *error = QStringLiteral("Cloudflare 隧道程序不存在或 SHA-256 校验失败。");
    }
    return {};
}

bool ShareTunnel::start(const QUrl& origin, const QString& cacheDirectory,
    const TunnelDistribution& distribution, QString* error, std::chrono::milliseconds timeout,
    std::chrono::milliseconds pollInterval, const std::function<bool()>& cancelled)
{
    stop();
    if (cancelled && cancelled()) {
        if (error != nullptr)
            *error = QStringLiteral("分享隧道连接已取消。");
        return false;
    }
    const QString executable = locate(cacheDirectory, distribution, error);
    if (executable.isEmpty()) {
        return false;
    }
    process_ = factory_->create();
    if (process_ == nullptr) {
        if (error != nullptr) {
            *error = QStringLiteral("无法创建隧道进程。");
        }
        return false;
    }
    TunnelInvocation invocation{
        executable,
        QStringList{QStringLiteral("tunnel"), QStringLiteral("--no-autoupdate"), QStringLiteral("--url"),
            origin.toString(QUrl::FullyEncoded)},
        QFileInfo(executable).absolutePath(),
    };
    if (!process_->start(invocation)) {
        if (error != nullptr) {
            *error = QStringLiteral("无法启动 Cloudflare 隧道。");
        }
        process_.reset();
        return false;
    }

    const auto deadline = std::chrono::steady_clock::now() + timeout;
    QByteArray collected;
    while (std::chrono::steady_clock::now() < deadline) {
        if (cancelled && cancelled()) {
            if (error != nullptr)
                *error = QStringLiteral("分享隧道连接已取消。");
            stop();
            return false;
        }
        if (!process_->isRunning()) {
            collected.append(process_->takeOutput());
            const QString found = publicAddress(collected);
            if (!found.isEmpty()) {
                address_ = QUrl(found);
                return true;
            }
            if (error != nullptr) {
                *error = QStringLiteral("Cloudflare 隧道已退出，请重试。");
            }
            process_.reset();
            return false;
        }
        collected.append(process_->takeOutput());
        const QString found = publicAddress(collected);
        if (!found.isEmpty()) {
            address_ = QUrl(found);
            return true;
        }
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now());
        if (remaining.count() <= 0) {
            break;
        }
        process_->waitForOutput(std::min(pollInterval, remaining));
        QThread::msleep(static_cast<unsigned long>(std::max<qint64>(1, pollInterval.count() / 4)));
    }
    if (error != nullptr) {
        *error = QStringLiteral("连接 Cloudflare 隧道超时，请检查网络后重试。");
    }
    stop();
    return false;
}

void ShareTunnel::stop()
{
    if (process_ != nullptr) {
        process_->stop();
        process_.reset();
    }
    address_ = {};
}

QUrl ShareTunnel::address() const
{
    return process_ != nullptr && process_->isRunning() ? address_ : QUrl();
}

bool ShareTunnel::running() const
{
    return process_ != nullptr && process_->isRunning() && address_.isValid();
}

} // namespace cj::sharing
