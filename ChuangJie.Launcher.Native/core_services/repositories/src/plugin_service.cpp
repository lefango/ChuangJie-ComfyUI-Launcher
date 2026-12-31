#include "plugin_service.hpp"

#include "filesystem_support.hpp"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSaveFile>
#include <QSet>
#include <QUrl>

#include <algorithm>

namespace cj::repositories::detail {
namespace {

const QString kRequiredPluginName = QStringLiteral("ComfyUI-ChuangJie");
const QString kRequiredPluginRepository =
    QStringLiteral("https://github.com/lefango/ComfyUI-ChuangJie.git");
const QString kDisabledSuffix = QStringLiteral(".disabled");

QJsonValue property(const QJsonObject& object, const QString& name)
{
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (it.key().compare(name, Qt::CaseInsensitive) == 0) {
            return it.value();
        }
    }
    return QJsonValue(QJsonValue::Undefined);
}

QString optionalText(const QJsonObject& object, const QString& name, const QString& fallback = {})
{
    const QJsonValue value = property(object, name);
    if (value.isUndefined() || value.isNull()) {
        return fallback;
    }
    if (!value.isString()) {
        throw RepositoryError(QStringLiteral("invalid_arguments"),
            QStringLiteral("参数 %1 必须为字符串").arg(name));
    }
    return value.toString();
}

bool optionalBoolean(const QJsonObject& object, const QString& name, bool fallback)
{
    const QJsonValue value = property(object, name);
    if (value.isUndefined() || value.isNull()) {
        return fallback;
    }
    if (!value.isBool()) {
        throw RepositoryError(QStringLiteral("invalid_arguments"),
            QStringLiteral("参数 %1 必须为布尔值").arg(name));
    }
    return value.toBool();
}

bool isRequiredName(const QString& name)
{
    return name.compare(kRequiredPluginName, Qt::CaseInsensitive) == 0
        || name.compare(kRequiredPluginName + kDisabledSuffix, Qt::CaseInsensitive) == 0;
}

bool hasInvalidNameCharacter(const QString& name)
{
    static const QString invalid = QStringLiteral("<>:\"/\\|?*");
    if (name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' '))) {
        return true;
    }
    return std::any_of(name.cbegin(), name.cend(), [](QChar character) {
        const QChar::Category category = character.category();
        return invalid.contains(character)
            || category == QChar::Other_Control || category == QChar::Other_Format;
    });
}

QString customNodesBase(const QString& comfyPath)
{
    return QDir::cleanPath(QDir(comfyPath).filePath(QStringLiteral("custom_nodes")));
}

QString childPath(const QString& comfyPath, const QString& name)
{
    if (name.trimmed().isEmpty() || name == QStringLiteral(".") || name == QStringLiteral("..")
        || hasInvalidNameCharacter(name)) {
        throw RepositoryError(QStringLiteral("invalid_arguments"),
            QStringLiteral("插件名称必须为 custom_nodes 的直接子目录名"));
    }
    const QString base = customNodesBase(comfyPath);
    if (pathExistsNoFollow(base) && isReparsePoint(base)) {
        throw RepositoryError(QStringLiteral("reparse_point"),
            QStringLiteral("不操作指向外部的插件目录链接"));
    }
    const QString target = QDir::cleanPath(QDir(base).filePath(name));
    if (QFileInfo(target).absolutePath().compare(base, Qt::CaseInsensitive) != 0) {
        throw RepositoryError(QStringLiteral("invalid_arguments"),
            QStringLiteral("插件名称必须为 custom_nodes 的直接子目录名"));
    }
    if (pathExistsNoFollow(target) && isReparsePoint(target)) {
        throw RepositoryError(QStringLiteral("reparse_point"),
            QStringLiteral("不操作指向外部的插件目录链接"));
    }
    return target;
}

bool isPluginDirectory(const QString& path)
{
    return pathExistsNoFollow(path) && QFileInfo(path).isDir();
}

bool isGitPlugin(const QString& path)
{
    const QString dotGit = QDir(path).filePath(QStringLiteral(".git"));
    return pathExistsNoFollow(dotGit);
}

void requireGitPlugin(const QString& path)
{
    if (!pathExistsNoFollow(path)) {
        throw RepositoryError(QStringLiteral("not_found"), QStringLiteral("插件目录不存在"));
    }
    if (!isGitPlugin(path)) {
        throw RepositoryError(QStringLiteral("not_git"),
            QStringLiteral("该插件不是 Git 仓库，无法切换版本或更新。"));
    }
}

QString displayNameFor(const QString& name)
{
    return name.endsWith(kDisabledSuffix, Qt::CaseInsensitive)
        ? name.left(name.size() - kDisabledSuffix.size())
        : name;
}

QString parseAndFormatGitDate(const QString& text)
{
    const QString trimmed = text.trimmed();
    QDateTime parsed = QDateTime::fromString(trimmed, Qt::ISODateWithMs);
    if (!parsed.isValid()) {
        parsed = QDateTime::fromString(trimmed, Qt::ISODate);
    }
    if (!parsed.isValid()) {
        return {};
    }
    return parsed.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm"));
}

struct PluginInfo {
    QString name;
    QString path;
    bool enabled = true;
    bool isGit = false;
    QString remote;
    QString updatedAt;
};

