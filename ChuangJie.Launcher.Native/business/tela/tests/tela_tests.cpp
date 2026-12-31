#include "cj/business/tela/tela_service.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <zlib.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>

using namespace cj::tela;

namespace {

void require(bool condition, const QString& message)
{
    if (!condition)
        throw std::runtime_error(message.toStdString());
}

std::unique_ptr<QTemporaryDir> fixtureDirectory(const QString& label)
{
    auto directory = std::make_unique<QTemporaryDir>(
        QDir(QDir::tempPath()).filePath(QStringLiteral("cj-tela-%1-XXXXXX").arg(label)));
    require(directory->isValid(), QStringLiteral("temporary directory failed"));
    return directory;
}

void writeFile(const QString& path, const QByteArray& bytes)
{
    require(QDir().mkpath(QFileInfo(path).absolutePath()), QStringLiteral("mkdir failed"));
    QFile file(path);
    require(file.open(QIODevice::WriteOnly | QIODevice::Truncate), QStringLiteral("open failed"));
    require(file.write(bytes) == bytes.size(), QStringLiteral("write failed"));
}

QByteArray readFile(const QString& path)
{
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), QStringLiteral("read failed"));
    return file.readAll();
}

QString sha256Hex(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

void appendU16(QByteArray& output, quint16 value)
{
    output.append(static_cast<char>(value & 0xFF));
    output.append(static_cast<char>((value >> 8) & 0xFF));
}

void appendU32(QByteArray& output, quint32 value)
{
    appendU16(output, static_cast<quint16>(value & 0xFFFF));
    appendU16(output, static_cast<quint16>((value >> 16) & 0xFFFF));
}

struct ZipFixtureEntry {
    QByteArray name;
    QByteArray bytes;
    bool deflate = false;
    quint32 externalAttributes = 0x20 | (0x8000u << 16);
};

QByteArray deflateRaw(const QByteArray& input)
{
    z_stream stream{};
    require(deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8,
                Z_DEFAULT_STRATEGY)
            == Z_OK,
        QStringLiteral("deflate init failed"));
    QByteArray output(static_cast<qsizetype>(compressBound(input.size())), '\0');
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(input.constData()));
    stream.avail_in = static_cast<uInt>(input.size());
    stream.next_out = reinterpret_cast<Bytef*>(output.data());
    stream.avail_out = static_cast<uInt>(output.size());
    const int result = deflate(&stream, Z_FINISH);
    output.resize(static_cast<qsizetype>(stream.total_out));
    deflateEnd(&stream);
    require(result == Z_STREAM_END, QStringLiteral("deflate failed"));
    return output;
}

QByteArray makeZip(const QVector<ZipFixtureEntry>& entries)
{
    QByteArray output;
    QVector<quint32> offsets;
    QVector<QByteArray> compressed;
    offsets.reserve(entries.size());
    compressed.reserve(entries.size());
    for (const ZipFixtureEntry& entry : entries) {
        const QByteArray data = entry.deflate ? deflateRaw(entry.bytes) : entry.bytes;
        compressed.append(data);
        offsets.append(static_cast<quint32>(output.size()));
        const quint32 crc = crc32(0L, Z_NULL, 0);
        const quint32 digest = crc32(crc,
            reinterpret_cast<const Bytef*>(entry.bytes.constData()),
            static_cast<uInt>(entry.bytes.size()));
        appendU32(output, 0x04034b50);
        appendU16(output, 20);
        appendU16(output, 0x0800);
        appendU16(output, entry.deflate ? 8 : 0);
        appendU16(output, 0);
        appendU16(output, 0);
        appendU32(output, digest);
        appendU32(output, static_cast<quint32>(data.size()));
        appendU32(output, static_cast<quint32>(entry.bytes.size()));
        appendU16(output, static_cast<quint16>(entry.name.size()));
        appendU16(output, 0);
        output.append(entry.name);
        output.append(data);
    }
    const quint32 centralOffset = static_cast<quint32>(output.size());
    for (qsizetype index = 0; index < entries.size(); ++index) {
        const ZipFixtureEntry& entry = entries[index];
        const QByteArray& data = compressed[index];
        const quint32 crc = crc32(0L, Z_NULL, 0);
        const quint32 digest = crc32(crc,
            reinterpret_cast<const Bytef*>(entry.bytes.constData()),
            static_cast<uInt>(entry.bytes.size()));
        appendU32(output, 0x02014b50);
        appendU16(output, 20);
        appendU16(output, 20);
        appendU16(output, 0x0800);
        appendU16(output, entry.deflate ? 8 : 0);
        appendU16(output, 0);
        appendU16(output, 0);
        appendU32(output, digest);
        appendU32(output, static_cast<quint32>(data.size()));
        appendU32(output, static_cast<quint32>(entry.bytes.size()));
        appendU16(output, static_cast<quint16>(entry.name.size()));
        appendU16(output, 0);
        appendU16(output, 0);
        appendU16(output, 0);
        appendU16(output, 0);
        appendU32(output, entry.externalAttributes);
        appendU32(output, offsets[index]);
        output.append(entry.name);
    }
    const quint32 centralSize = static_cast<quint32>(output.size()) - centralOffset;
    appendU32(output, 0x06054b50);
    appendU16(output, 0);
    appendU16(output, 0);
    appendU16(output, static_cast<quint16>(entries.size()));
    appendU16(output, static_cast<quint16>(entries.size()));
    appendU32(output, centralSize);
    appendU32(output, centralOffset);
    appendU16(output, 0);
    return output;
}

QByteArray zipWithExecutable(const QByteArray& executable = "fixture executable")
{
    return makeZip({ZipFixtureEntry{QByteArrayLiteral("tela.exe"), executable, true}});
}

struct HttpRequest {
    QByteArray method;
    QByteArray path;
    QMap<QString, QString> headers;
    QByteArray body;
};

