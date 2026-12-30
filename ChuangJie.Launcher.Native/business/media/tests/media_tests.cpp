#include "cj/business/media/media_library.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include <atomic>
#include <chrono>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using namespace cj::media;

namespace {

void require(bool condition, const QString& message)
{
    if (!condition)
        throw std::runtime_error(message.toStdString());
}

QByteArray pngBytes(int size = 64)
{
    QByteArray bytes(std::max(12, size), '\0');
    bytes.replace(0, 8, QByteArray::fromHex("89504E470D0A1A0A"));
    return bytes;
}

QString dataUrl(const QByteArray& bytes, const QByteArray& mime = "image/png")
{
    return QStringLiteral("data:%1;base64,%2").arg(QString::fromLatin1(mime), QString::fromLatin1(bytes.toBase64()));
}

void writeFile(const QString& path, const QByteArray& bytes)
{
    require(QDir().mkpath(QFileInfo(path).absolutePath()), QStringLiteral("mkdir failed: ") + path);
    QFile file(path);
    require(file.open(QIODevice::WriteOnly | QIODevice::Truncate), QStringLiteral("open failed: ") + path);
    require(file.write(bytes) == bytes.size(), QStringLiteral("write failed: ") + path);
}

void run(const QString& name, const std::function<void(const QString&)>& body)
{
    QTemporaryDir temporary;
    require(temporary.isValid(), QStringLiteral("temporary directory failed"));
    try {
        body(temporary.path());
        std::cout << "[PASS] " << name.toStdString() << '\n';
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << name.toStdString() << ": " << error.what() << '\n';
        throw;
    }
}

void testSaveMoveSearchAndDelete(const QString& root)
{
    MediaLibrary library(root);
    MediaLibraryState state;
    require(library.load(&state).ok, QStringLiteral("initial load"));
    QJsonObject result;
    auto r0 = library.request(QStringLiteral("category.save"),
        QJsonObject{{QStringLiteral("id"), QStringLiteral("cat")},
            {QStringLiteral("name"), QStringLiteral("scene")},
            {QStringLiteral("parent"), QString()}}, 0, &result);
    require(r0.ok, QStringLiteral("category save"));
    require(library.request(QStringLiteral("category.save"),
        QJsonObject{{QStringLiteral("id"), QStringLiteral("child")},
            {QStringLiteral("name"), QStringLiteral("hill")},
            {QStringLiteral("parent"), QStringLiteral("cat")}}, 1, &result).ok, QStringLiteral("child category"));
    require(library.request(QStringLiteral("material.save"),
        QJsonObject{{QStringLiteral("id"), QStringLiteral("one")},
            {QStringLiteral("name"), QStringLiteral("scene")},
            {QStringLiteral("categoryId"), QStringLiteral("child")},
            {QStringLiteral("note"), QStringLiteral("scene")},
            {QStringLiteral("cover"), dataUrl(pngBytes(700))}}, 2, &result).ok, QStringLiteral("material save"));
    const QString oldDirectory = QDir(root).filePath(QStringLiteral("materials/image_library/scene/hill/scene"));
    require(QFileInfo::exists(QDir(oldDirectory).filePath(QStringLiteral("scene.png"))), QStringLiteral("image stored"));
    require(QFileInfo::exists(QDir(oldDirectory).filePath(QStringLiteral("名称.txt"))), QStringLiteral("name doc stored"));
    require(QFileInfo::exists(QDir(oldDirectory).filePath(QStringLiteral("提示词.txt"))), QStringLiteral("note doc stored"));
    writeFile(QDir(oldDirectory).filePath(QStringLiteral("名称.txt")), QByteArrayLiteral("scene note"));

    QJsonObject search;
    require(library.search(MediaSearchQuery{QStringLiteral("scene"), {}, false, 0, 20}, &search).ok, QStringLiteral("search"));
    require(search.value(QStringLiteral("total")).toInt() == 1, QStringLiteral("search hit"));
    require(library.setFavorite(QStringLiteral("one"), true, &result).ok, QStringLiteral("favorite"));
    require(result.value(QStringLiteral("materials")).toArray().first().toObject().value(QStringLiteral("favorite")).toBool(), QStringLiteral("favorite state"));

    require(library.request(QStringLiteral("material.save"),
        QJsonObject{{QStringLiteral("id"), QStringLiteral("one")},
            {QStringLiteral("name"), QStringLiteral("scene")},
            {QStringLiteral("categoryId"), QStringLiteral("cat")},
            {QStringLiteral("note"), QStringLiteral("scene")}}, 4, &result).ok, QStringLiteral("rename/move"));
    const QString newDirectory = QDir(root).filePath(QStringLiteral("materials/image_library/scene/scene"));
    require(QFileInfo::exists(QDir(newDirectory).filePath(QStringLiteral("scene.png"))), QStringLiteral("renamed image"));
    require(QFileInfo::exists(QDir(newDirectory).filePath(QStringLiteral("名称.txt"))), QStringLiteral("extra file preserved"));
    require(!QFileInfo::exists(oldDirectory), QStringLiteral("old directory removed"));

    QByteArray preview;
    QString mime;
    require(library.preview(QStringLiteral("one"), &preview, &mime).ok, QStringLiteral("preview"));
    require(mime == QStringLiteral("image/png"), QStringLiteral("preview mime"));
    require(preview.size() == 700, QStringLiteral("preview bytes"));

    require(library.request(QStringLiteral("category.delete"),
        QJsonObject{{QStringLiteral("id"), QStringLiteral("cat")}}, 5, &result).ok, QStringLiteral("category delete"));
    require(!QFileInfo::exists(QDir(root).filePath(QStringLiteral("materials/image_library/scene"))), QStringLiteral("tree deleted"));
    require(result.value(QStringLiteral("materials")).toArray().isEmpty(), QStringLiteral("materials removed"));
}

void testConflictAndLegacyImport(const QString& root)
{
    MediaLibrary library(root);
    QJsonObject result;
    require(library.request(QStringLiteral("material.save"),
        QJsonObject{{QStringLiteral("id"), QStringLiteral("one")},
            {QStringLiteral("name"), QStringLiteral("scene")},
            {QStringLiteral("categoryId"), QString()},
            {QStringLiteral("note"), QStringLiteral("hill")},
            {QStringLiteral("cover"), dataUrl(pngBytes())}}, 0, &result).ok, QStringLiteral("save original"));
    writeFile(QDir(root).filePath(QStringLiteral("materials/image_library/occupied/cover.png")), QByteArrayLiteral("existing"));
    const auto conflict = library.request(QStringLiteral("material.save"),
        QJsonObject{{QStringLiteral("id"), QStringLiteral("two")},
            {QStringLiteral("name"), QStringLiteral("occupied")},
            {QStringLiteral("categoryId"), QString()},
            {QStringLiteral("note"), QStringLiteral("hill")},
            {QStringLiteral("cover"), dataUrl(pngBytes())}}, 1, &result);
    require(!conflict.ok && conflict.code == QStringLiteral("conflict"), QStringLiteral("conflict reported"));
    require(QFileInfo::exists(QDir(root).filePath(QStringLiteral("materials/image_library/scene/scene.png"))), QStringLiteral("original preserved"));
    require(QFileInfo::exists(QDir(root).filePath(QStringLiteral("materials/image_library/occupied/cover.png"))), QStringLiteral("occupier preserved"));

    const auto stale = library.request(QStringLiteral("material.save"),
        QJsonObject{{QStringLiteral("id"), QStringLiteral("one")},
            {QStringLiteral("name"), QStringLiteral("scene")},
            {QStringLiteral("categoryId"), QString()}}, 0, &result);
    require(!stale.ok && stale.code == QStringLiteral("conflict"), QStringLiteral("stale revision conflict"));

    for (const QString& bad : {QStringLiteral("../scene"), QStringLiteral("CON"), QStringLiteral("?:scene"), QStringLiteral("scene."), QStringLiteral(" scene")}) {
        const auto invalid = library.request(QStringLiteral("material.save"),
            QJsonObject{{QStringLiteral("id"), QStringLiteral("bad")},
                {QStringLiteral("name"), bad},
                {QStringLiteral("categoryId"), QString()},
                {QStringLiteral("cover"), dataUrl(pngBytes())}}, std::nullopt, &result);
        require(!invalid.ok && invalid.code == QStringLiteral("invalid_content"), QStringLiteral("invalid name rejected: ") + bad);
    }

    const QJsonObject legacy{
        {QStringLiteral("version"), 1},
        {QStringLiteral("categories"), QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("legacy-cat")},
            {QStringLiteral("name"), QStringLiteral("legacy scene")}, {QStringLiteral("parent"), QString()}}}},
        {QStringLiteral("materials"), QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("legacy-one")},
            {QStringLiteral("name"), QStringLiteral("legacy scene")}, {QStringLiteral("categoryId"), QStringLiteral("legacy-cat")},
            {QStringLiteral("note"), QStringLiteral("scene")}, {QStringLiteral("cover"), dataUrl(pngBytes())}}}},
    };
    require(library.request(QStringLiteral("import"), legacy, std::nullopt, &result).ok, QStringLiteral("legacy import"));
    require(result.value(QStringLiteral("legacyImported")).toBool(), QStringLiteral("legacy flag"));
    require(library.request(QStringLiteral("material.delete"),
        QJsonObject{{QStringLiteral("id"), QStringLiteral("legacy-one")}}, std::nullopt, &result).ok, QStringLiteral("delete imported"));
    MediaLibrary reloaded(root);
    QJsonObject reimported;
    require(reloaded.request(QStringLiteral("import"), legacy, std::nullopt, &reimported).ok, QStringLiteral("reimport"));
    require(reimported.value(QStringLiteral("materials")).toArray().size() == 1, QStringLiteral("deleted legacy not resurrected"));
}