QJsonObject pluginToJson(const PluginInfo& plugin)
{
    const QString displayName = displayNameFor(plugin.name);
    return QJsonObject{
        {QStringLiteral("name"), plugin.name},
        {QStringLiteral("path"), plugin.path},
        {QStringLiteral("enabled"), plugin.enabled},
        {QStringLiteral("isGit"), plugin.isGit},
        {QStringLiteral("remote"), plugin.remote},
        {QStringLiteral("displayName"), displayName},
        {QStringLiteral("displayRemote"),
         !plugin.isGit ? QStringLiteral("非 Git 安装")
                       : (plugin.remote.trimmed().isEmpty() ? QStringLiteral("未配置") : plugin.remote)},
        {QStringLiteral("updatedAt"), plugin.updatedAt},
    };
}

QJsonArray pluginsToJson(const QVector<PluginInfo>& plugins)
{
    QJsonArray array;
    for (const PluginInfo& plugin : plugins) {
        array.append(pluginToJson(plugin));
    }
    return array;
}

QVector<PluginInfo> pluginsFromJsonArray(const QJsonArray& array)
{
    QVector<PluginInfo> plugins;
    plugins.reserve(array.size());
    for (const QJsonValue& value : array) {
        if (!value.isObject()) {
            throw RepositoryError(QStringLiteral("invalid_cache"), QStringLiteral("插件列表格式无效"));
        }
        const QJsonObject object = value.toObject();
        const QJsonValue name = property(object, QStringLiteral("name"));
        const QJsonValue path = property(object, QStringLiteral("path"));
        if (!name.isString() || !path.isString()) {
            throw RepositoryError(QStringLiteral("invalid_cache"), QStringLiteral("插件列表格式无效"));
        }
        PluginInfo plugin{name.toString(), path.toString()};
        const QJsonValue enabled = property(object, QStringLiteral("enabled"));
        const QJsonValue isGit = property(object, QStringLiteral("isGit"));
        const QJsonValue remote = property(object, QStringLiteral("remote"));
        const QJsonValue updated = property(object, QStringLiteral("updatedAt"));
        if ((!enabled.isUndefined() && !enabled.isBool())
            || (!isGit.isUndefined() && !isGit.isBool())
            || (!remote.isUndefined() && !remote.isString())
            || (!updated.isUndefined() && !updated.isString())) {
            throw RepositoryError(QStringLiteral("invalid_cache"), QStringLiteral("插件列表格式无效"));
        }
        plugin.enabled = enabled.toBool(true);
        plugin.isGit = isGit.toBool(false);
        plugin.remote = remote.toString();
        plugin.updatedAt = updated.toString(plugin.isGit ? QStringLiteral("未知") : QStringLiteral("—"));
        plugins.append(plugin);
    }
    return plugins;
}

QString normalizedFullPath(const QString& path)
{
    if (path.isEmpty() || containsControl(path)) {
        throw RepositoryError(QStringLiteral("invalid_path"), QStringLiteral("路径无效"));
    }
    const QFileInfo info(path);
    if (!info.isAbsolute()) {
        throw RepositoryError(QStringLiteral("invalid_path"), QStringLiteral("路径必须为绝对路径"));
    }
    return QDir::cleanPath(info.absoluteFilePath());
}

QString pluginCachePath(const QString& cacheDirectory, const QString& profileId)
{
    const QString directory = normalizedFullPath(cacheDirectory);
    const QByteArray digest = QCryptographicHash::hash(profileId.toUtf8(), QCryptographicHash::Sha256);
    return QDir(directory).filePath(QString::fromLatin1(digest.toHex().toUpper()) + QStringLiteral(".json"));
}

QVector<PluginInfo> loadPluginCache(const QString& cacheDirectory, const GitProfile& profile)
{
    try {
        const QString path = pluginCachePath(cacheDirectory, profile.id);
        if (!QFileInfo::exists(path)) {
            return {};
        }
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            return {};
        }
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            return {};
        }
        const QJsonObject root = document.object();
        const int schema = static_cast<int>(property(root, QStringLiteral("schemaVersion")).toInteger(-1));
        if (schema != 1 && schema != 2) {
            return {};
        }
        if (property(root, QStringLiteral("profileId")).toString() != profile.id) {
            return {};
        }
        const QString cachedComfy =
            normalizedFullPath(property(root, QStringLiteral("comfyPath")).toString());
        if (cachedComfy.compare(normalizedFullPath(profile.comfyPath), Qt::CaseInsensitive) != 0) {
            return {};
        }
        const QJsonValue pluginsValue = property(root, QStringLiteral("plugins"));
        if (!pluginsValue.isArray()) {
            return {};
        }
        QVector<PluginInfo> plugins = pluginsFromJsonArray(pluginsValue.toArray());
        if (schema == 1) {
            for (PluginInfo& plugin : plugins) {
                plugin.updatedAt = plugin.isGit ? QStringLiteral("未知") : QStringLiteral("—");
            }
        }
        return plugins;
    } catch (const RepositoryError&) {
        return {};
    }
}