struct HttpResponse {
    int status = 200;
    QMap<QString, QString> headers;
    QByteArray body;
    int delayMs = 0;
};

class LocalHttpFixture final {
public:
    using Responder = std::function<HttpResponse(const HttpRequest&)>;

    explicit LocalHttpFixture(Responder responder)
        : responder_(std::move(responder))
    {
        thread_ = std::thread([this]() { acceptLoop(); });
        std::unique_lock lock(mutex_);
        ready_.wait(lock, [this]() { return port_ != 0 || listenFailed_; });
        require(!listenFailed_, QStringLiteral("fixture listen failed"));
    }

    ~LocalHttpFixture()
    {
        stop_ = true;
        if (thread_.joinable())
            thread_.join();
    }

    QString baseUrl() const
    {
        return QStringLiteral("http://127.0.0.1:%1").arg(port_);
    }

    QVector<HttpRequest> requests() const
    {
        std::lock_guard lock(mutex_);
        return requests_;
    }

private:
    void acceptLoop()
    {
        QTcpServer server;
        if (!server.listen(QHostAddress::LocalHost, 0)) {
            {
                std::lock_guard lock(mutex_);
                listenFailed_ = true;
            }
            ready_.notify_all();
            return;
        }
        {
            std::lock_guard lock(mutex_);
            port_ = server.serverPort();
        }
        ready_.notify_all();
        while (!stop_) {
            if (!server.waitForNewConnection(100))
                continue;
            std::unique_ptr<QTcpSocket> socket(server.nextPendingConnection());
            if (socket)
                serve(socket.get());
        }
    }

    void serve(QTcpSocket* socket)
    {
        QByteArray raw;
        while (!raw.contains("\r\n\r\n") && socket->waitForReadyRead(2000))
            raw += socket->readAll();
        const qsizetype headerEnd = raw.indexOf("\r\n\r\n");
        if (headerEnd < 0)
            return;
        const QList<QByteArray> lines = raw.left(headerEnd).split('\n');
        HttpRequest request;
        if (!lines.isEmpty()) {
            const QList<QByteArray> first = lines.first().trimmed().split(' ');
            if (first.size() >= 2) {
                request.method = first[0];
                request.path = first[1];
            }
        }
        qint64 contentLength = 0;
        for (const QByteArray& line : lines.mid(1)) {
            const QByteArray trimmed = line.trimmed();
            const qsizetype separator = trimmed.indexOf(':');
            if (separator <= 0)
                continue;
            const QString key = QString::fromLatin1(trimmed.left(separator)).toLower();
            const QString value = QString::fromUtf8(trimmed.mid(separator + 1).trimmed());
            request.headers.insert(key, value);
            if (key == QStringLiteral("content-length"))
                contentLength = value.toLongLong();
        }
        request.body = raw.mid(headerEnd + 4);
        while (request.body.size() < contentLength && socket->waitForReadyRead(2000))
            request.body += socket->readAll();
        {
            std::lock_guard lock(mutex_);
            requests_.append(request);
        }
        const HttpResponse response = responder_(request);
        if (response.delayMs > 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(response.delayMs));
        QByteArray head = QByteArrayLiteral("HTTP/1.1 ")
            + QByteArray::number(response.status) + QByteArrayLiteral(" ")
            + (response.status == 204 ? QByteArrayLiteral("No Content")
                                      : response.status == 404 ? QByteArrayLiteral("Not Found")
                                                               : response.status == 403
                    ? QByteArrayLiteral("Forbidden")
                    : response.status == 302 ? QByteArrayLiteral("Found")
                                             : QByteArrayLiteral("OK"))
            + QByteArrayLiteral("\r\n");
        QMap<QString, QString> headers = response.headers;
        if (!headers.contains(QStringLiteral("content-length")))
            headers.insert(QStringLiteral("content-length"),
                QString::number(response.body.size()));
        headers.insert(QStringLiteral("connection"), QStringLiteral("close"));
        for (auto it = headers.cbegin(); it != headers.cend(); ++it)
            head += it.key().toLatin1() + QByteArrayLiteral(": ") + it.value().toUtf8()
                + QByteArrayLiteral("\r\n");
        head += QByteArrayLiteral("\r\n");
        socket->write(head);
        if (request.method != QByteArrayLiteral("HEAD") && response.status != 204)
            socket->write(response.body);
        socket->waitForBytesWritten(2000);
        socket->disconnectFromHost();
    }

    Responder responder_;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    mutable std::mutex mutex_;
    std::condition_variable ready_;
    quint16 port_ = 0;
    bool listenFailed_ = false;
    QVector<HttpRequest> requests_;
};

class FakeProcessPort final : public TelaProcessPort {
public:
    TelaError run(const TelaProcessLaunch& launch, std::chrono::milliseconds,
        TelaCancelled, TelaProcessResult* result) override
    {
        commands.append(launch);
        *result = TelaProcessResult{};
        result->ok = true;
        result->exitCode = 0;
        result->standardOutput = QByteArrayLiteral("Tela fixture");
        return {};
    }

    std::unique_ptr<TelaProcessSession> start(const TelaProcessLaunch&,
        std::function<void(const TelaProcessOutput&)>, TelaError* error) override
    {
        if (error != nullptr)
            *error = failure(QStringLiteral("not_supported"),
                QStringLiteral("fake process does not start servers"));
        return nullptr;
    }

    QVector<TelaProcessLaunch> commands;
};

class FixtureServerPort final : public TelaServerPort {
public:
    FixtureServerPort(TelaHttpPort& http, const QString& baseUrl)
        : client_(std::make_shared<TelaClient>(http, QUrl(baseUrl), QByteArrayLiteral("fixture-key")))
    {
    }

    TelaError ensureReady(const TelaServerRequest&, TelaCancelled,
        std::shared_ptr<TelaClient>* client) override
    {
        *client = client_;
        return {};
    }

