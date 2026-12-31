#pragma once

#include <QDir>
#include <QFileInfo>
#include <QString>

namespace cj::native {

struct RoutePaths {
    QString appRoot;
    QString installationRoot;
    QString dataRoot;
    QString legacyDataRoot;
    QString settingsPath;
    QString modelsRoot;
    QString materialsRoot;
    QString imageLibraryRoot;
    QString legacyImageLibraryRoot;
    QString extensionsRoot;
    QString legacyExtensionsRoot;
    QString toolsRoot;
    QString downloadsRoot;
    QString tempRoot;
    QString cacheRoot;
    QString logsRoot;
    QString shareStaticRoot;
};

namespace detail {

inline QString cleanAbsolutePath(const QString& path)
{
    if (path.trimmed().isEmpty()) {
        return {};
    }
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

inline QString joinPath(const QString& root, const QString& leaf)
{
    return QDir::cleanPath(QDir(root).filePath(leaf));
}

inline bool isPortableContainerName(const QString& name)
{
    return name.compare(QStringLiteral("app"), Qt::CaseInsensitive) == 0
        || name == QString::fromUtf8("\xE7\xA8\x8B\xE5\xBA\x8F");
}

inline QString chooseExistingLayout(
    const QString& standardPath,
    const QString& legacyPath)
{
    if (QFileInfo::exists(standardPath)) {
        return standardPath;
    }
    if (QFileInfo::exists(legacyPath)) {
        return legacyPath;
    }
    return standardPath;
}

} // namespace detail

// Resolves the portable installation root used by the original WPF host.
// Executables may live directly in the installation root or in app/ or the
// legacy 程序/ container. An explicit data root remains isolated under its own
// parent so test builds never write into an installed copy.
inline RoutePaths resolveLauncherPaths(
    const QString& applicationDirectory,
    const QString& dataRootOverride = {})
{
    RoutePaths paths;
    paths.appRoot = detail::cleanAbsolutePath(
        applicationDirectory.trimmed().isEmpty()
            ? QDir::currentPath()
            : applicationDirectory);

    const QString overrideRoot = detail::cleanAbsolutePath(dataRootOverride);
    if (!overrideRoot.isEmpty()) {
        paths.dataRoot = overrideRoot;
        paths.installationRoot = QFileInfo(overrideRoot).absolutePath();
    } else {
        const QFileInfo appInfo(paths.appRoot);
        paths.installationRoot = detail::isPortableContainerName(appInfo.fileName())
            ? appInfo.absolutePath()
            : paths.appRoot;
    }

    paths.legacyDataRoot = detail::joinPath(
        paths.installationRoot,
        QString::fromUtf8("\xE6\x95\xB0\xE6\x8D\xAE"));
    if (paths.dataRoot.isEmpty()) {
        const QString standardData = detail::joinPath(
            paths.installationRoot, QStringLiteral("data"));
        paths.dataRoot = detail::chooseExistingLayout(standardData, paths.legacyDataRoot);
    }

    paths.settingsPath = detail::joinPath(paths.dataRoot, QStringLiteral("settings.json"));
    paths.modelsRoot = detail::joinPath(paths.installationRoot, QStringLiteral("mods"));
    paths.materialsRoot = detail::joinPath(
        paths.installationRoot, QStringLiteral("materials"));
    paths.legacyImageLibraryRoot = detail::joinPath(
        paths.installationRoot,
        QString::fromUtf8("\xE7\xB4\xA0\xE6\x9D\x90\xE5\xBA\x93"));
    paths.imageLibraryRoot = detail::chooseExistingLayout(
        detail::joinPath(paths.materialsRoot, QStringLiteral("image_library")),
        paths.legacyImageLibraryRoot);

    paths.legacyExtensionsRoot = detail::joinPath(
        paths.installationRoot,
        QString::fromUtf8("\xE6\x89\xA9\xE5\xB1\x95"));
    paths.extensionsRoot = detail::chooseExistingLayout(
        detail::joinPath(paths.installationRoot, QStringLiteral("extensions")),
        paths.legacyExtensionsRoot);

    paths.toolsRoot = detail::joinPath(
        paths.installationRoot, QStringLiteral("tools"));
    paths.downloadsRoot = detail::joinPath(
        paths.toolsRoot, QStringLiteral("downloads"));
    paths.tempRoot = detail::joinPath(
        paths.toolsRoot, QStringLiteral("temp"));
    paths.cacheRoot = detail::joinPath(
        paths.toolsRoot, QStringLiteral("cache"));
    paths.logsRoot = detail::joinPath(
        paths.dataRoot, QStringLiteral("logs"));
    paths.shareStaticRoot = detail::joinPath(
        paths.appRoot, QStringLiteral("share"));
    return paths;
}

} // namespace cj::native