void savePluginCache(const QString& cacheDirectory, const GitProfile& profile,
    const QVector<PluginInfo>& plugins)
{
    const QString path = pluginCachePath(cacheDirectory, profile.id);
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        throw RepositoryError(QStringLiteral("io_error"), QStringLiteral("无法创建插件缓存目录"));
    }
    QJsonArray array;
    for (const PluginInfo& plugin : plugins) {
        array.append(QJsonObject{
            {QStringLiteral("Name"), plugin.name},
            {QStringLiteral("Path"), plugin.path},
            {QStringLiteral("Enabled"), plugin.enabled},
            {QStringLiteral("IsGit"), plugin.isGit},
            {QStringLiteral("Remote"), plugin.remote},
            {QStringLiteral("UpdatedAt"), plugin.updatedAt},
        });
    }
    const QJsonObject snapshot{
        {QStringLiteral("SchemaVersion"), 2},
        {QStringLiteral("ProfileId"), profile.id},
        {QStringLiteral("ComfyPath"), normalizedFullPath(profile.comfyPath)},
        {QStringLiteral("Plugins"), array},
    };
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)
        || file.write(QJsonDocument(snapshot).toJson(QJsonDocument::Compact)) < 0
        || !file.commit()) {
        file.cancelWriting();
        throw RepositoryError(QStringLiteral("io_error"), QStringLiteral("无法写入插件缓存"));
    }
}

QString normalizeRepositoryIdentity(QString value)
{
    value = value.trimmed();
    while (value.endsWith(QLatin1Char('/'))) {
        value.chop(1);
    }
    if (value.startsWith(QStringLiteral("git@github.com:"), Qt::CaseInsensitive)) {
        value = QStringLiteral("https://github.com/") + value.mid(15);
    }
    if (value.endsWith(QStringLiteral(".git"), Qt::CaseInsensitive)) {
        value.chop(4);
    }
    while (value.endsWith(QLatin1Char('/'))) {
        value.chop(1);
    }
    return value;
}

bool sameRepository(const QString& actual, const QString& expected)
{
    return normalizeRepositoryIdentity(actual)
        .compare(normalizeRepositoryIdentity(expected), Qt::CaseInsensitive) == 0;
}

QString repositoryName(const QString& repository)
{
    const QUrl url(repository, QUrl::StrictMode);
    QString path;
    if (url.isValid() && !url.isRelative() && url.scheme() != QStringLiteral("file")
        && (url.scheme() == QStringLiteral("https") || url.scheme() == QStringLiteral("ssh"))) {
        path = url.path();
    } else {
        path = repository;
    }
    while (path.endsWith(QLatin1Char('/')) || path.endsWith(QLatin1Char('\\'))) {
        path.chop(1);
    }
    const int separator = std::max(path.lastIndexOf(QLatin1Char('/')), path.lastIndexOf(QLatin1Char('\\')));
    QString name = separator < 0 ? path : path.mid(separator + 1);
    if (name.endsWith(QStringLiteral(".git"), Qt::CaseInsensitive)) {
        name.chop(4);
    }
    if (name.isEmpty() || hasInvalidNameCharacter(name)) {
        throw RepositoryError(QStringLiteral("invalid_arguments"), QStringLiteral("无法从仓库地址确定插件名称"));
    }
    return name;
}

bool refExists(GitService& git, const GitContext& context, const QString& reference)
{
    if (reference.isEmpty() || reference.startsWith(QLatin1Char('-')) || containsControl(reference)) {
        return false;
    }
    return git.run(context,
               {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                reference + QStringLiteral("^{commit}")},
               true)
        .succeeded();
}

QString resolveUpdateRef(GitService& git, const GitContext& context, bool required)
{
    const ProcessResult branchResult =
        git.run(context, {QStringLiteral("rev-parse"), QStringLiteral("--abbrev-ref"), QStringLiteral("HEAD")}, true);
    const QString branch = branchResult.succeeded() ? branchResult.standardOutput.trimmed() : QString();
    if (!required && !branch.trimmed().isEmpty() && branch != QStringLiteral("HEAD")) {
        const QString sameBranch = QStringLiteral("refs/remotes/origin/") + branch;
        if (refExists(git, context, sameBranch)) {
            return sameBranch;
        }
        const ProcessResult upstream = git.run(context,
            {QStringLiteral("rev-parse"), QStringLiteral("--abbrev-ref"),
             QStringLiteral("--symbolic-full-name"), QStringLiteral("@{upstream}")},
            true);
        const QString upstreamRef = upstream.succeeded() ? upstream.standardOutput.trimmed() : QString();
        if (upstreamRef.startsWith(QStringLiteral("origin/"))
            && refExists(git, context, QStringLiteral("refs/remotes/") + upstreamRef)) {
            return QStringLiteral("refs/remotes/") + upstreamRef;
        }
        return {};
    }

    const ProcessResult defaultBranch = git.run(context,
        {QStringLiteral("symbolic-ref"), QStringLiteral("--quiet"), QStringLiteral("refs/remotes/origin/HEAD")},
        true);
    const QString defaultRef = defaultBranch.succeeded() ? defaultBranch.standardOutput.trimmed() : QString();
    if (defaultRef.startsWith(QStringLiteral("refs/remotes/origin/"))
        && refExists(git, context, defaultRef)) {
        return defaultRef;
    }
    for (const QString& candidate : {QStringLiteral("refs/remotes/origin/main"),
                                     QStringLiteral("refs/remotes/origin/master")}) {
        if (refExists(git, context, candidate)) {
            return candidate;
        }
    }
    if (required) {
        return {};
    }
    const ProcessResult refs = git.run(context,
        {QStringLiteral("for-each-ref"), QStringLiteral("--format=%(refname)"),
         QStringLiteral("refs/remotes/origin")},
        true);
    if (!refs.succeeded()) {
        return {};
    }
    for (QString line : refs.standardOutput.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        line = line.trimmed();
        if (line.startsWith(QStringLiteral("refs/remotes/origin/"))
            && !line.endsWith(QStringLiteral("/HEAD"))) {
            return line;
        }
    }
    return {};
}