void testRecoveryAndLocalImport(const QString& root)
{
    MediaLibrary library(root);
    QJsonObject result;
    require(library.request(QStringLiteral("material.save"),
        QJsonObject{{QStringLiteral("id"), QStringLiteral("one")},
            {QStringLiteral("name"), QStringLiteral("scene")},
            {QStringLiteral("categoryId"), QString()},
            {QStringLiteral("note"), QStringLiteral("hill")},
            {QStringLiteral("cover"), dataUrl(pngBytes())}}, 0, &result).ok, QStringLiteral("save"));
    const QString transactions = QDir(root).filePath(QStringLiteral("materials/image_library/.transactions/interrupted"));
    require(QDir().mkpath(transactions), QStringLiteral("transaction dir"));
    require(QDir().rename(QDir(root).filePath(QStringLiteral("materials/image_library/scene")),
        QDir(transactions).filePath(QStringLiteral("original"))), QStringLiteral("simulate interrupted move"));
    writeFile(QDir(transactions).filePath(QStringLiteral("journal.json")),
        QJsonDocument(QJsonObject{{QStringLiteral("revision"), 2},
            {QStringLiteral("moves"), QJsonArray{QJsonObject{{QStringLiteral("source"), QStringLiteral("scene")},
                {QStringLiteral("destination"), QStringLiteral(".transactions/interrupted/original")}}}}}).toJson(QJsonDocument::Compact));
    MediaLibraryState state;
    require(library.load(&state).ok, QStringLiteral("recovery load"));
    require(QFileInfo::exists(QDir(root).filePath(QStringLiteral("materials/image_library/scene/scene.png"))), QStringLiteral("recovered original"));
    require(!QFileInfo::exists(transactions), QStringLiteral("transaction cleaned"));

    const QString source = QDir(root).filePath(QStringLiteral("local.png"));
    writeFile(source, pngBytes(256));
    QJsonObject imported;
    require(library.importFromLocalFiles({source}, QString(), &imported).ok, QStringLiteral("local import"));
    require(imported.value(QStringLiteral("imported")).toArray().size() == 1, QStringLiteral("local import count"));
    const QString exportedDirectory = QDir(root).filePath(QStringLiteral("exported"));
    QString exported;
    const QString importedId = imported.value(QStringLiteral("imported")).toArray().first().toObject().value(QStringLiteral("id")).toString();
    require(library.exportLocal(importedId, exportedDirectory, &exported).ok, QStringLiteral("export local"));
    require(QFileInfo::exists(exported), QStringLiteral("export exists"));
}

