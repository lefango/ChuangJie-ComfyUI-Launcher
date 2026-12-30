#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVector>

#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>

namespace cj::tela {

struct TelaError {
    QString code;
    QString message;
    bool ok = true;
};

TelaError failure(const QString& code, const QString& message);

enum class TelaAssetKind {
    Image,
    Video,
    Audio,
};

enum class TelaAssetRole {
    Reference,
    FirstFrame,
    LastFrame,
};

enum class TelaJobStatus {
    Queued,
    InProgress,
    Completed,
    Failed,
    Cancelled,
    Unknown,
};

QString assetKindName(TelaAssetKind kind);
QString jobStatusName(TelaJobStatus status);
std::optional<TelaAssetKind> assetKindForPath(const QString& path);

struct TelaAssetReference {
    QString id;
    QString name;
    TelaAssetKind kind = TelaAssetKind::Image;
    TelaAssetRole role = TelaAssetRole::Reference;
    QString path;
};

struct TelaRenderRequest {
    QString mode = QStringLiteral("full-reference");
    QString prompt;
    QVector<TelaAssetReference> references;
    std::optional<TelaAssetReference> firstFrame;
    std::optional<TelaAssetReference> lastFrame;
    std::optional<QString> model;
    std::optional<QString> sampler;
    QString audioMode = QStringLiteral("generate");
    std::optional<QString> audioPath;
    std::optional<double> seconds;
    std::optional<int> frames;
    std::optional<int> width;
    std::optional<int> height;
    std::optional<int> seed;
    std::optional<int> stageOneSteps;
    std::optional<int> stageTwoSteps;
    std::optional<QString> latentUpscaler;
};

struct TelaServerStatus {
    bool healthy = false;
    bool ready = false;
    QString detail;
    std::optional<QString> version;
};

struct TelaModelInfo {
    QString id;
    QString name;
    QString family;
    QStringList capabilities;
    bool isUpscaler = false;
};

struct TelaJobState {
    QString id;
    TelaJobStatus status = TelaJobStatus::Unknown;
    double progress = 0.0;
    bool previewAvailable = false;
    std::optional<int> previewSequence;
    QString prompt;
    std::optional<double> elapsedSeconds;
    std::optional<QString> error;
    std::optional<QString> previewUrl;
    std::optional<QString> contentUrl;
};

struct TelaReleaseAsset {
    QString version;
    QString variant;
    QUrl downloadUrl;
    QString sha256;
    qint64 size = 0;
    std::optional<QString> releasePage;
};

struct TelaManagedVersion {
    QString version;
    QString variant;
    QString directory;
    QString executable;
    QString sha256;
    QDateTime installedAt;
};

struct TelaUpdateProgress {
    QString stage;
    QString message;
    std::optional<double> percent;
};

struct TelaJobRecord {
    TelaJobState job;
    QString outputName;
    QString outputPath;
    QString requestPrompt;
    qint64 createdAt = 0;
    qint64 updatedAt = 0;
};

QJsonObject jobStateToJson(const TelaJobState& state);
TelaError jobStateFromJson(const QJsonObject& object, TelaJobState* state);
QJsonObject jobRecordToJson(const TelaJobRecord& record);
TelaError jobRecordFromJson(const QJsonObject& object, TelaJobRecord* record);

class TelaRequestPolicy final {
public:
    static constexpr int MaxPromptLength = 20'000;
    static constexpr int MaxReferences = 16;
    static constexpr int MaxAssetBytes = 1024LL * 1024 * 1024;

    static TelaError validate(const TelaRenderRequest& request);
    static std::optional<QString> sizeText(const TelaRenderRequest& request);
    static QJsonObject buildPayload(const TelaRenderRequest& request);
    static TelaError validateModelId(const QString& id, const QString& field = QStringLiteral("model"));
    static TelaError validateAsset(const std::optional<TelaAssetReference>& asset,
        TelaAssetRole allowedRole, const QString& field);
};

class TelaPathPolicy final {
public:
    static TelaError isWithin(const QString& root, const QString& path);
    static TelaError ensureNoReparse(const QString& path);
    static TelaError ensureDirectory(const QString& path, QString* normalized = nullptr);
    static TelaError validateAbsoluteFile(const QString& path, const QStringList& extensions,
        qint64 maxBytes, QString* normalized = nullptr);
    static TelaError validateOutputName(const QString& name);
};

struct TelaModelFile {
    QString relativePath;
    QString fullPath;
};

class TelaModelLibrary final {
public:
    static constexpr const char* DiffusionModels = "diffusion_models";
    static constexpr const char* LatentUpscalers = "latent_upscale_models";
    static constexpr const char* TextEncoders = "text_encoders";
    static constexpr const char* Vae = "vae";

