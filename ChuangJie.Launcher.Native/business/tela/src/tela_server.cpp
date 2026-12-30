#include "cj/business/tela/tela_service.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLockFile>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QTcpServer>
#include <QThread>

#include <algorithm>
#include <chrono>

namespace cj::tela {

namespace {

class JobLock final {
public:
    explicit JobLock(const QString& path)
        : lock_(path)
    {
        lock_.setStaleLockTime(10'000);
        locked_ = lock_.tryLock(2000);
    }

    bool locked() const { return locked_; }

private:
    QLockFile lock_;
    bool locked_ = false;
};

} // namespace

LocalTelaServer::LocalTelaServer(TelaHttpPort& http, TelaProcessPort& process)
    : http_(http)
    , process_(process)
{
}

LocalTelaServer::~LocalTelaServer()
{
    stop();
}

void LocalTelaServer::setLogSink(std::function<void(const QString&)> sink)
{
    logSink_ = std::move(sink);
}

void LocalTelaServer::setStartupTimeout(std::chrono::milliseconds timeout)
{
    startupTimeout_ = timeout;
}

TelaServerStatus LocalTelaServer::status() const
{
    return status_;
}

TelaError LocalTelaServer::ensureReady(const TelaServerRequest& request,
    TelaCancelled cancelled, std::shared_ptr<TelaClient>* client)
{
    if (client == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 客户端输出为空。"));
    if (session_ && session_->running() && client_
        && boundCheckpoint_.compare(request.checkpointPath, Qt::CaseInsensitive) == 0
        && boundCodecs_ == request.codecArguments) {
        *client = client_;
        return {};
    }
    stop();
    if (auto error = start(request, std::move(cancelled)); !error.ok) {
        stop();
        return error;
    }
    *client = client_;
    return {};
}

void LocalTelaServer::stop()
{
    if (client_)
        client_.reset();
    if (session_) {
        session_->stop();
        session_.reset();
    }
    boundCheckpoint_.clear();
    boundCodecs_.clear();
    status_ = {};
    apiKey_.clear();
}

TelaError LocalTelaServer::start(const TelaServerRequest& request, TelaCancelled cancelled)
{
    const QFileInfo executable(request.executable);
    if (!executable.isFile() || executable.size() <= 0)
        return failure(QStringLiteral("not_installed"),
            QStringLiteral("Tela 可执行文件不存在，请先安装版本。"));
    if (auto error = TelaPathPolicy::ensureNoReparse(executable.absoluteFilePath()); !error.ok)
        return error;
    if (request.modelsRoot.trimmed().isEmpty())
        return failure(QStringLiteral("models_missing"), QStringLiteral("Tela 模型库路径为空。"));
    QString work;
    QString cache;
    if (auto error = TelaPathPolicy::ensureDirectory(request.workDirectory, &work); !error.ok)
        return error;
    if (auto error = TelaPathPolicy::ensureDirectory(request.cacheDirectory, &cache); !error.ok)
        return error;

    QTcpServer probe;
    if (!probe.listen(QHostAddress::LocalHost, 0))
        return failure(QStringLiteral("port_unavailable"),
            QStringLiteral("无法为 Tela 服务分配本地端口。"));
    const quint16 port = probe.serverPort();
    probe.close();

    QByteArray key;
    for (int index = 0; index < 8; ++index) {
        key.append(QStringLiteral("%1")
                       .arg(QRandomGenerator::system()->generate(), 8, 16, QLatin1Char('0'))
                       .toUtf8());
    }
    apiKey_ = key;
    QProcessEnvironment environment = request.environment;
    if (environment.isEmpty())
        environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("TELA_API_KEY"), QString::fromUtf8(apiKey_));
    environment.insert(QStringLiteral("TELA_OFFLINE"), QStringLiteral("1"));
    environment.insert(QStringLiteral("TELA_CACHE"), cache);

    TelaProcessLaunch launch;
    launch.executable = executable.absoluteFilePath();
    launch.workingDirectory = executable.absolutePath();
    launch.environment = environment;
    launch.arguments = QStringList{
        QStringLiteral("serve"),
        QStringLiteral("--listen"),
        QStringLiteral("127.0.0.1:%1").arg(port),
        QStringLiteral("--allow-local-paths"),
        QStringLiteral("--start-free"),
        QStringLiteral("--idle-unload-seconds"),
        QStringLiteral("90"),
        QStringLiteral("--models"),
        QDir::toNativeSeparators(request.modelsRoot),
        QStringLiteral("--work-dir"),
        QDir::toNativeSeparators(work),
        QStringLiteral("--checkpoint"),
        QDir::toNativeSeparators(request.checkpointPath),
    };
    launch.arguments.append(request.codecArguments);

    lastError_.clear();
    TelaError startError;
    auto output = [this](const TelaProcessOutput& value) {
        QString line = value.line.trimmed();
        if (line.isEmpty())
            return;
        if (!apiKey_.isEmpty())
            line.replace(QString::fromUtf8(apiKey_), QStringLiteral("***"));
        lastError_ = line;
        if (logSink_)
            logSink_(line);
    };
    session_ = process_.start(launch, output, &startError);
    if (!session_) {
        if (!startError.ok)
            return startError;
        return failure(QStringLiteral("process_start"), QStringLiteral("Tela 服务启动失败。"));
    }
    client_ = std::make_shared<TelaClient>(http_,
        QUrl(QStringLiteral("http://127.0.0.1:%1/").arg(port)), apiKey_);
    boundCheckpoint_ = request.checkpointPath;
    boundCodecs_ = request.codecArguments;
    status_ = TelaServerStatus{false, false, QStringLiteral("Tela 服务正在启动"), std::nullopt};

    const auto deadline = std::chrono::steady_clock::now() + startupTimeout_;
    while (true) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        if (cancelled && cancelled())
            return failure(QStringLiteral("cancelled"), QStringLiteral("Tela 服务启动已取消。"));
        if (!session_ || !session_->running()) {
            const QString detail = lastError_.isEmpty()
                ? QStringLiteral("Tela 服务已退出。")
                : QStringLiteral("Tela 服务已退出：") + lastError_;
            return failure(QStringLiteral("server_exited"), detail);
        }
        TelaServerStatus detected;
        const TelaError check = client_->checkStatus(cancelled, &detected);
        if (check.ok) {
            status_ = detected;
            if (detected.ready)
                return {};
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            return failure(QStringLiteral("timeout"),
                QStringLiteral("Tela 服务未能在限定时间内启动。"));
        }
        QThread::msleep(350);
    }
}

TelaJobStore::TelaJobStore(const QString& storagePath)
    : storagePath_(QFileInfo(storagePath).absoluteFilePath())
{
}

TelaError TelaJobStore::readDocument(QJsonObject* root, bool* exists) const
{
    if (root == nullptr || exists == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 任务存储输出为空。"));
    *exists = QFileInfo::exists(storagePath_);
    if (!*exists) {
        *root = QJsonObject{{QStringLiteral("version"), 1},
            {QStringLiteral("jobs"), QJsonArray{}}};
        return {};
    }
    QFile file(storagePath_);
    if (!file.open(QIODevice::ReadOnly))
        return failure(QStringLiteral("io_error"),
            QStringLiteral("无法读取 Tela 任务历史。"));
    if (file.size() > 16LL * 1024 * 1024)
        return failure(QStringLiteral("invalid_history"),
            QStringLiteral("Tela 任务历史文件过大。"));
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return failure(QStringLiteral("invalid_history"),
            QStringLiteral("Tela 任务历史文件格式无效。"));
    *root = document.object();
    if (!root->value(QStringLiteral("jobs")).isArray())
        root->insert(QStringLiteral("jobs"), QJsonArray{});
    if (!root->value(QStringLiteral("version")).isDouble())
        root->insert(QStringLiteral("version"), 1);
    return {};
}

TelaError TelaJobStore::writeDocument(const QJsonObject& root) const
{
    if (auto error = TelaPathPolicy::ensureDirectory(QFileInfo(storagePath_).absolutePath());
        !error.ok)
        return error;
    QSaveFile file(storagePath_);
    if (!file.open(QIODevice::WriteOnly))
        return failure(QStringLiteral("io_error"),
            QStringLiteral("无法写入 Tela 任务历史。"));
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (file.write(bytes) != bytes.size() || !file.commit())
        return failure(QStringLiteral("io_error"),
            QStringLiteral("无法提交 Tela 任务历史。"));
    return {};
}

TelaError TelaJobStore::load(QVector<TelaJobRecord>* records) const
{
    if (records == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 任务输出为空。"));
    JobLock lock(storagePath_ + QStringLiteral(".lock"));
    if (!lock.locked())
        return failure(QStringLiteral("history_busy"),
            QStringLiteral("Tela 任务历史正被另一项操作占用。"));
    QJsonObject root;
    bool exists = false;
    if (auto error = readDocument(&root, &exists); !error.ok)
        return error;
    QVector<TelaJobRecord> parsed;
    const QJsonArray values = root.value(QStringLiteral("jobs")).toArray();
    for (const QJsonValue& value : values) {
        if (!value.isObject())
            continue;
        TelaJobRecord record;
        if (jobRecordFromJson(value.toObject(), &record).ok)
            parsed.append(record);
    }
    *records = parsed;
    return {};
}

TelaError TelaJobStore::upsert(const TelaJobRecord& record) const
{
    if (record.job.id.isEmpty())
        return failure(QStringLiteral("invalid_job_id"), QStringLiteral("Tela 任务 ID 无效。"));
    JobLock lock(storagePath_ + QStringLiteral(".lock"));
    if (!lock.locked())
        return failure(QStringLiteral("history_busy"),
            QStringLiteral("Tela 任务历史正被另一项操作占用。"));
    QJsonObject root;
    bool exists = false;
    if (auto error = readDocument(&root, &exists); !error.ok)
        return error;
    QVector<TelaJobRecord> records;
    for (const QJsonValue& value : root.value(QStringLiteral("jobs")).toArray()) {
        if (!value.isObject())
            continue;
        TelaJobRecord existing;
        if (jobRecordFromJson(value.toObject(), &existing).ok)
            records.append(existing);
    }
    records.erase(std::remove_if(records.begin(), records.end(),
                      [&](const TelaJobRecord& item) { return item.job.id == record.job.id; }),
        records.end());
    TelaJobRecord stored = record;
    if (stored.createdAt <= 0)
        stored.createdAt = QDateTime::currentMSecsSinceEpoch();
    stored.updatedAt = QDateTime::currentMSecsSinceEpoch();
    records.append(stored);
    std::sort(records.begin(), records.end(), [](const TelaJobRecord& left,
                                                  const TelaJobRecord& right) {
        return left.updatedAt < right.updatedAt;
    });
    if (records.size() > 200)
        records = records.mid(records.size() - 200);
    QJsonArray values;
    for (const TelaJobRecord& item : records)
        values.append(jobRecordToJson(item));
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("jobs"), values);
    return writeDocument(root);
}

TelaError TelaJobStore::remove(const QString& id) const
{
    if (id.isEmpty())
        return failure(QStringLiteral("invalid_job_id"), QStringLiteral("Tela 任务 ID 无效。"));
    JobLock lock(storagePath_ + QStringLiteral(".lock"));
    if (!lock.locked())
        return failure(QStringLiteral("history_busy"),
            QStringLiteral("Tela 任务历史正被另一项操作占用。"));
    QJsonObject root;
    bool exists = false;
    if (auto error = readDocument(&root, &exists); !error.ok)
        return error;
    QJsonArray values;
    for (const QJsonValue& value : root.value(QStringLiteral("jobs")).toArray()) {
        if (value.isObject()
            && value.toObject().value(QStringLiteral("id")).toString() == id)
            continue;
        values.append(value);
    }
    root.insert(QStringLiteral("jobs"), values);
    return writeDocument(root);
}

TelaError TelaJobStore::recoverInterrupted(const QString& reason) const
{
    JobLock lock(storagePath_ + QStringLiteral(".lock"));
    if (!lock.locked())
        return failure(QStringLiteral("history_busy"),
            QStringLiteral("Tela 任务历史正被另一项操作占用。"));
    QJsonObject root;
    bool exists = false;
    if (auto error = readDocument(&root, &exists); !error.ok)
        return error;
    bool changed = false;
    QJsonArray values;
    for (const QJsonValue& value : root.value(QStringLiteral("jobs")).toArray()) {
        if (!value.isObject()) {
            values.append(value);
            continue;
        }
        QJsonObject object = value.toObject();
        const QString status = object.value(QStringLiteral("status")).toString().toLower();
        if (status == QStringLiteral("queued") || status == QStringLiteral("pending")
            || status == QStringLiteral("in_progress")
            || status == QStringLiteral("processing")
            || status == QStringLiteral("running")) {
            object.insert(QStringLiteral("status"), QStringLiteral("failed"));
            object.insert(QStringLiteral("error"), reason);
            object.insert(QStringLiteral("updated_at"), QDateTime::currentMSecsSinceEpoch());
            changed = true;
        }
        values.append(object);
    }
    if (!changed)
        return {};
    root.insert(QStringLiteral("jobs"), values);
    return writeDocument(root);
}

} // namespace cj::tela