void testOutputMedia(const QString& root)
{
    OutputMedia output(root);
    const QString image = QDir(root).filePath(QStringLiteral("materials/output_images/2026/first.png"));
    const QString second = QDir(root).filePath(QStringLiteral("materials/output_images/second.jpg"));
    const QString legacy = QDir(root).filePath(QStringLiteral("materials/output_images/output_media/legacy.png"));
    const QString video = QDir(root).filePath(QStringLiteral("materials/output_media/tela_video.mp4"));
    writeFile(image, pngBytes(32));
    writeFile(second, QByteArray("\x04\x05", 2));
    writeFile(legacy, QByteArray("\x06", 1));
    writeFile(video, QByteArray("abcd", 4));
    QVector<OutputMediaItem> items;
    QJsonObject result;
    require(output.list(&items, &result).ok, QStringLiteral("output list"));
    require(items.size() == 4, QStringLiteral("output count"));
    const auto generated = std::find_if(items.cbegin(), items.cend(), [](const OutputMediaItem& item) {
        return item.relativePath == QStringLiteral("output_media/tela_video.mp4");
    });
    require(generated != items.cend() && generated->kind == QStringLiteral("video"), QStringLiteral("video item"));
    require(generated->mimeType == QStringLiteral("video/mp4"), QStringLiteral("video mime"));

    QString full;
    require(output.resolvePath(QStringLiteral("2026/first.png"), &full).ok, QStringLiteral("resolve output image"));
    require(!output.resolvePath(QStringLiteral("../escape.png"), &full).ok, QStringLiteral("reject traversal"));
    QByteArray range;
    qint64 total = 0;
    const auto rangeResult = output.readRange(QStringLiteral("output_media/tela_video.mp4"), 1, 2, &range, &total);
    require(rangeResult.ok, QStringLiteral("read range: ") + rangeResult.code + QStringLiteral("/") + rangeResult.message + QStringLiteral(" total=") + QString::number(total) + QStringLiteral(" range=") + QString::fromLatin1(range.toHex()));
    require(total == 4 && range == QByteArray("bc", 2), QStringLiteral("range bytes"));
    require(output.setFavorite(QStringLiteral("2026/first.png"), true, &result).ok, QStringLiteral("output favorite"));
    require(output.list(&items, &result).ok, QStringLiteral("relist"));
    const auto first = std::find_if(items.cbegin(), items.cend(), [](const OutputMediaItem& item) {
        return item.relativePath == QStringLiteral("2026/first.png");
    });
    require(first != items.cend() && first->favorite, QStringLiteral("favorite persisted"));

    MediaLibrary library(root);
    const auto favResult = output.favoriteToLibrary(QStringLiteral("2026/first.png"), library, &result);
    require(favResult.ok, QStringLiteral("favorite to library: ") + favResult.code + QStringLiteral("/") + favResult.message);
    const QString id = result.value(QStringLiteral("id")).toString();
    MediaLibraryState state;
    require(library.load(&state).ok, QStringLiteral("load after favorite"));
    require(std::any_of(state.materials.cbegin(), state.materials.cend(), [&](const MediaItem& item) { return item.id == id; }),
        QStringLiteral("favorite material exists"));
    require(output.favoriteToLibrary(QStringLiteral("2026/first.png"), library, &result).ok, QStringLiteral("repeat favorite"));
    require(library.load(&state).ok && state.materials.size() == 1, QStringLiteral("favorite idempotent"));
}