QVector<PluginInfo> listPlugins(const GitProfile& profile, const GitContext& baseContext,
    const RepositoryHooks& hooks)
{
    const QFileInfo comfy(profile.comfyPath);
    if (!comfy.exists() || !comfy.isDir()) {
        throw RepositoryError(QStringLiteral("io_error"), QStringLiteral("ComfyUI 环境路径不是目录"));
    }
    const QString base = customNodesBase(profile.comfyPath);
    QFileInfo baseInfo(base);
    if (!pathExistsNoFollow(base)) {
        return {};
    }
    if (!baseInfo.isDir()) {
        throw RepositoryError(QStringLiteral("io_error"), QStringLiteral("插件路径不是目录"));
    }

    QStringList names;
    const QDir directory(base);
    const QFileInfoList entries = directory.entryInfoList(
        QDir::Dirs | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    for (const QFileInfo& entry : entries) {
        const QString name = entry.fileName();
        if (!name.startsWith(QLatin1Char('.')) && !name.startsWith(QStringLiteral("__"))) {
            names.append(name);
        }
    }
    std::sort(names.begin(), names.end(), [](const QString& left, const QString& right) {
        const int comparison = left.compare(right, Qt::CaseInsensitive);
        return comparison != 0 ? comparison < 0 : left < right;
    });

    GitService git(hooks);
    QVector<PluginInfo> plugins;
    plugins.reserve(names.size());
    for (const QString& name : names) {
        if (hooks.isCancelled && hooks.isCancelled()) {
            throw RepositoryError(QStringLiteral("cancelled"), QStringLiteral("操作已取消"));
        }
        const QString path = directory.filePath(name);
        PluginInfo plugin;
        plugin.name = name;
        plugin.path = path;
        plugin.enabled = !name.endsWith(kDisabledSuffix, Qt::CaseInsensitive);
        plugin.isGit = isGitPlugin(path);
        plugin.updatedAt = plugin.isGit ? QStringLiteral("未知") : QStringLiteral("—");
        if (plugin.isGit) {
            GitContext context = baseContext;
            context.repositoryPath = path;
            const ProcessResult remoteResult = git.run(context,
                {QStringLiteral("config"), QStringLiteral("--get"), QStringLiteral("remote.origin.url")}, true);
            plugin.remote = remoteResult.succeeded() ? remoteResult.standardOutput.trimmed() : QString();
            const QString updateRef = resolveUpdateRef(git, context, isRequiredName(name));
            if (!updateRef.isEmpty()) {
                const ProcessResult dateResult = git.run(context,
                    {QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--format=%cI"), updateRef}, true);
                if (dateResult.succeeded()) {
                    const QString formatted = parseAndFormatGitDate(dateResult.standardOutput);
                    if (!formatted.isEmpty()) {
                        plugin.updatedAt = formatted;
                    }
                }
            }
        }
        plugins.append(plugin);
    }
    return plugins;
}

bool tryFetchPlugin(const GitProfile& profile, const GitContext& baseContext,
    const RepositoryHooks& hooks, const QString& name)
{
    const QString path = childPath(profile.comfyPath, name);
    requireGitPlugin(path);
    GitContext context = baseContext;
    context.repositoryPath = path;
    GitService git(hooks);
    try {
        git.fetch(context);
        return true;
    } catch (const RepositoryError& error) {
        if (error.code() == QStringLiteral("cancelled")) {
            throw;
        }
        if (hooks.log) {
            hooks.log(QStringLiteral("插件 %1 远程检查失败，已保留当前版本：%2")
                          .arg(displayNameFor(name), QString::fromUtf8(error.what())));
        }
        return false;
    }
}

QJsonArray referencesToJson(const QVector<GitReference>& references)
{
    QJsonArray array;
    for (const GitReference& reference : references) {
        array.append(QJsonObject{
            {QStringLiteral("name"), reference.name},
            {QStringLiteral("commitHash"), reference.commitHash},
            {QStringLiteral("subject"), reference.subject},
            {QStringLiteral("date"), reference.date},
            {QStringLiteral("kind"), reference.kind},
            {QStringLiteral("isCurrent"), reference.isCurrent},
            {QStringLiteral("isRemote"), reference.isRemote},
        });
    }
    return array;
}

QString installPlugin(const GitProfile& profile, const QJsonObject& request,
    const RepositoryHooks& hooks, const QString& repository)
{
    validateRepository(repository);
    const QString name = repositoryName(repository);
    const QString target = childPath(profile.comfyPath, name);
    if (pathExistsNoFollow(target)
        || pathExistsNoFollow(target + kDisabledSuffix)) {
        throw RepositoryError(QStringLiteral("already_exists"), QStringLiteral("该插件已存在"));
    }
    const QString base = customNodesBase(profile.comfyPath);
    if (pathExistsNoFollow(base) && !QFileInfo(base).isDir()) {
        throw RepositoryError(QStringLiteral("io_error"), QStringLiteral("插件路径不是目录"));
    }
    if (!QDir().mkpath(base)) {
        throw RepositoryError(QStringLiteral("io_error"), QStringLiteral("无法创建插件目录"));
    }
    if (isReparsePoint(base)) {
        throw RepositoryError(QStringLiteral("reparse_point"),
            QStringLiteral("不操作指向外部的插件目录链接"));
    }
    const GitContext context = makeGitContext(profile, request, QStringLiteral("plugins"), base);
    GitService git(hooks);
    git.clone(context, repository, target);
    if (hooks.log) {
        hooks.log(QStringLiteral("插件代码已安装。若有 requirements.txt，请在环境维护中安装其依赖后重启 ComfyUI。"));
    }
    return target;
}

void setPluginEnabled(const GitProfile& profile, const QString& name, bool enabled)
{
    if (isRequiredName(name) && !enabled) {
        throw RepositoryError(QStringLiteral("required_plugin"),
            QStringLiteral("创界插件是启动器的必需组件，不能停用。"));
    }
    QString diskName = name;
    QString source = childPath(profile.comfyPath, diskName);
    if (!pathExistsNoFollow(source) && enabled
        && !diskName.endsWith(kDisabledSuffix, Qt::CaseInsensitive)) {
        const QString disabledName = diskName + kDisabledSuffix;
        const QString disabledPath = childPath(profile.comfyPath, disabledName);
        if (pathExistsNoFollow(disabledPath)) {
            diskName = disabledName;
            source = disabledPath;
        }
    } else if (!pathExistsNoFollow(source) && !enabled
               && !diskName.endsWith(kDisabledSuffix, Qt::CaseInsensitive)) {
        const QString disabledPath =
            childPath(profile.comfyPath, diskName + kDisabledSuffix);
        if (pathExistsNoFollow(disabledPath)) {
            return;
        }
    }
    if (!pathExistsNoFollow(source)) {
        throw RepositoryError(QStringLiteral("not_found"), QStringLiteral("插件目录不存在"));
    }
    const bool disabled = diskName.endsWith(kDisabledSuffix, Qt::CaseInsensitive);
    if (enabled == !disabled) {
        return;
    }
    const QString target = enabled
        ? source.left(source.size() - kDisabledSuffix.size())
        : source + kDisabledSuffix;
    if (pathExistsNoFollow(target)) {
        throw RepositoryError(QStringLiteral("target_exists"), QStringLiteral("目标插件目录已存在，未覆盖"));
    }
    if (!QDir().rename(source, target)) {
        throw RepositoryError(QStringLiteral("io_error"), QStringLiteral("无法重命名插件目录"));
    }
}

void updatePlugin(const GitProfile& profile, const GitContext& baseContext,
    const RepositoryHooks& hooks, const QString& name)
{
    const QString path = childPath(profile.comfyPath, name);
    requireGitPlugin(path);
    GitContext context = baseContext;
    context.repositoryPath = path;
    GitService git(hooks);
    const GitState state = git.status(context);
    if (state.isDirty) {
        throw RepositoryError(QStringLiteral("dirty_worktree"),
            QStringLiteral("仓库有未提交修改，已停止版本操作；请先保存你的修改。"));
    }
    git.fetch(context);
    if (state.branch != QStringLiteral("HEAD")) {
        const QString target = QStringLiteral("origin/") + state.branch;
        if (git.revisionExists(context, target)) {
            git.fastForward(context, target);
            return;
        }
        git.update(context);
        return;
    }

    const ProcessResult head = git.run(context,
        {QStringLiteral("symbolic-ref"), QStringLiteral("--quiet"), QStringLiteral("--short"),
         QStringLiteral("refs/remotes/origin/HEAD")},
        true);
    QString revision = head.succeeded() ? head.standardOutput.trimmed() : QString();
    if (revision.isEmpty()) {
        const QVector<GitReference> references = git.references(context, &state);
        QString firstRemote;
        for (const GitReference& reference : references) {
            if (!reference.isRemote || !reference.name.startsWith(QStringLiteral("origin/"))
                || reference.name.endsWith(QStringLiteral("/HEAD"))) {
                continue;
            }
            if (reference.name == QStringLiteral("origin/main")) {
                revision = reference.name;
                break;
            }
            if (reference.name == QStringLiteral("origin/master") && revision.isEmpty()) {
                revision = reference.name;
            }
            if (firstRemote.isEmpty()) {
                firstRemote = reference.name;
            }
        }
        if (revision.isEmpty()) {
            revision = firstRemote;
        }
    }
    if (revision.isEmpty()) {
        throw RepositoryError(QStringLiteral("default_branch_missing"),
            QStringLiteral("未找到 origin 的默认分支，无法更新此插件。"));
    }
    git.checkout(context, revision);
}

QVector<PluginInfo> refreshPluginList(const GitProfile& profile, const QJsonObject& request,
    const RepositoryHooks& hooks)
{
    const GitContext baseContext = makeGitContext(profile, request, QStringLiteral("plugins"));
    const QVector<PluginInfo> before = listPlugins(profile, baseContext, hooks);
    for (const PluginInfo& plugin : before) {
        if (!plugin.isGit || plugin.remote.trimmed().isEmpty()) {
            continue;
        }
        tryFetchPlugin(profile, baseContext, hooks, plugin.name);
    }
    return listPlugins(profile, baseContext, hooks);
}

struct UpdateCandidate {
    QString name;
    QString head;
    QString branch;
    QString targetCommit;
};

QJsonObject candidateToJson(const UpdateCandidate& candidate)
{
    return QJsonObject{
        {QStringLiteral("name"), candidate.name},
        {QStringLiteral("head"), candidate.head},
        {QStringLiteral("branch"), candidate.branch},
        {QStringLiteral("targetCommit"), candidate.targetCommit},
    };
}

QVector<UpdateCandidate> parseCandidates(const QJsonValue& value)
{
    if (!value.isArray()) {
        throw RepositoryError(QStringLiteral("invalid_arguments"), QStringLiteral("updates 必须为数组"));
    }
    QVector<UpdateCandidate> candidates;
    for (const QJsonValue& item : value.toArray()) {
        if (!item.isObject()) {
            throw RepositoryError(QStringLiteral("invalid_arguments"), QStringLiteral("更新项格式无效"));
        }
        const QJsonObject object = item.toObject();
        candidates.append(UpdateCandidate{
            optionalText(object, QStringLiteral("name")),
            optionalText(object, QStringLiteral("head")),
            optionalText(object, QStringLiteral("branch")),
            optionalText(object, QStringLiteral("targetCommit")),
        });
    }
    return candidates;
}

} // namespace

QJsonObject pluginDispatch(const RepositoryHooks& hooks, const QString& operation,
    const QJsonObject& request)
{
    if (operation == QStringLiteral("plugins.loadCache")
        || operation == QStringLiteral("plugins.saveCache")) {
        const GitProfile profile = parseProfile(request);
        const QString cacheDirectory =
            stringValue(request, QStringLiteral("cacheDirectory"));
        if (operation == QStringLiteral("plugins.loadCache")) {
            return okWith(QJsonObject{
                {QStringLiteral("plugins"),
                 pluginsToJson(loadPluginCache(cacheDirectory, profile))},
            });
        }
        const QJsonValue pluginsValue = property(request, QStringLiteral("plugins"));
        if (!pluginsValue.isArray()) {
            throw RepositoryError(QStringLiteral("invalid_arguments"), QStringLiteral("plugins 必须为数组"));
        }
        const QVector<PluginInfo> plugins = pluginsFromJsonArray(pluginsValue.toArray());
        savePluginCache(cacheDirectory, profile, plugins);
        return ok();
    }

    const GitProfile profile = parseProfile(request);
    const GitContext baseContext = makeGitContext(profile, request, QStringLiteral("plugins"));

    if (operation == QStringLiteral("plugins.list")) {
        return okWith(QJsonObject{
            {QStringLiteral("plugins"), pluginsToJson(listPlugins(profile, baseContext, hooks))},
        });
    }
    if (operation == QStringLiteral("plugins.refresh")
        || operation == QStringLiteral("plugins.refreshList")) {
        return okWith(QJsonObject{
            {QStringLiteral("plugins"),
             pluginsToJson(refreshPluginList(profile, request, hooks))},
        });
    }
    if (operation == QStringLiteral("plugins.install")) {
        const QString repository = stringValue(request, QStringLiteral("repository"));
        const QString target = installPlugin(profile, request, hooks, repository);
        const QString name = QFileInfo(target).fileName();
        const QString requirements = QDir(target).filePath(QStringLiteral("requirements.txt"));
        const QJsonValue requirementsPath =
            QFileInfo(requirements).isFile() ? QJsonValue(requirements)
                                             : QJsonValue(QJsonValue::Null);
        return okWith(QJsonObject{
            {QStringLiteral("name"), name},
            {QStringLiteral("path"), target},
            {QStringLiteral("requirementsPath"), requirementsPath},
            {QStringLiteral("dependenciesInstalled"), false},
        });
    }
    if (operation == QStringLiteral("plugins.enable")
        || operation == QStringLiteral("plugins.disable")
        || operation == QStringLiteral("plugins.setEnabled")) {
        QString name = optionalText(request, QStringLiteral("plugin"));
        if (name.isEmpty()) {
            name = stringValue(request, QStringLiteral("name"));
        }
        const bool enabled = operation == QStringLiteral("plugins.enable")
            ? true
            : (operation == QStringLiteral("plugins.disable")
                      ? false
                      : optionalBoolean(request, QStringLiteral("enabled"), true));
        setPluginEnabled(profile, name, enabled);
        return okWith(QJsonObject{{QStringLiteral("name"), name}, {QStringLiteral("enabled"), enabled}});
    }
    if (operation == QStringLiteral("plugins.versions")) {
        QString name = optionalText(request, QStringLiteral("plugin"));
        if (name.isEmpty()) {
            name = stringValue(request, QStringLiteral("name"));
        }
        const QString path = childPath(profile.comfyPath, name);
        requireGitPlugin(path);
        GitContext context = baseContext;
        context.repositoryPath = path;
        GitService git(hooks);
        if (optionalBoolean(request, QStringLiteral("fetch"), true)) {
            git.fetch(context);
        }
        return okWith(QJsonObject{
            {QStringLiteral("references"), referencesToJson(git.references(context))},
        });
    }
    if (operation == QStringLiteral("plugins.switch")) {
        QString name = optionalText(request, QStringLiteral("plugin"));
        if (name.isEmpty()) {
            name = stringValue(request, QStringLiteral("name"));
        }
        const QString revision = stringValue(request, QStringLiteral("revision"));
        const QString path = childPath(profile.comfyPath, name);
        requireGitPlugin(path);
        GitContext context = baseContext;
        context.repositoryPath = path;
        GitService git(hooks);
        git.checkout(context, revision);
        return okWith(QJsonObject{{QStringLiteral("name"), name}, {QStringLiteral("revision"), revision}});
    }
    if (operation == QStringLiteral("plugins.update")) {
        QString name = optionalText(request, QStringLiteral("plugin"));
        if (name.isEmpty()) {
            name = stringValue(request, QStringLiteral("name"));
        }
        if (hooks.log) {
            hooks.log(QStringLiteral("正在更新插件：%1").arg(displayNameFor(name)));
        }
        updatePlugin(profile, baseContext, hooks, name);
        return okWith(QJsonObject{{QStringLiteral("name"), name}, {QStringLiteral("updated"), true}});
    }
    if (operation == QStringLiteral("plugins.updateAll")) {
        const QVector<PluginInfo> plugins = listPlugins(profile, baseContext, hooks);
        int updated = 0;
        QJsonArray failures;
        for (const PluginInfo& plugin : plugins) {
            if (!plugin.isGit) {
                continue;
            }
            try {
                if (hooks.log) {
                    hooks.log(QStringLiteral("正在更新插件：%1").arg(displayNameFor(plugin.name)));
                }
                updatePlugin(profile, baseContext, hooks, plugin.name);
                ++updated;
            } catch (const RepositoryError& error) {
                if (error.code() == QStringLiteral("cancelled")) {
                    throw;
                }
                if (hooks.log) {
                    hooks.log(QStringLiteral("插件 %1 更新失败：%2")
                                  .arg(displayNameFor(plugin.name), QString::fromUtf8(error.what())));
                }
                failures.append(QJsonObject{
                    {QStringLiteral("name"), plugin.name},
                    {QStringLiteral("message"), QString::fromUtf8(error.what())},
                });
            }
        }
        return okWith(QJsonObject{
            {QStringLiteral("updated"), updated},
            {QStringLiteral("failures"), failures},
        });
    }
    if (operation == QStringLiteral("plugins.checkUpdates")) {
        const QVector<PluginInfo> plugins = listPlugins(profile, baseContext, hooks);
        GitService git(hooks);
        QVector<UpdateCandidate> candidates;
        for (const PluginInfo& plugin : plugins) {
            if (!plugin.isGit || isRequiredName(plugin.name) || plugin.remote.trimmed().isEmpty()) {
                continue;
            }
            try {
                const QString path = childPath(profile.comfyPath, plugin.name);
                GitContext context = baseContext;
                context.repositoryPath = path;
                const GitState state = git.status(context);
                if (!tryFetchPlugin(profile, baseContext, hooks, plugin.name) || state.isDirty) {
                    continue;
                }
                const QString targetRef = resolveUpdateRef(git, context, false);
                if (targetRef.isEmpty()) {
                    continue;
                }
                const ProcessResult targetResult = git.run(context,
                    {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                     targetRef + QStringLiteral("^{commit}")},
                    true);
                const QString commit = targetResult.standardOutput.trimmed();
                if (!targetResult.succeeded()
                    || commit.compare(state.head, Qt::CaseInsensitive) == 0) {
                    continue;
                }
                const ProcessResult ancestor = git.run(context,
                    {QStringLiteral("merge-base"), QStringLiteral("--is-ancestor"), state.head, commit},
                    true);
                if (ancestor.succeeded()) {
                    candidates.append(UpdateCandidate{plugin.name, state.head, state.branch, commit});
                }
            } catch (const RepositoryError& error) {
                if (error.code() == QStringLiteral("cancelled")) {
                    throw;
                }
                if (hooks.log) {
                    hooks.log(QStringLiteral("插件 %1 更新检查失败，已保留当前版本：%2")
                                  .arg(displayNameFor(plugin.name), QString::fromUtf8(error.what())));
                }
            }
        }
        QJsonArray array;
        for (const UpdateCandidate& candidate : candidates) {
            array.append(candidateToJson(candidate));
        }
        return okWith(QJsonObject{{QStringLiteral("candidates"), array}});
    }
    if (operation == QStringLiteral("plugins.applyUpdates")) {
        QVector<UpdateCandidate> candidates =
            parseCandidates(property(request, QStringLiteral("updates")));
        GitService git(hooks);
        int updated = 0;
        QJsonArray failures;
        for (const UpdateCandidate& candidate : candidates) {
            if (isRequiredName(candidate.name)) {
                continue;
            }
            try {
                const QString path = childPath(profile.comfyPath, candidate.name);
                requireGitPlugin(path);
                GitContext context = baseContext;
                context.repositoryPath = path;
                const GitState state = git.status(context);
                if (state.isDirty || state.head.compare(candidate.head, Qt::CaseSensitive) != 0
                    || state.branch != candidate.branch) {
                    continue;
                }
                if (hooks.log) {
                    hooks.log(QStringLiteral("正在更新插件：%1").arg(candidate.name));
                }
                if (state.branch != QStringLiteral("HEAD")) {
                    git.fastForward(context, candidate.targetCommit);
                } else {
                    git.checkout(context, candidate.targetCommit);
                }
                ++updated;
            } catch (const RepositoryError& error) {
                if (error.code() == QStringLiteral("cancelled")) {
                    throw;
                }
                if (hooks.log) {
                    hooks.log(QStringLiteral("插件 %1 更新失败：%2")
                                  .arg(candidate.name, QString::fromUtf8(error.what())));
                }
                failures.append(QJsonObject{
                    {QStringLiteral("name"), candidate.name},
                    {QStringLiteral("message"), QString::fromUtf8(error.what())},
                });
            }
        }
        return okWith(QJsonObject{
            {QStringLiteral("updated"), updated},
            {QStringLiteral("failures"), failures},
        });
    }
    if (operation == QStringLiteral("plugins.ensureRequired")) {
        const QString repository =
            optionalText(request, QStringLiteral("repository"), kRequiredPluginRepository);
        const QString active = childPath(profile.comfyPath, kRequiredPluginName);
        const QString disabled = childPath(profile.comfyPath, kRequiredPluginName + kDisabledSuffix);
        QString installed;
        bool enableAfterUpdate = false;
        if (isPluginDirectory(active)) {
            installed = active;
        } else if (isPluginDirectory(disabled)) {
            installed = disabled;
            enableAfterUpdate = true;
        }
        if (installed.isEmpty()) {
            if (hooks.log) {
                hooks.log(QStringLiteral("正在安装启动器必需的创界插件。"));
            }
            installed = installPlugin(profile, request, hooks, repository);
        }
        requireGitPlugin(installed);
        GitContext context = baseContext;
        context.repositoryPath = installed;
        GitService git(hooks);
        const ProcessResult remoteResult = git.run(context,
            {QStringLiteral("config"), QStringLiteral("--get"), QStringLiteral("remote.origin.url")});
        if (!sameRepository(remoteResult.standardOutput.trimmed(), repository)) {
            throw RepositoryError(QStringLiteral("repository_mismatch"),
                QStringLiteral("ComfyUI-ChuangJie 目录已存在，但来源不是创界官方仓库；已保留原文件并停止自动更新。"));
        }
        if (hooks.log) {
            hooks.log(QStringLiteral("正在检查创界插件最新版。"));
        }
        git.updateDefault(context);
        if (enableAfterUpdate) {
            if (hooks.log) {
                hooks.log(QStringLiteral("正在启用启动器必需的创界插件。"));
            }
            if (pathExistsNoFollow(active)) {
                throw RepositoryError(QStringLiteral("target_exists"),
                    QStringLiteral("目标插件目录已存在，未覆盖"));
            }
            if (!QDir().rename(disabled, active)) {
                throw RepositoryError(QStringLiteral("io_error"),
                    QStringLiteral("无法启用必需插件"));
            }
            installed = active;
        }
        return okWith(QJsonObject{{QStringLiteral("path"), installed}});
    }
    if (operation == QStringLiteral("plugins.uninstall")) {
        QString name = optionalText(request, QStringLiteral("plugin"));
        if (name.isEmpty()) {
            name = stringValue(request, QStringLiteral("name"));
        }
        if (isRequiredName(name)) {
            throw RepositoryError(QStringLiteral("required_plugin"),
                QStringLiteral("创界插件是启动器的必需组件，不能卸载或停用。"));
        }
        const QString path = childPath(profile.comfyPath, name);
        if (!pathExistsNoFollow(path) || !QFileInfo(path).isDir()) {
            throw RepositoryError(QStringLiteral("not_found"), QStringLiteral("插件目录不存在"));
        }
        if (isGitPlugin(path)) {
            GitContext context = baseContext;
            context.repositoryPath = path;
            GitService git(hooks);
            if (git.status(context).isDirty) {
                throw RepositoryError(QStringLiteral("dirty_worktree"),
                    QStringLiteral("插件仓库有未提交修改，已停止卸载以保护本地工作。"));
            }
        }
        if (!removeTreeNoFollow(path) || pathExistsNoFollow(path)) {
            throw RepositoryError(QStringLiteral("io_error"), QStringLiteral("无法安全卸载插件目录"));
        }
        return okWith(QJsonObject{{QStringLiteral("name"), name}});
    }
    return failure(QStringLiteral("invalid_operation"), QStringLiteral("unsupported plugin operation"));
}

} // namespace cj::repositories::detail