    static TelaError enumerate(const QString& modelsRoot, const QString& folder,
        QVector<TelaModelFile>* files);
    static TelaError resolve(const QString& modelsRoot, const QString& folder,
        const QString& relativePath, QString* fullPath);
    static TelaError listModels(const QString& modelsRoot, QVector<TelaModelInfo>* models);
};

class TelaCodecLibrary final {
public:
    static TelaError arguments(const QString& modelsRoot, QStringList* arguments);
};

struct TelaHttpRequest {
    QByteArray method = QByteArrayLiteral("GET");
    QUrl url;
    QMap<QString, QString> headers;
    QByteArray body;
    int timeoutMs = 30'000;
    qint64 maxResponseBytes = 4LL * 1024 * 1024;
};

struct TelaHttpResult {
    int status = 0;
    QByteArray body;
    QMap<QString, QString> headers;
    QUrl effectiveUrl;
    QString error;
    bool timedOut = false;
    bool cancelled = false;

    bool networkOk() const { return error.isEmpty() && status > 0; }
    bool success() const { return networkOk() && status >= 200 && status < 300; }
};

using TelaCancelled = std::function<bool()>;

class TelaHttpPort {
public:
    virtual ~TelaHttpPort() = default;
    virtual TelaHttpResult request(const TelaHttpRequest& request, TelaCancelled cancelled) = 0;
    virtual TelaHttpResult download(const TelaHttpRequest& request, const QString& destination,
        qint64 maxBytes, TelaCancelled cancelled);
};

class QtTelaHttpPort final : public TelaHttpPort {
public:
    QtTelaHttpPort();
    ~QtTelaHttpPort() override;
    QtTelaHttpPort(const QtTelaHttpPort&) = delete;
    QtTelaHttpPort& operator=(const QtTelaHttpPort&) = delete;

    TelaHttpResult request(const TelaHttpRequest& request, TelaCancelled cancelled) override;
    TelaHttpResult download(const TelaHttpRequest& request, const QString& destination,
        qint64 maxBytes, TelaCancelled cancelled) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

using TelaDownloadProgress = std::function<void(qint64 bytes, std::optional<qint64> totalBytes)>;

struct TelaDownloadResult {
    bool ok = false;
    QString error;
    qint64 bytes = 0;
    QByteArray sha256;
};

class TelaDownloadPort {
public:
    virtual ~TelaDownloadPort() = default;
    virtual TelaDownloadResult download(const QUrl& source, const QString& destination,
        const QByteArray& expectedSha256, std::optional<qint64> expectedSize,
        TelaDownloadProgress progress, TelaCancelled cancelled) = 0;
};

class QtTelaDownloadPort final : public TelaDownloadPort {
public:
    QtTelaDownloadPort();
    ~QtTelaDownloadPort() override;
    QtTelaDownloadPort(const QtTelaDownloadPort&) = delete;
    QtTelaDownloadPort& operator=(const QtTelaDownloadPort&) = delete;