void testConcurrentWrites(const QString& root)
{
    MediaLibrary library(root);
    QJsonObject result;
    require(library.request(QStringLiteral("material.save"),
        QJsonObject{{QStringLiteral("id"), QStringLiteral("base")},
            {QStringLiteral("name"), QStringLiteral("scene")},
            {QStringLiteral("categoryId"), QString()},
            {QStringLiteral("note"), QStringLiteral("v0")},
            {QStringLiteral("cover"), dataUrl(pngBytes())}}, 0, &result).ok, QStringLiteral("seed"));

    std::atomic<int> successes{0};
    std::vector<std::thread> workers;
    for (int index = 0; index < 6; ++index) {
        workers.emplace_back([&, index]() {
            MediaLibrary local(root);
            QJsonObject localResult;
            const auto outcome = local.request(QStringLiteral("material.save"),
                QJsonObject{{QStringLiteral("id"), QStringLiteral("base")},
                    {QStringLiteral("name"), QStringLiteral("scene")},
                    {QStringLiteral("categoryId"), QString()},
                    {QStringLiteral("note"), QStringLiteral("v%1").arg(index)},
                    {QStringLiteral("cover"), dataUrl(pngBytes())}}, 1, &localResult);
            if (outcome.ok)
                ++successes;
        });
    }
    for (auto& worker : workers)
        worker.join();
    require(successes.load() == 1, QStringLiteral("exactly one revision 1 writer succeeds"));
    MediaLibraryState state;
    require(library.load(&state).ok, QStringLiteral("reload after concurrency"));
    require(state.revision == 2, QStringLiteral("one commit advanced revision"));
}

#ifdef Q_OS_WIN
void testLegacyLibraryLock(const QString& root)
{
    MediaLibrary library(root);
    const QString lockPath = QDir(library.rootPath()).filePath(QStringLiteral(".library.lock"));
    writeFile(lockPath, {});
    const QString nativePath = QDir::toNativeSeparators(lockPath);
    const HANDLE legacy = CreateFileW(reinterpret_cast<LPCWSTR>(nativePath.utf16()),
        GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    require(legacy != INVALID_HANDLE_VALUE, QStringLiteral("legacy exclusive open failed"));

    std::atomic_bool finished = false;
    MediaError result;
    std::jthread reader([&] {
        MediaLibraryState state;
        result = library.load(&state);
        finished = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    const bool blocked = !finished.load();
    CloseHandle(legacy);
    reader.join();
    require(blocked && result.ok, QStringLiteral("reader did not honor the legacy lock"));
    require(QFileInfo::exists(lockPath) && QFileInfo(lockPath).size() == 0,
        QStringLiteral("legacy lock file was changed"));
}
#endif

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    try {
        run(QStringLiteral("save move search favorite preview delete"), testSaveMoveSearchAndDelete);
        run(QStringLiteral("conflicts legacy import and revision"), testConflictAndLegacyImport);
        run(QStringLiteral("transaction recovery and local import"), testRecoveryAndLocalImport);
        run(QStringLiteral("output media list range favorite"), testOutputMedia);
        run(QStringLiteral("concurrent writes preserve single revision"), testConcurrentWrites);
#ifdef Q_OS_WIN
        run(QStringLiteral("legacy exclusive file locking"), testLegacyLibraryLock);
#endif
    } catch (...) {
        return 1;
    }
    return 0;
}