    void stop() override { stopped = true; }
    TelaServerStatus status() const override
    {
        return TelaServerStatus{true, true, QStringLiteral("fixture"), QStringLiteral("v0.5.26")};
    }
    std::shared_ptr<TelaClient> client() const override { return client_; }

    const std::shared_ptr<TelaClient>& fixtureClient() const { return client_; }
    bool stopped = false;

private:
    std::shared_ptr<TelaClient> client_;
};

QString writeModels(const QString& root)
{
    const QString models = QDir(root).filePath(QStringLiteral("models"));
    const QString diffusion = QDir(models).filePath(QStringLiteral("diffusion_models"));
    QDir().mkpath(diffusion);
    writeFile(QDir(diffusion).filePath(QStringLiteral("minimax_h3_model.safetensors")),
        QByteArrayLiteral("fixture"));
    return models;
}

QString installFakeVersion(const QString& root)
{
    const QString versions = QDir(root).filePath(
        QStringLiteral("tools/tela/versions/v0.5.26-cu128"));
    QDir().mkpath(versions);
    const QString executable = QDir(versions).filePath(QStringLiteral("tela.exe"));
    writeFile(executable, QByteArrayLiteral("fixture"));
    const QString sha = QString(64, QLatin1Char('a'));
    QJsonObject receipt;
    receipt.insert(QStringLiteral("version"), QStringLiteral("v0.5.26"));
    receipt.insert(QStringLiteral("variant"), QStringLiteral("cu128"));
    receipt.insert(QStringLiteral("sha256"), sha);
    receipt.insert(QStringLiteral("archive_size"), 7);
    receipt.insert(QStringLiteral("executable"), QStringLiteral("tela.exe"));
    receipt.insert(QStringLiteral("installed_at"),
        QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    writeFile(QDir(versions).filePath(QStringLiteral(".tela-receipt.json")),
        QJsonDocument(receipt).toJson(QJsonDocument::Compact));
    QJsonObject current;
    current.insert(QStringLiteral("version"), QStringLiteral("v0.5.26"));
    current.insert(QStringLiteral("variant"), QStringLiteral("cu128"));
    current.insert(QStringLiteral("directory"), QDir::cleanPath(versions));
    current.insert(QStringLiteral("executable"), QDir::cleanPath(executable));
    current.insert(QStringLiteral("sha256"), sha);
    current.insert(QStringLiteral("installed_at"),
        QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    writeFile(QDir(root).filePath(QStringLiteral("tools/tela/current.json")),
        QJsonDocument(current).toJson(QJsonDocument::Compact));
    return versions;
}

TelaReleaseAsset localAsset(const QString& baseUrl, const QByteArray& archive)
{
    TelaReleaseAsset asset;
    asset.version = QStringLiteral("v0.5.26");
    asset.variant = QStringLiteral("cu128");
    asset.downloadUrl = QUrl(baseUrl + QStringLiteral("/download.zip"));
    asset.sha256 = sha256Hex(archive);
    asset.size = archive.size();
    asset.releasePage = baseUrl + QStringLiteral("/release");
    return asset;
}

TelaUpdateOptions localOptions(const QString& baseUrl)
{
    TelaUpdateOptions options;
    options.releasesApi = QUrl(baseUrl + QStringLiteral("/api/releases"));
    options.latestEndpoint = QUrl(baseUrl + QStringLiteral("/sfumato-ai/tela/releases/latest"));
    options.atomEndpoint = QUrl(baseUrl + QStringLiteral("/sfumato-ai/tela/releases.atom"));
    options.allowLocalTestEndpoints = true;
    return options;
}

void payloadAndPolicy()
{
    auto temp = fixtureDirectory(QStringLiteral("payload"));
    const QString reference = QDir(temp->path()).filePath(QStringLiteral("reference.png"));
    const QString audio = QDir(temp->path()).filePath(QStringLiteral("voice.wav"));
    writeFile(reference, QByteArrayLiteral("png"));
    writeFile(audio, QByteArrayLiteral("wav"));
    TelaRenderRequest request;
    request.prompt = QStringLiteral("a paper boat on a quiet lake");
    request.references.append(TelaAssetReference{QStringLiteral("image-1"),
        QStringLiteral("reference"), TelaAssetKind::Image, TelaAssetRole::Reference, reference});
    request.audioMode = QStringLiteral("path");
    request.audioPath = audio;
    request.frames = 73;
    request.width = 736;
    request.height = 1024;
    request.stageOneSteps = 6;
    request.stageTwoSteps = 2;
    request.latentUpscaler = QStringLiteral("minimax_h3_latent_upscaler_3d_conv_v1_bf16.safetensors");
    const QJsonObject payload = TelaRequestPolicy::buildPayload(request);
    require(payload.value(QStringLiteral("audio")).toString() == QStringLiteral("forced"),
        QStringLiteral("audio path mode maps to forced"));
    require(payload.value(QStringLiteral("size")).toString() == QStringLiteral("352x512"),
        QStringLiteral("base size for two-stage"));
    require(payload.value(QStringLiteral("steps")).toInt() == 8,
        QStringLiteral("steps are summed"));
    const QJsonArray refs = payload.value(QStringLiteral("refs")).toArray();
    require(refs.size() == 2 && refs.at(1).toString() == audio,
        QStringLiteral("audio path appended to refs"));
    const QJsonArray options = payload.value(QStringLiteral("options")).toArray();
    require(options.size() == 1
            && options.first().toString()
                == QStringLiteral("latent-upscaler=%1:6+2:size=736x1024")
                    .arg(*request.latentUpscaler),
        QStringLiteral("latent upscaler option"));
    TelaRenderRequest single = request;
    single.stageTwoSteps.reset();
    single.latentUpscaler.reset();
    const QJsonObject singlePayload = TelaRequestPolicy::buildPayload(single);
    require(singlePayload.value(QStringLiteral("size")).toString() == QStringLiteral("736x1024")
            && singlePayload.value(QStringLiteral("steps")).toInt() == 6
            && singlePayload.value(QStringLiteral("options")).toArray().isEmpty(),
        QStringLiteral("single pass payload"));

    TelaRenderRequest bad = request;
    bad.audioPath = QStringLiteral("relative.wav");
    require(!TelaRequestPolicy::validate(bad).ok, QStringLiteral("relative audio rejected"));
    bad = request;
    bad.latentUpscaler = QStringLiteral("nested/upscaler.safetensors");
    require(!TelaRequestPolicy::validate(bad).ok, QStringLiteral("nested upscaler rejected"));
    bad = request;
    bad.width = 700;
    require(!TelaRequestPolicy::validate(bad).ok, QStringLiteral("non-32 width rejected"));
    bad = request;
    bad.stageTwoSteps = 2;
    bad.stageOneSteps.reset();
    require(!TelaRequestPolicy::validate(bad).ok, QStringLiteral("two-stage needs one-stage steps"));
    TelaRenderRequest firstLast;
    firstLast.prompt = QStringLiteral("test");
    firstLast.mode = QStringLiteral("first-last-frame");
    require(!TelaRequestPolicy::validate(firstLast).ok, QStringLiteral("first frame required"));
}

void modelAndCodecLibraries()
{
    auto temp = fixtureDirectory(QStringLiteral("models"));
    const QString root = QDir(temp->path()).filePath(QStringLiteral("models"));
    const QString category = QDir(root).filePath(QStringLiteral("diffusion_models"));
    const QString nested = QDir(category).filePath(QStringLiteral("Minimax-h3"));
    QDir().mkpath(nested);
    writeFile(QDir(category).filePath(QStringLiteral("nested.safetensors")), QByteArrayLiteral("one"));
    writeFile(QDir(nested).filePath(QStringLiteral("nested.safetensors")), QByteArrayLiteral("two"));
    writeFile(QDir(nested).filePath(QStringLiteral("ignored.bin")), QByteArrayLiteral("three"));
    QVector<TelaModelFile> files;
    require(TelaModelLibrary::enumerate(root, QStringLiteral("diffusion_models"), &files).ok
            && files.size() == 2,
        QStringLiteral("model enumeration includes direct and one nested level"));
    QString resolved;
    require(TelaModelLibrary::resolve(root, QStringLiteral("diffusion_models"),
                QStringLiteral("Minimax-h3/nested.safetensors"), &resolved)
            .ok,
        QStringLiteral("nested model resolve"));
    require(!TelaModelLibrary::resolve(root, QStringLiteral("diffusion_models"),
                 QStringLiteral("../outside.safetensors"), &resolved)
                .ok,
        QStringLiteral("traversal rejected"));
    require(!TelaModelLibrary::resolve(root, QStringLiteral("diffusion_models"),
                 QStringLiteral("one/two/model.safetensors"), &resolved)
                .ok,
        QStringLiteral("deep path rejected"));
    require(!TelaModelLibrary::resolve(root, QStringLiteral("unknown"),
                 QStringLiteral("model.safetensors"), &resolved)
                .ok,
        QStringLiteral("unknown category rejected"));

    const QString codecRoot = QDir(temp->path()).filePath(QStringLiteral("codec"));
    writeFile(QDir(codecRoot).filePath(
                  QStringLiteral("text_encoders/Minimax-h3/qwen3vl_32b_heretic_minimax_h3_nvfp4.safetensors")),
        QByteArrayLiteral("text"));
    writeFile(QDir(codecRoot).filePath(
                  QStringLiteral("vae/Minimax-h3/minimax_h3_video_vae_mt_fp16.safetensors")),
        QByteArrayLiteral("video"));
    writeFile(QDir(codecRoot).filePath(
                  QStringLiteral("vae/Minimax-h3/minimax_h3_audio_vae_mt_fp32.safetensors")),
        QByteArrayLiteral("audio"));
    writeFile(QDir(codecRoot).filePath(
                  QStringLiteral("text_encoders/other/qwen3vl_8b_int8_convrot.safetensors")),
        QByteArrayLiteral("other"));
    QStringList arguments;
    require(TelaCodecLibrary::arguments(codecRoot, &arguments).ok && arguments.size() == 6,
        QStringLiteral("single category codec fallback"));
    require(arguments.at(0) == QStringLiteral("--text-encoder")
            && arguments.at(2) == QStringLiteral("--video-vae-decode")
            && arguments.at(4) == QStringLiteral("--audio-vae"),
        QStringLiteral("codec argument order"));

    const QString defaultRoot = QDir(temp->path()).filePath(QStringLiteral("codec-default"));
    writeFile(QDir(defaultRoot).filePath(
                  QStringLiteral("text_encoders/qwen3vl_32b_minimax_h3_int8_convrot.safetensors")),
        QByteArrayLiteral("default"));
    writeFile(QDir(defaultRoot).filePath(
                  QStringLiteral("text_encoders/Minimax-h3/qwen3vl_32b_heretic_minimax_h3_nvfp4.safetensors")),
        QByteArrayLiteral("backup"));
    writeFile(QDir(defaultRoot).filePath(
                  QStringLiteral("vae/one/minimax_h3_video_vae_mt_fp16.safetensors")),
        QByteArrayLiteral("v1"));
    writeFile(QDir(defaultRoot).filePath(
                  QStringLiteral("vae/two/minimax_h3_video_vae_mt_fp16.safetensors")),
        QByteArrayLiteral("v2"));
    arguments.clear();
    require(TelaCodecLibrary::arguments(defaultRoot, &arguments).ok && arguments.isEmpty(),
        QStringLiteral("default and ambiguous codecs stay unset"));
}

void clientLifecycle()
{
    LocalHttpFixture fixture([](const HttpRequest& request) {
        const QByteArray path = request.path;
        if (path == QByteArrayLiteral("/health"))
            return HttpResponse{200, {}, QByteArrayLiteral("{\"version\":\"v0.5.26\"}")};
        if (path == QByteArrayLiteral("/readyz"))
            return HttpResponse{200, {}, QByteArrayLiteral("{\"ready\":true}")};
        if (path == QByteArrayLiteral("/v1/models"))
            return HttpResponse{200, {},
                QByteArrayLiteral("{\"data\":[{\"id\":\"minimax_h3_model.safetensors\",\"name\":\"H3\",\"family\":\"h3\",\"capabilities\":{\"video\":true}}]}")};
        if (path == QByteArrayLiteral("/v1/videos") && request.method == QByteArrayLiteral("POST"))
            return HttpResponse{202, {}, QByteArrayLiteral("{\"id\":\"job-1\",\"status\":\"queued\",\"progress\":0}")};
        if (path == QByteArrayLiteral("/v1/videos/job-1") && request.method == QByteArrayLiteral("DELETE"))
            return HttpResponse{204, {}, {}};
        if (path == QByteArrayLiteral("/v1/videos/job-1"))
            return HttpResponse{200, {},
                QByteArrayLiteral("{\"id\":\"job-1\",\"status\":\"in_progress\",\"progress\":42.5,\"preview_available\":true,\"preview_seq\":3}")};
        if (path == QByteArrayLiteral("/v1/videos/job-1/preview"))
            return HttpResponse{200, {{QStringLiteral("content-type"), QStringLiteral("image/png")}},
                QByteArray("\x89PNG", 4)};
        if (path == QByteArrayLiteral("/v1/videos/job-1/content"))
            return HttpResponse{200, {{QStringLiteral("content-type"), QStringLiteral("video/mp4")}},
                QByteArray("\x00\x01\x02", 3)};
        return HttpResponse{404, {}, QByteArrayLiteral("{\"error\":{\"message\":\"missing\"}}")};
    });
    QtTelaHttpPort http;
    TelaClient client(http, QUrl(fixture.baseUrl()), QByteArrayLiteral("fixture-key"));
    TelaServerStatus status;
    require(client.checkStatus({}, &status).ok && status.healthy && status.ready
            && status.version == QStringLiteral("v0.5.26"),
        QStringLiteral("status"));
    QVector<TelaModelInfo> models;
    require(client.listModels({}, &models).ok && models.size() == 1
            && models.first().capabilities.contains(QStringLiteral("video")),
        QStringLiteral("models"));
    TelaRenderRequest request;
    request.prompt = QStringLiteral("test");
    request.seconds = 1;
    request.model = QStringLiteral("minimax_h3_model.safetensors");
    TelaJobState job;
    require(client.submitVideo(request, {}, &job).ok && job.id == QStringLiteral("job-1")
            && job.status == TelaJobStatus::Queued,
        QStringLiteral("submit"));
    require(client.getJob(QStringLiteral("job-1"), {}, &job).ok
            && job.status == TelaJobStatus::InProgress && job.progress == 42.5,
        QStringLiteral("poll"));
    QByteArray preview;
    require(client.downloadPreview(QStringLiteral("job-1"), {}, &preview).ok
            && preview.size() == 4,
        QStringLiteral("preview"));
    auto download = fixtureDirectory(QStringLiteral("client-download"));
    const QString output = QDir(download->path()).filePath(QStringLiteral("out.mp4"));
    require(client.downloadVideo(QStringLiteral("job-1"), output, 1024, {}).ok
            && readFile(output).size() == 3,
        QStringLiteral("content"));
    require(client.cancelJob(QStringLiteral("job-1"), {}).ok, QStringLiteral("cancel"));
    const QVector<HttpRequest> requests = fixture.requests();
    require(std::any_of(requests.cbegin(), requests.cend(), [](const HttpRequest& item) {
                return item.path == QByteArrayLiteral("/v1/videos")
                    && item.method == QByteArrayLiteral("POST")
                    && item.headers.value(QStringLiteral("authorization"))
                        == QStringLiteral("Bearer fixture-key")
                    && !item.body.isEmpty();
            }),
        QStringLiteral("authorized POST with body"));

    auto missing = LocalHttpFixture([](const HttpRequest&) {
        return HttpResponse{200, {}, QByteArrayLiteral("{\"id\":\"job-1\",\"status\":\"queued\"}")};
    });
    TelaClient missingClient(http, QUrl(missing.baseUrl()), QByteArrayLiteral("key"));
    require(!missingClient.getJob(QStringLiteral("job-1"), {}, &job).ok,
        QStringLiteral("missing progress rejected"));
}

void updateValidation()
{
    const TelaReleaseAsset valid{
        QStringLiteral("v0.5.26"),
        QStringLiteral("cu128"),
        QUrl(QStringLiteral("https://github.com/sfumato-ai/tela/releases/download/v0.5.26/tela-windows-x86_64-cu128.zip")),
        QString(64, QLatin1Char('a')),
        1024,
        std::nullopt,
    };
    require(TelaUpdateService::validateReleaseAsset(valid).ok,
        QStringLiteral("valid release"));
    require(TelaUpdateService::validateReleaseAsset(valid, false).ok,
        QStringLiteral("official release accepted"));
    for (const TelaReleaseAsset& invalid : {
             TelaReleaseAsset{valid.version, valid.variant,
                 QUrl(QStringLiteral("http://github.com/sfumato-ai/tela/releases/download/v0.5.26/tela-windows-x86_64-cu128.zip")),
                 valid.sha256, valid.size, std::nullopt},
             TelaReleaseAsset{valid.version, valid.variant,
                 QUrl(QStringLiteral("https://example.com/tela.zip")), valid.sha256,
                 valid.size, std::nullopt},
             TelaReleaseAsset{valid.version, valid.variant, valid.downloadUrl,
                 QString(63, QLatin1Char('0')), valid.size, std::nullopt},
             TelaReleaseAsset{valid.version, QStringLiteral("cu121"), valid.downloadUrl,
                 valid.sha256, valid.size, std::nullopt},
         }) {
        require(!TelaUpdateService::validateReleaseAsset(invalid).ok,
            QStringLiteral("invalid release rejected"));
    }
    require(!TelaUpdateService::validateReleaseAsset(
                 TelaReleaseAsset{valid.version, valid.variant,
                     QUrl(QStringLiteral("http://127.0.0.1:1/download.zip")), valid.sha256,
                     valid.size, std::nullopt},
                 false)
                 .ok,
        QStringLiteral("local URL rejected in production mode"));
}

void installAndRollback()
{
    auto temp = fixtureDirectory(QStringLiteral("install"));
    const QByteArray archive = zipWithExecutable();
    LocalHttpFixture fixture([&](const HttpRequest& request) {
        if (request.path == QByteArrayLiteral("/download.zip"))
            return HttpResponse{200, {}, archive};
        return HttpResponse{404, {}, {}};
    });
    const TelaReleaseAsset asset = localAsset(fixture.baseUrl(), archive);
    QtTelaHttpPort http;
    QtTelaDownloadPort download;
    FakeProcessPort process;
    TelaUpdateService service(temp->path(), download, process, http,
        localOptions(fixture.baseUrl()));
    TelaManagedVersion installed;
    require(service.install(asset, true, {}, {}, &installed).ok,
        QStringLiteral("install"));
    require(QFileInfo(installed.executable).isFile(),
        QStringLiteral("installed executable"));
    require(process.commands.size() == 2
            && process.commands.at(0).arguments == QStringList{QStringLiteral("--help")}
            && process.commands.at(1).arguments == QStringList{QStringLiteral("doctor")},
        QStringLiteral("verification commands"));
    require(service.activate(installed, {}).ok, QStringLiteral("activate"));
    TelaManagedVersion current;
    bool exists = false;
    require(service.readCurrent(&current, &exists).ok && exists
            && current.executable == installed.executable,
        QStringLiteral("current metadata"));
    QVector<TelaManagedVersion> versions;
    require(service.listInstalled(&versions).ok && versions.size() == 1,
        QStringLiteral("installed list"));

    const QByteArray newer = zipWithExecutable("newer");
    LocalHttpFixture newerFixture([&](const HttpRequest& request) {
        if (request.path == QByteArrayLiteral("/download.zip"))
            return HttpResponse{200, {}, newer};
        return HttpResponse{404, {}, {}};
    });
    TelaReleaseAsset newerAsset = localAsset(newerFixture.baseUrl(), newer);
    newerAsset.version = QStringLiteral("v0.5.27");
    newerAsset.downloadUrl = QUrl(newerFixture.baseUrl() + QStringLiteral("/download.zip"));
    QtTelaDownloadPort newerDownload;
    FakeProcessPort newerProcess;
    TelaUpdateService newerService(temp->path(), newerDownload, newerProcess, http,
        localOptions(newerFixture.baseUrl()));
    TelaManagedVersion newerInstalled;
    require(newerService.install(newerAsset, false, {}, {}, &newerInstalled).ok,
        QStringLiteral("install newer"));
    require(service.activate(newerInstalled, {}).ok, QStringLiteral("activate newer"));
    require(service.readCurrent(&current, &exists).ok
            && current.version == QStringLiteral("v0.5.27"),
        QStringLiteral("new current"));
    require(service.activate(installed, {}).ok, QStringLiteral("rollback"));
    require(service.readCurrent(&current, &exists).ok
            && current.version == QStringLiteral("v0.5.26"),
        QStringLiteral("rollback current"));
}

void unsafeArchiveAndFallback()
{
    auto temp = fixtureDirectory(QStringLiteral("archive"));
    const QByteArray traversal = makeZip(
        {ZipFixtureEntry{QByteArrayLiteral("../escaped.exe"), QByteArrayLiteral("escape")}});
    LocalHttpFixture traversalFixture([&](const HttpRequest& request) {
        if (request.path == QByteArrayLiteral("/download.zip"))
            return HttpResponse{200, {}, traversal};
        return HttpResponse{404, {}, {}};
    });
    QtTelaHttpPort http;
    QtTelaDownloadPort download;
    FakeProcessPort process;
    TelaUpdateService service(temp->path(), download, process, http,
        localOptions(traversalFixture.baseUrl()));
    TelaManagedVersion installed;
    const TelaError unsafe = service.install(localAsset(traversalFixture.baseUrl(), traversal),
        false, {}, {}, &installed);
    require(!unsafe.ok, QStringLiteral("traversal archive rejected"));
    require(!QFileInfo::exists(QDir(temp->path()).filePath(QStringLiteral("escaped.exe"))),
        QStringLiteral("traversal did not escape"));

    const QByteArray zip = zipWithExecutable("fallback");
    const QString digest = sha256Hex(zip);
    LocalHttpFixture fallback([&](const HttpRequest& request) {
        const QByteArray path = request.path;
        if (path == QByteArrayLiteral("/api/releases"))
            return HttpResponse{403, {}, QByteArrayLiteral("rate limited")};
        if (path == QByteArrayLiteral("/sfumato-ai/tela/releases/latest"))
            return HttpResponse{302,
                {{QStringLiteral("location"),
                    QStringLiteral("/sfumato-ai/tela/releases/tag/v0.5.26")}},
                {}};
        if (path.startsWith(QByteArrayLiteral("/sfumato-ai/tela/releases/tag/")))
            return HttpResponse{200, {}, QByteArrayLiteral("release page")};
        if (path == QByteArrayLiteral("/sfumato-ai/tela/releases.atom")) {
            QByteArray xml = QByteArrayLiteral("<feed>");
            const QByteArray origin = QByteArrayLiteral("http://")
                + request.headers.value(QStringLiteral("host")).toUtf8();
            for (const char* tag : {"v0.5.26", "v0.5.25", "v0.5.24", "v0.5.23"})
                xml += QByteArrayLiteral("<entry><link href=\"") + origin
                    + QByteArrayLiteral("/sfumato-ai/tela/releases/tag/") + tag
                    + QByteArrayLiteral("\"/></entry>");
            xml += QByteArrayLiteral("</feed>");
            return HttpResponse{200, {}, xml};
        }
        if (path.endsWith(QByteArrayLiteral("/SHA256SUMS.txt"))) {
            const QByteArray text = (digest + QStringLiteral("  tela-windows-x86_64-cu128.zip\n")
                                         + digest
                                         + QStringLiteral("  tela-windows-x86_64-cu134.zip\n"))
                                        .toUtf8();
            return HttpResponse{200, {}, text};
        }
        if (request.method == QByteArrayLiteral("HEAD")
            && path.endsWith(QByteArrayLiteral(".zip")))
            return HttpResponse{200, {{QStringLiteral("content-length"), QString::number(zip.size())}},
                {}};
        return HttpResponse{404, {}, {}};
    });
    QtTelaDownloadPort fallbackDownload;
    FakeProcessPort fallbackProcess;
    TelaUpdateService fallbackService(temp->path(), fallbackDownload, fallbackProcess, http,
        localOptions(fallback.baseUrl()));
    QVector<TelaReleaseAsset> assets;
    const TelaError listed = fallbackService.listReleases(
        QUrl(fallback.baseUrl() + QStringLiteral("/api/releases")), 3, {}, &assets);
    require(listed.ok && assets.size() == 6, QStringLiteral("fallback release list"));
    require(assets.first().version == QStringLiteral("v0.5.26")
            && assets.first().sha256 == digest,
        QStringLiteral("fallback asset metadata"));
}

void serviceLifecycleAndFavorite()
{
    auto temp = fixtureDirectory(QStringLiteral("service"));
    const QString models = writeModels(temp->path());
    installFakeVersion(temp->path());
    std::atomic<int> polls{0};
    LocalHttpFixture fixture([&](const HttpRequest& request) {
        const QByteArray path = request.path;
        if (path == QByteArrayLiteral("/v1/videos")
            && request.method == QByteArrayLiteral("POST"))
            return HttpResponse{202, {}, QByteArrayLiteral("{\"id\":\"job-1\",\"status\":\"queued\",\"progress\":0}")};
        if (path == QByteArrayLiteral("/v1/videos/job-1")) {
            const int value = ++polls;
            if (value == 1)
                return HttpResponse{200, {},
                    QByteArrayLiteral("{\"id\":\"job-1\",\"status\":\"in_progress\",\"progress\":50}")};
            return HttpResponse{200, {},
                QByteArrayLiteral("{\"id\":\"job-1\",\"status\":\"completed\",\"progress\":100}")};
        }
        if (path == QByteArrayLiteral("/v1/videos/job-1/content"))
            return HttpResponse{200, {{QStringLiteral("content-type"), QStringLiteral("video/mp4")}},
                QByteArrayLiteral("fake mp4 bytes")};
        return HttpResponse{404, {}, {}};
    });
    QtTelaHttpPort http;
    QtTelaDownloadPort download;
    FakeProcessPort process;
    TelaUpdateService updates(temp->path(), download, process, http, localOptions(fixture.baseUrl()));
    FixtureServerPort server(http, fixture.baseUrl());
    TelaServiceOptions options;
    options.pollInterval = std::chrono::milliseconds{10};
    TelaService service(temp->path(), models, updates, server, http, options);
    TelaRenderRequest request;
    request.prompt = QStringLiteral("service fixture");
    request.model = QStringLiteral("minimax_h3_model.safetensors");
    request.seconds = 1;
    request.width = 512;
    request.height = 512;
    request.stageOneSteps = 4;
    TelaRenderResult result;
    TelaRenderCallbacks callbacks;
    int progressEvents = 0;
    callbacks.job = [&](const TelaJobState&) { ++progressEvents; };
    require(service.render(request, {}, callbacks, &result).ok,
        QStringLiteral("render lifecycle"));
    require(result.job.status == TelaJobStatus::Completed
            && QFileInfo(result.outputPath).isFile()
            && result.outputName.startsWith(QStringLiteral("tela_")),
        QStringLiteral("render output"));
    require(progressEvents >= 3, QStringLiteral("job progress callbacks"));
    QVector<TelaJobRecord> history;
    require(service.loadHistory(&history).ok && history.size() == 1
            && history.first().job.status == TelaJobStatus::Completed
            && history.first().outputName == result.outputName,
        QStringLiteral("history persistence"));
    QString libraryPath;
    require(service.favoriteOutput(result.outputName, &libraryPath).ok
            && QFileInfo(libraryPath).isFile(),
        QStringLiteral("favorite output"));
    const QJsonObject sidecar = QJsonDocument::fromJson(
        readFile(libraryPath + QStringLiteral(".tela.json"))).object();
    require(sidecar.value(QStringLiteral("FavoriteOf")).toString() == result.outputName,
        QStringLiteral("favorite sidecar"));
    QString secondPath;
    require(service.favoriteOutput(result.outputName, &secondPath).ok
            && secondPath == libraryPath,
        QStringLiteral("favorite is idempotent"));
    const QFileInfoList folders = QDir(QDir(temp->path()).filePath(
        QStringLiteral("materials/media_library"))).entryInfoList(
        QDir::Dirs | QDir::NoDotAndDotDot);
    require(folders.size() == 1, QStringLiteral("favorite creates one folder"));

    const QString dropped = QDir(temp->path()).filePath(QStringLiteral("local.mov"));
    writeFile(dropped, QByteArrayLiteral("isolated video fixture"));
    QStringList imported;
    require(service.importAssets({dropped, dropped}, {}, &imported).ok && imported.size() == 1,
        QStringLiteral("local asset import and deduplication"));
    TelaAssetReference linked;
    require(service.resolveAsset(imported.first(), TelaAssetRole::Reference, &linked).ok
            && linked.kind == TelaAssetKind::Video && readFile(linked.path) == readFile(dropped),
        QStringLiteral("asset resolves to committed copy"));
    require(!service.resolveAsset(QStringLiteral("output:../local.mov"), TelaAssetRole::Reference, &linked).ok,
        QStringLiteral("asset traversal rejection"));
    const TelaError cancelledImport = service.importAssets({dropped}, [] { return true; }, &imported);
    require(!cancelledImport.ok && cancelledImport.code == QStringLiteral("cancelled") && imported.isEmpty(),
        QStringLiteral("cancelled import commits nothing"));
    QJsonArray assets;
    require(service.listAssets(&assets).ok && assets.size() == 3, QStringLiteral("assets include output and library"));

    std::atomic<bool> cancel{false};
    std::atomic<int> cancelPolls{0};
    LocalHttpFixture cancelFixture([&](const HttpRequest& request) {
        if (request.path == QByteArrayLiteral("/v1/videos")
            && request.method == QByteArrayLiteral("POST"))
            return HttpResponse{202, {}, QByteArrayLiteral("{\"id\":\"job-2\",\"status\":\"queued\",\"progress\":0}")};
        if (request.path == QByteArrayLiteral("/v1/videos/job-2")
            && request.method == QByteArrayLiteral("DELETE"))
            return HttpResponse{204, {}, {}};
        if (request.path == QByteArrayLiteral("/v1/videos/job-2")) {
            ++cancelPolls;
            return HttpResponse{200, {},
                QByteArrayLiteral("{\"id\":\"job-2\",\"status\":\"in_progress\",\"progress\":25}")};
        }
        return HttpResponse{404, {}, {}};
    });
    FixtureServerPort cancelServer(http, cancelFixture.baseUrl());
    TelaService cancelService(temp->path(), models, updates, cancelServer, http, options);
    TelaRenderCallbacks cancelCallbacks;
    cancelCallbacks.job = [&](const TelaJobState& state) {
        if (state.status == TelaJobStatus::InProgress)
            cancel = true;
    };
    const TelaError cancelled = cancelService.render(
        request, [&]() { return cancel.load(); }, cancelCallbacks, &result);
    require(!cancelled.ok && cancelled.code == QStringLiteral("cancelled"),
        QStringLiteral("render cancellation"));
    QVector<TelaJobRecord> cancelHistory;
    require(cancelService.loadHistory(&cancelHistory).ok
            && std::any_of(cancelHistory.cbegin(), cancelHistory.cend(),
                [](const TelaJobRecord& record) {
                    return record.job.id == QStringLiteral("job-2")
                        && record.job.status == TelaJobStatus::Cancelled;
                }),
        QStringLiteral("cancelled history"));
    require(std::any_of(cancelFixture.requests().cbegin(), cancelFixture.requests().cend(),
                [](const HttpRequest& item) {
                    return item.method == QByteArrayLiteral("DELETE")
                        && item.path == QByteArrayLiteral("/v1/videos/job-2");
                }),
        QStringLiteral("cancel endpoint called"));
}

void jobRecovery()
{
    auto temp = fixtureDirectory(QStringLiteral("jobs"));
    const QString path = QDir(temp->path()).filePath(QStringLiteral("tela/jobs.json"));
    TelaJobStore store(path);
    require(store.recoverInterrupted(QStringLiteral("interrupted")).ok,
            QStringLiteral("job recovery before the first Tela installation"));
    require(!QFileInfo::exists(path), QStringLiteral("empty history remains unwritten"));
    TelaJobRecord record;
    record.job.id = QStringLiteral("job-1");
    record.job.status = TelaJobStatus::InProgress;
    record.job.progress = 30;
    record.createdAt = QDateTime::currentMSecsSinceEpoch();
    require(store.upsert(record).ok, QStringLiteral("job upsert"));
    QVector<TelaJobRecord> records;
    require(store.load(&records).ok && records.size() == 1
            && records.first().job.status == TelaJobStatus::InProgress,
        QStringLiteral("job load"));
    require(store.recoverInterrupted(QStringLiteral("interrupted")).ok,
        QStringLiteral("job recover"));
    require(store.load(&records).ok && records.size() == 1
            && records.first().job.status == TelaJobStatus::Failed
            && records.first().job.error == QStringLiteral("interrupted"),
        QStringLiteral("interrupted job marked failed"));
    require(store.remove(QStringLiteral("job-1")).ok, QStringLiteral("job remove"));
    require(store.load(&records).ok && records.isEmpty(), QStringLiteral("job removed"));
}

struct TestCase {
    const char* name;
    std::function<void()> run;
};

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    const QVector<TestCase> tests{
        {"tela request payload maps references, audio and latent upscaler", payloadAndPolicy},
        {"tela model and codec libraries enforce safe category paths", modelAndCodecLibraries},
        {"tela HTTP job lifecycle uses documented endpoints", clientLifecycle},
        {"tela release validation rejects untrusted metadata", updateValidation},
        {"tela update installs verifies activates and rolls back", installAndRollback},
        {"tela archive traversal is rejected and fallback metadata is bounded", unsafeArchiveAndFallback},
        {"tela service renders cancels persists and favorites output", serviceLifecycleAndFavorite},
        {"tela job history recovers interrupted work", jobRecovery},
    };
    int failures = 0;
    for (const TestCase& test : tests) {
        try {
            test.run();
            std::cout << "PASS " << test.name << std::endl;
        } catch (const std::exception& error) {
            ++failures;
            std::cerr << "FAIL " << test.name << ": " << error.what() << std::endl;
        }
    }
    std::cout << (tests.size() - failures) << "/" << tests.size() << " passed" << std::endl;
    return failures == 0 ? 0 : 1;
}