    TelaDownloadResult download(const QUrl& source, const QString& destination,
        const QByteArray& expectedSha256, std::optional<qint64> expectedSize,
        TelaDownloadProgress progress, TelaCancelled cancelled) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct TelaProcessLaunch {
    QString executable;
    QString workingDirectory;
    QStringList arguments;
    QProcessEnvironment environment;
};

struct TelaProcessResult {
    bool ok = false;
    int exitCode = -1;
    QByteArray standardOutput;
    QByteArray standardError;
    bool timedOut = false;
    bool cancelled = false;
    QString message;
};

struct TelaProcessOutput {
    bool errorStream = false;
    QString line;
};

class TelaProcessSession {
public:
    virtual ~TelaProcessSession() = default;
    virtual bool running() const = 0;
    virtual int exitCode() const = 0;
    virtual void stop() = 0;
};

class TelaProcessPort {
public:
    virtual ~TelaProcessPort() = default;
    virtual TelaError run(const TelaProcessLaunch& launch, std::chrono::milliseconds timeout,
        TelaCancelled cancelled, TelaProcessResult* result) = 0;
    virtual std::unique_ptr<TelaProcessSession> start(const TelaProcessLaunch& launch,
        std::function<void(const TelaProcessOutput&)> output, TelaError* error) = 0;
};

class QtTelaProcessPort final : public TelaProcessPort {
public:
    QtTelaProcessPort() = default;
    ~QtTelaProcessPort() override = default;

    TelaError run(const TelaProcessLaunch& launch, std::chrono::milliseconds timeout,
        TelaCancelled cancelled, TelaProcessResult* result) override;
    std::unique_ptr<TelaProcessSession> start(const TelaProcessLaunch& launch,
        std::function<void(const TelaProcessOutput&)> output, TelaError* error) override;
};

class TelaClient final {
public:
    TelaClient(TelaHttpPort& http, QUrl endpoint, QByteArray apiKey);

    QUrl endpoint() const { return endpoint_; }

    TelaError checkStatus(TelaCancelled cancelled, TelaServerStatus* status) const;
    TelaError listModels(TelaCancelled cancelled, QVector<TelaModelInfo>* models) const;
    TelaError submitVideo(const TelaRenderRequest& request, TelaCancelled cancelled,
        TelaJobState* job) const;
    TelaError getJob(const QString& id, TelaCancelled cancelled, TelaJobState* job) const;
    TelaError downloadPreview(const QString& id, TelaCancelled cancelled,
        QByteArray* bytes) const;
    TelaError downloadVideo(const QString& id, const QString& destination, qint64 maxBytes,
        TelaCancelled cancelled) const;
    TelaError cancelJob(const QString& id, TelaCancelled cancelled) const;

    static TelaError validateJobId(const QString& id);

private:
    TelaHttpResult get(const QString& path, int timeoutMs, qint64 maxBytes,
        TelaCancelled cancelled) const;
    TelaHttpResult post(const QString& path, const QByteArray& body, int timeoutMs,
        qint64 maxBytes, TelaCancelled cancelled) const;
    TelaHttpResult remove(const QString& path, int timeoutMs, TelaCancelled cancelled) const;
    TelaError ensureSuccess(const TelaHttpResult& response, const QString& action) const;
    TelaError parseJob(const QJsonObject& object, const QString& fallbackId,
        bool requireProgress, TelaJobState* job) const;
    QString urlFor(const QString& path) const;
    QString sanitize(const QString& value) const;

    TelaHttpPort& http_;
    QUrl endpoint_;
    QByteArray apiKey_;
};

struct TelaUpdateOptions {
    QUrl releasesApi = QUrl(QStringLiteral("https://api.github.com/repos/sfumato-ai/tela/releases?per_page=10"));
    QUrl latestEndpoint = QUrl(QStringLiteral("https://github.com/sfumato-ai/tela/releases/latest"));
    QUrl atomEndpoint = QUrl(QStringLiteral("https://github.com/sfumato-ai/tela/releases.atom"));
    bool allowLocalTestEndpoints = false;
};

class TelaUpdateService final {
public:
    static constexpr int DefaultReleaseLimit = 3;

    TelaUpdateService(QString installationRoot, TelaDownloadPort& downloads,
        TelaProcessPort& process, TelaHttpPort& http,
        TelaUpdateOptions options = {});

    QString installationRoot() const { return installationRoot_; }
    QString managedRoot() const;
    QString versionsRoot() const;
    QString currentMetadataPath() const;
    QString versionDirectory(const QString& version, const QString& variant) const;

    TelaError readCurrent(TelaManagedVersion* version, bool* exists) const;
    TelaError listInstalled(QVector<TelaManagedVersion>* versions) const;
    static TelaError validateReleaseAsset(const TelaReleaseAsset& asset,
        bool allowLocal = false);
    TelaError listReleases(const QUrl& apiEndpoint, int maxReleases,
        TelaCancelled cancelled, QVector<TelaReleaseAsset>* assets) const;
    TelaError install(const TelaReleaseAsset& asset, bool runDoctor,
        const std::function<void(const TelaUpdateProgress&)>& progress,
        TelaCancelled cancelled, TelaManagedVersion* installed);
    TelaError activate(const TelaManagedVersion& version, TelaCancelled cancelled);

    void setDownloadPolicy(std::chrono::milliseconds retryDelay,
        int attemptsPerSource);
    std::chrono::milliseconds retryDelay() const { return retryDelay_; }
    int attemptsPerSource() const { return attemptsPerSource_; }

private:
    struct Paths {
        QString managedRoot;
        QString versionsRoot;
        QString downloadsRoot;
        QString current;
    };

    struct Receipt {
        TelaManagedVersion version;
        qint64 archiveSize = 0;
    };

    TelaError listApiReleases(const QUrl& endpoint, int maxReleases,
        TelaCancelled cancelled, QVector<TelaReleaseAsset>* assets) const;
    TelaError listFallbackReleases(int maxReleases, TelaCancelled cancelled,
        QVector<TelaReleaseAsset>* assets) const;
    TelaError parseRelease(const QJsonObject& release, TelaCancelled cancelled,
        QVector<TelaReleaseAsset>* assets) const;
    TelaError readChecksums(const QUrl& url, TelaCancelled cancelled,
        QMap<QString, QString>* checksums) const;
    TelaError readRemoteSize(const QUrl& url, TelaCancelled cancelled,
        qint64* size) const;
    TelaError verifyReceipt(const QString& directory, Receipt* receipt) const;
    TelaError verifyExecutable(const TelaManagedVersion& version, bool runDoctor,
        const std::function<void(const TelaUpdateProgress&)>& progress,
        TelaCancelled cancelled) const;
    TelaError writeReceipt(const TelaManagedVersion& version, qint64 archiveSize,
        TelaCancelled cancelled) const;
    TelaError writeCurrent(const TelaManagedVersion& version, TelaCancelled cancelled) const;
    TelaError extractArchive(const QString& archive, const QString& target,
        TelaCancelled cancelled) const;
    TelaError validateManagedPath(const QString& path) const;
    bool releaseAssetUrlAllowed(const QUrl& url, const QString& version,
        const QString& fileName) const;
    bool metadataUrlAllowed(const QUrl& url, bool officialApi) const;
    bool localEndpointAllowed(const QUrl& url) const;
    bool isAllowedDownloadHost(const QString& host) const;
    QString repository() const;
    QString managedRootPath() const;

    QString installationRoot_;
    TelaDownloadPort& downloads_;
    TelaProcessPort& process_;
    TelaHttpPort& http_;
    TelaUpdateOptions options_;
    std::chrono::milliseconds retryDelay_{2000};
    int attemptsPerSource_ = 3;
};

struct TelaServerRequest {
    QString executable;
    QString executableDirectory;
    QString checkpointPath;
    QString modelsRoot;
    QString workDirectory;
    QString cacheDirectory;
    QStringList codecArguments;
    QProcessEnvironment environment;
};

class TelaServerPort {
public:
    virtual ~TelaServerPort() = default;
    virtual TelaError ensureReady(const TelaServerRequest& request, TelaCancelled cancelled,
        std::shared_ptr<TelaClient>* client) = 0;
    virtual void stop() = 0;
    virtual TelaServerStatus status() const = 0;
    virtual std::shared_ptr<TelaClient> client() const = 0;
};

class LocalTelaServer final : public TelaServerPort {
public:
    LocalTelaServer(TelaHttpPort& http, TelaProcessPort& process);
    ~LocalTelaServer() override;

    TelaError ensureReady(const TelaServerRequest& request, TelaCancelled cancelled,
        std::shared_ptr<TelaClient>* client) override;
    void stop() override;
    TelaServerStatus status() const override;
    std::shared_ptr<TelaClient> client() const override { return client_; }

    void setLogSink(std::function<void(const QString&)> sink);
    void setStartupTimeout(std::chrono::milliseconds timeout);

private:
    TelaError start(const TelaServerRequest& request, TelaCancelled cancelled);

    TelaHttpPort& http_;
    TelaProcessPort& process_;
    std::unique_ptr<TelaProcessSession> session_;
    std::shared_ptr<TelaClient> client_;
    QString boundCheckpoint_;
    QStringList boundCodecs_;
    TelaServerStatus status_;
    QByteArray apiKey_;
    std::function<void(const QString&)> logSink_;
    std::chrono::milliseconds startupTimeout_{30'000};
    QString lastError_;
};

class TelaJobStore final {
public:
    explicit TelaJobStore(const QString& storagePath);

    QString storagePath() const { return storagePath_; }
    TelaError load(QVector<TelaJobRecord>* records) const;
    TelaError upsert(const TelaJobRecord& record) const;
    TelaError remove(const QString& id) const;
    TelaError recoverInterrupted(const QString& reason) const;

private:
    TelaError readDocument(QJsonObject* root, bool* exists) const;
    TelaError writeDocument(const QJsonObject& root) const;

    QString storagePath_;
};

struct TelaServiceOptions {
    std::chrono::milliseconds pollInterval{1000};
    int submitTimeoutMs = 30'000;
    qint64 maxOutputBytes = 1024LL * 1024 * 1024;
    TelaProcessPort* mediaTools = nullptr;
};

struct TelaRenderCallbacks {
    std::function<void(const TelaJobState&)> job;
    std::function<void(const QString& jobId, const QByteArray& preview)> preview;
};

struct TelaRenderResult {
    TelaJobState job;
    QString outputName;
    QString outputPath;
};

class TelaService final {
public:
    TelaService(QString installationRoot, QString modelsRoot, TelaUpdateService& updates,
        TelaServerPort& server, TelaHttpPort& http,
        TelaServiceOptions options = {});
    ~TelaService();

    TelaError status(TelaCancelled cancelled, TelaServerStatus* status) const;
    TelaError listModels(TelaCancelled cancelled, QVector<TelaModelInfo>* models) const;
    TelaError render(const TelaRenderRequest& request, TelaCancelled cancelled,
        const TelaRenderCallbacks& callbacks, TelaRenderResult* result);
    TelaError cancelJob(const QString& id, TelaCancelled cancelled);
    TelaError loadHistory(QVector<TelaJobRecord>* records) const;
    TelaError recoverInterruptedJobs();
    TelaError listAssets(QJsonArray* assets) const;
    TelaError importAssets(const QStringList& localPaths, TelaCancelled cancelled, QStringList* importedIds) const;
    TelaError resolveAsset(const QString& id, TelaAssetRole role, TelaAssetReference* asset) const;
    TelaError favoriteOutput(const QString& name, QString* libraryPath);
    QString outputPath(const QString& name) const;
    static QJsonObject jobView(const TelaJobRecord& record);

    TelaJobStore& jobStore() { return jobs_; }
    const TelaJobStore& jobStore() const { return jobs_; }

private:
    TelaError managedVersion(TelaManagedVersion* version) const;
    TelaError serverRequest(const TelaManagedVersion& version, const QString& checkpointPath,
        TelaServerRequest* request) const;
    TelaError saveOutput(const std::shared_ptr<TelaClient>& client, const QString& jobId,
        const QString& prompt, TelaRenderResult* result, TelaCancelled cancelled);
    TelaError writeOutputMetadata(const QString& path, const TelaJobRecord& record) const;
    TelaError updateRecord(const TelaJobRecord& record) const;
    QString safeOutputPath(const QString& name) const;
    QString mediaLibraryRoot() const;
    QString outputRoot() const;

    QString installationRoot_;
    QString modelsRoot_;
    TelaUpdateService& updates_;
    TelaServerPort& server_;
    TelaHttpPort& http_;
    TelaServiceOptions options_;
    TelaJobStore jobs_;
    mutable std::mutex renderMutex_;
};

QProcessEnvironment managedProcessEnvironment(const QString& installationRoot);

} // namespace cj::tela
