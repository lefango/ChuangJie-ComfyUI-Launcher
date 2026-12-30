#include "kernel_service.hpp"

#include "filesystem_support.hpp"
#include "network_transport.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTimer>
#include <QUuid>
#include <QXmlStreamReader>

#include <algorithm>
#include <exception>

namespace cj::repositories::detail {
namespace {

const QString kDefaultKernelRepository =
    QStringLiteral("https://github.com/Comfy-Org/ComfyUI.git");
const QString kReleaseFeedUrl =
    QStringLiteral("https://github.com/Comfy-Org/ComfyUI/releases.atom");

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

bool stableTagName(const QString& name)
{
    static const QRegularExpression expression(
        QStringLiteral("^v?\\d+(?:\\.\\d+){1,3}$"),
        QRegularExpression::UseUnicodePropertiesOption);
    return expression.match(name).hasMatch();
}

bool hexCommit(const QString& value)
{
    if (value.size() < 40 || value.size() > 64) {
        return false;
    }
    return std::all_of(value.cbegin(), value.cend(), [](QChar character) {
        const char16_t code = character.unicode();
        return (code >= u'0' && code <= u'9') || (code >= u'a' && code <= u'f')
            || (code >= u'A' && code <= u'F');
    });
}

bool isStableReference(const GitReference& reference)
{
    return reference.kind == QStringLiteral("稳定版") && stableTagName(reference.name)
        && hexCommit(reference.commitHash) && !containsControl(reference.name);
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

QString cacheFilePath(const QString& cacheDirectory, const QString& profileId)
{
    if (profileId.trimmed().isEmpty()) {
        throw RepositoryError(QStringLiteral("invalid_arguments"),
            QStringLiteral("环境 ID 为空，不能确定内核版本缓存。"));
    }
    const QString directory = normalizedFullPath(cacheDirectory);
    const QByteArray digest =
        QCryptographicHash::hash(profileId.toUtf8(), QCryptographicHash::Sha256);
    return QDir(directory).filePath(QString::fromLatin1(digest.toHex().toLower())
                                    + QStringLiteral(".json"));
}

QString normalizedPublishedDate(const QString& value)
{
    const QString trimmed = value.trimmed();
    QDateTime parsed = QDateTime::fromString(trimmed, Qt::ISODateWithMs);
    if (!parsed.isValid()) {
        parsed = QDateTime::fromString(trimmed, Qt::ISODate);
    }
    if (!parsed.isValid()) {
        throw RepositoryError(QStringLiteral("invalid_cache"),
            QStringLiteral("内核版本缓存中的发布时间无效"));
    }
    return parsed.toUTC().toString(Qt::ISODateWithMs);
}

GitReference referenceFromJson(const QJsonObject& object)
{
    const QJsonValue name = property(object, QStringLiteral("name"));
    const QJsonValue commit = property(object, QStringLiteral("commitHash"));
    if (!name.isString() || !commit.isString()) {
        throw RepositoryError(QStringLiteral("invalid_cache"), QStringLiteral("内核版本缓存格式无效"));
    }
    GitReference reference;
    reference.name = name.toString();
    reference.commitHash = commit.toString();
    const QStringList textFields{
        QStringLiteral("subject"), QStringLiteral("date"), QStringLiteral("kind"),
    };
    for (const QString& field : textFields) {
        const QJsonValue value = property(object, field);
        if (!value.isUndefined() && !value.isNull() && !value.isString()) {
            throw RepositoryError(QStringLiteral("invalid_cache"), QStringLiteral("内核版本缓存格式无效"));
        }
    }
    reference.subject = property(object, QStringLiteral("subject")).toString();
    reference.date = property(object, QStringLiteral("date")).toString();
    reference.kind = property(object, QStringLiteral("kind")).toString();
    const QJsonValue current = property(object, QStringLiteral("isCurrent"));
    const QJsonValue remote = property(object, QStringLiteral("isRemote"));
    if ((!current.isUndefined() && !current.isNull() && !current.isBool())
        || (!remote.isUndefined() && !remote.isNull() && !remote.isBool())) {
        throw RepositoryError(QStringLiteral("invalid_cache"), QStringLiteral("内核版本缓存格式无效"));
    }
    reference.isCurrent = current.toBool(false);
    reference.isRemote = remote.toBool(false);
    const QJsonValue published = property(object, QStringLiteral("publishedAt"));
    if (!published.isUndefined() && !published.isNull()) {
        if (!published.isString()) {
            throw RepositoryError(QStringLiteral("invalid_cache"), QStringLiteral("内核版本缓存格式无效"));
        }
        reference.publishedAt = normalizedPublishedDate(published.toString());
    }
    return reference;
}

QVector<GitReference> loadCached(const GitProfile& profile, const QString& cacheDirectory)
{
    if (cacheDirectory.isEmpty() || profile.id.trimmed().isEmpty()) {
        return {};
    }
    try {
        const QString path = cacheFilePath(cacheDirectory, profile.id);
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
        if (static_cast<int>(property(root, QStringLiteral("schemaVersion")).toInteger(-1)) != 1
            || property(root, QStringLiteral("profileId")).toString() != profile.id) {
            return {};
        }
        const QString cachedComfy =
            normalizedFullPath(property(root, QStringLiteral("comfyPath")).toString());
        if (cachedComfy.compare(normalizedFullPath(profile.comfyPath), Qt::CaseInsensitive) != 0) {
            return {};
        }
        const QJsonValue referencesValue = property(root, QStringLiteral("references"));
        if (!referencesValue.isArray()) {
            return {};
        }
        QVector<GitReference> references;
        for (const QJsonValue& value : referencesValue.toArray()) {
            if (!value.isObject()) {
                return {};
            }
            const GitReference reference = referenceFromJson(value.toObject());
            if (isStableReference(reference)) {
                references.append(reference);
            }
        }
        return references;
    } catch (const RepositoryError&) {
        return {};
    }
}

QJsonObject referenceToJson(const GitReference& reference)
{
    return QJsonObject{
        {QStringLiteral("Name"), reference.name},
        {QStringLiteral("CommitHash"), reference.commitHash},
        {QStringLiteral("Subject"), reference.subject},
        {QStringLiteral("Date"), reference.date},
        {QStringLiteral("Kind"), reference.kind},
        {QStringLiteral("IsCurrent"), reference.isCurrent},
        {QStringLiteral("IsRemote"), reference.isRemote},
        {QStringLiteral("PublishedAt"),
         reference.publishedAt.isEmpty() ? QJsonValue(QJsonValue::Null)
                                         : QJsonValue(reference.publishedAt)},
    };
}

QJsonObject publicReferenceToJson(const GitReference& reference)
{
    return QJsonObject{
        {QStringLiteral("name"), reference.name},
        {QStringLiteral("commitHash"), reference.commitHash},
        {QStringLiteral("subject"), reference.subject},
        {QStringLiteral("date"), reference.date},
        {QStringLiteral("kind"), reference.kind},
        {QStringLiteral("isCurrent"), reference.isCurrent},
        {QStringLiteral("isRemote"), reference.isRemote},
        {QStringLiteral("publishedAt"),
         reference.publishedAt.isEmpty() ? QJsonValue(QJsonValue::Null)
                                         : QJsonValue(reference.publishedAt)},
    };
}

QJsonArray publicReferences(const QVector<GitReference>& references)
{
    QJsonArray array;
    for (const GitReference& reference : references) {
        array.append(publicReferenceToJson(reference));
    }
    return array;
}

void saveCached(const GitProfile& profile, const QString& cacheDirectory,
    const QVector<GitReference>& references)
{
    if (cacheDirectory.isEmpty()) {
        return;
    }
    const QString path = cacheFilePath(cacheDirectory, profile.id);
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        throw RepositoryError(QStringLiteral("io_error"), QStringLiteral("无法创建内核版本缓存目录"));
    }
    QJsonArray array;
    for (const GitReference& reference : references) {
        array.append(referenceToJson(reference));
    }
    const QJsonObject snapshot{
        {QStringLiteral("SchemaVersion"), 1},
        {QStringLiteral("ProfileId"), profile.id},
        {QStringLiteral("ComfyPath"), normalizedFullPath(profile.comfyPath)},
        {QStringLiteral("References"), array},
    };
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    const QByteArray content = QJsonDocument(snapshot).toJson(QJsonDocument::Indented);
    if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size()
        || !file.commit()) {
        file.cancelWriting();
        throw RepositoryError(QStringLiteral("io_error"), QStringLiteral("无法写入内核版本缓存"));
    }
}

void fetchReleaseDates(const QString& proxyAddress, QHash<QString, QString>* dates)
{
    if (QCoreApplication::instance() == nullptr) {
        return;
    }
    QNetworkAccessManager manager;
    if (!proxyAddress.isEmpty()) {
        QNetworkProxy proxy;
        if (cj::network::MirrorRouter::parseProxy(proxyAddress, &proxy)) {
            manager.setProxy(proxy);
        }
    }
    QNetworkRequest request{QUrl(kReleaseFeedUrl)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
        QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setMaximumRedirectsAllowed(5);
    request.setTransferTimeout(5000);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("ChuangJie-Launcher"));

    QNetworkReply* reply = manager.get(request);
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &loop, [&] {
        reply->abort();
        loop.quit();
    });
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    timeout.start(5000);
    loop.exec();
    if (!timeout.isActive() || reply->isRunning()) {
        reply->abort();
    }
    const int status =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (reply->error() == QNetworkReply::NoError && status == 200) {
        const QByteArray body = reply->readAll();
        if (body.size() <= 4 * 1024 * 1024) {
            QHash<QString, QString> parsed;
            applyReleaseFeed(body, &parsed);
            for (auto it = parsed.constBegin(); it != parsed.constEnd(); ++it) {
                dates->insert(it.key(), it.value());
            }
        }
    }
    reply->deleteLater();
}

QVector<GitReference> refreshFromCheckout(const GitProfile& profile, const QJsonObject& request,
    const RepositoryHooks& hooks, bool fetchDates)
{
    const GitContext context = makeGitContext(profile, request, QStringLiteral("kernel"));
    GitService git(hooks);
    QVector<GitReference> stable;
    for (const GitReference& reference : git.references(context)) {
        if (isStableReference(reference)) {
            stable.append(reference);
        }
    }
    const QString cacheDirectory = optionalText(request, QStringLiteral("cacheDirectory"));
    if (stable.isEmpty()) {
        return loadCached(profile, cacheDirectory);
    }

    QHash<QString, QString> published;
    for (const GitReference& cached : loadCached(profile, cacheDirectory)) {
        if (!cached.publishedAt.isEmpty()) {
            published.insert(cached.name, cached.publishedAt);
        }
    }
    if (fetchDates) {
        fetchReleaseDates(context.proxyAddress, &published);
    }
    for (GitReference& reference : stable) {
        if (published.contains(reference.name)) {
            reference.publishedAt = published.value(reference.name);
        }
    }
    saveCached(profile, cacheDirectory, stable);
    return stable;
}

bool requestHasNetwork(const QJsonObject& request)
{
    const QJsonValue direct = property(request, QStringLiteral("network"));
    if (direct.isObject()) {
        return true;
    }
    const QJsonValue settings = property(request, QStringLiteral("settings"));
    return settings.isObject()
        && property(settings.toObject(), QStringLiteral("network")).isObject();
}

bool fetchReleaseDatesRequested(const QJsonObject& request)
{
    const QJsonValue value = property(request, QStringLiteral("fetchReleaseDates"));
    if (!value.isUndefined() && !value.isNull()) {
        if (!value.isBool()) {
            throw RepositoryError(QStringLiteral("invalid_arguments"),
                QStringLiteral("fetchReleaseDates 必须为布尔值"));
        }
        return value.toBool();
    }
    return requestHasNetwork(request);
}

GitReference selectedReference(const GitProfile& profile, const QJsonObject& request,
    const RepositoryHooks& hooks)
{
    QJsonObject selectedObject = request;
    const QJsonValue nested = property(request, QStringLiteral("selected"));
    if (nested.isObject()) {
        selectedObject = nested.toObject();
    }
    QString name = optionalText(selectedObject, QStringLiteral("revision"));
    if (name.isEmpty()) {
        name = optionalText(selectedObject, QStringLiteral("name"));
    }
    if (name.isEmpty()) {
        name = optionalText(request, QStringLiteral("revision"));
    }
    if (name.isEmpty()) {
        throw RepositoryError(QStringLiteral("invalid_arguments"), QStringLiteral("缺少目标内核版本"));
    }
    validateRevision(name);

    QString commit = optionalText(selectedObject, QStringLiteral("commitHash"));
    if (commit.isEmpty()) {
        commit = optionalText(selectedObject, QStringLiteral("commit"));
    }
    if (!commit.isEmpty()) {
        if (!hexCommit(commit)) {
            throw RepositoryError(QStringLiteral("invalid_arguments"), QStringLiteral("目标提交哈希无效"));
        }
        return GitReference{name, commit, {}, {}, QStringLiteral("稳定版"), false, false, {}};
    }

    const QString cacheDirectory = optionalText(request, QStringLiteral("cacheDirectory"));
    if (!cacheDirectory.isEmpty()) {
        for (const GitReference& reference : loadCached(profile, cacheDirectory)) {
            if (reference.name == name) {
                return reference;
            }
        }
    }

    const GitContext context = makeGitContext(profile, request, QStringLiteral("kernel"));
    GitService git(hooks);
    for (const GitReference& reference : git.references(context)) {
        if (reference.name == name && isStableReference(reference)) {
            return reference;
        }
    }
    throw RepositoryError(QStringLiteral("version_not_found"),
        QStringLiteral("目标不在当前内核正式版列表中，请先刷新列表。"));
}

bool hasTrackedChanges(const GitState& state)
{
    return std::any_of(state.changes.cbegin(), state.changes.cend(), [](const QString& change) {
        return !change.startsWith(QStringLiteral("??"));
    });
}

QString shortHash(const QString& value)
{
    return value.size() <= 7 ? value : value.left(7);
}

QString stashTrackedChanges(const GitContext& context, const RepositoryHooks& hooks,
    const QString& purpose)
{
    const QString marker = QUuid::createUuid().toString(QUuid::WithoutBraces);
    GitService git(hooks);
    git.run(context,
        {QStringLiteral("stash"), QStringLiteral("push"), QStringLiteral("--message"),
         QStringLiteral("ChuangJie kernel %1 %2").arg(purpose, marker)});
    const ProcessResult list = git.run(context,
        {QStringLiteral("stash"), QStringLiteral("list"), QStringLiteral("--format=%H%x09%s")});
    for (QString line : list.standardOutput.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        if (line.endsWith(QLatin1Char('\r'))) {
            line.chop(1);
        }
        const QStringList fields = line.split(QLatin1Char('\t'));
        if (fields.size() >= 2 && fields.at(1).contains(marker)) {
            const QString stash = fields.at(0).trimmed();
            if (hooks.log) {
                hooks.log(QStringLiteral("已在 Git 中保存内核目录本地修改（恢复点 %1）。")
                              .arg(shortHash(stash)));
            }
            return stash;
        }
    }
    return {};
}

void preflightStash(const GitContext& sourceContext, const RepositoryHooks& hooks,
    const QString& commit, const QString& stash)
{
    const QString tempRoot = normalizedFullPath(QDir::tempPath());
    const QString tempPath = QDir::cleanPath(
        QDir(tempRoot).filePath(QStringLiteral("chuangjie-kernel-%1")
                                    .arg(QUuid::createUuid().toString(QUuid::WithoutBraces))));
    const QString prefix = QDir::cleanPath(tempRoot) + QLatin1Char('/');
    if (!tempPath.startsWith(prefix, Qt::CaseInsensitive) || pathExistsNoFollow(tempPath)) {
        throw RepositoryError(QStringLiteral("io_error"),
            QStringLiteral("无法创建隔离的内核修改预检目录。"));
    }

    GitService git(hooks);
    RepositoryHooks cleanupHooks = hooks;
    cleanupHooks.isCancelled = {};
    GitService cleanupGit(cleanupHooks);
    bool added = false;
    try {
        git.run(sourceContext,
            {QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("--quiet"),
             QStringLiteral("--detach"), tempPath, commit});
        added = true;
        GitContext tempContext = sourceContext;
        tempContext.repositoryPath = tempPath;
        const ProcessResult apply = git.run(tempContext,
            {QStringLiteral("stash"), QStringLiteral("apply"), QStringLiteral("--index"), stash}, true);
        if (!apply.succeeded()) {
            throw RepositoryError(QStringLiteral("stash_conflict"),
                QStringLiteral("目标内核与本地修改存在冲突，原内核未切换。原修改已恢复到当前目录，"
                               "Git 恢复点 %1 也已保留。%2")
                    .arg(shortHash(stash), joinFailure(apply)));
        }
        if (hooks.log) {
            hooks.log(QStringLiteral("已在隔离工作区验证本地修改可应用到目标内核。"));
        }
    } catch (...) {
        std::exception_ptr failure = std::current_exception();
        if (added) {
            const ProcessResult remove = cleanupGit.run(sourceContext,
                {QStringLiteral("worktree"), QStringLiteral("remove"), QStringLiteral("--force"),
                 tempPath},
                true);
            if (!remove.succeeded() || pathExistsNoFollow(tempPath)) {
                throw RepositoryError(QStringLiteral("worktree_cleanup_failed"),
                    QStringLiteral("隔离预检工作区未能清理：%1").arg(tempPath));
            }
        }
        std::rethrow_exception(failure);
    }

    if (added) {
        const ProcessResult remove = cleanupGit.run(sourceContext,
            {QStringLiteral("worktree"), QStringLiteral("remove"), QStringLiteral("--force"),
             tempPath},
            true);
        if (!remove.succeeded() || pathExistsNoFollow(tempPath)) {
            throw RepositoryError(QStringLiteral("worktree_cleanup_failed"),
                QStringLiteral("隔离预检工作区未能清理：%1").arg(tempPath));
        }
    }
}

void restoreSwitch(const GitContext& context, const RepositoryHooks& hooks,
    const GitState& before, const GitReference& selected, const QString& recoveryStash)
{
    RepositoryHooks rollbackHooks = hooks;
    rollbackHooks.isCancelled = {};
    GitService git(rollbackHooks);
    const GitState now = git.status(context);
    if (now.head.compare(before.head, Qt::CaseSensitive) != 0) {
        if (now.head.compare(selected.commitHash, Qt::CaseSensitive) != 0) {
            throw RepositoryError(QStringLiteral("external_change"),
                QStringLiteral("检测到外部版本变更；为保护当前内核，未执行自动回退。"));
        }
        if (hasTrackedChanges(now)) {
            const QString rollbackStash =
                stashTrackedChanges(context, rollbackHooks, QStringLiteral("rollback checkpoint"));
            const GitState clean = git.status(context);
            if (rollbackStash.isEmpty() || hasTrackedChanges(clean)) {
                throw RepositoryError(QStringLiteral("rollback_failed"),
                    QStringLiteral("回退前无法安全保存当前本地修改。"));
            }
            if (hooks.log) {
                hooks.log(QStringLiteral("回退保护点 %1 保留。").arg(shortHash(rollbackStash)));
            }
        }
        const QString restoreRevision =
            before.branch == QStringLiteral("HEAD") ? before.head : before.branch;
        git.run(context, {QStringLiteral("checkout"), restoreRevision});
        const GitState restored = git.status(context);
        if (restored.head.compare(before.head, Qt::CaseSensitive) != 0) {
            throw RepositoryError(QStringLiteral("rollback_failed"), QStringLiteral("回退后提交不匹配。"));
        }
        if (hooks.log) {
            hooks.log(QStringLiteral("已恢复原内核版本。"));
        }
    }

    if (!recoveryStash.isEmpty()) {
        const GitState restored = git.status(context);
        if (hasTrackedChanges(restored)) {
            throw RepositoryError(QStringLiteral("rollback_failed"),
                QStringLiteral("原内核已恢复，但检测到新的目录修改；未覆盖这些修改，"
                               "原 Git 恢复点仍保留。"));
        }
        git.run(context,
            {QStringLiteral("stash"), QStringLiteral("apply"), QStringLiteral("--index"),
             recoveryStash});
        if (hooks.log) {
            hooks.log(QStringLiteral("已恢复切换前的内核目录修改。"));
        }
    }
}

struct SwitchResult {
    QString previousHead;
    QString head;
    QString recoveryStash;
    QJsonObject componentRepair;
};

SwitchResult switchKernel(const GitProfile& profile, const QJsonObject& request,
    const RepositoryHooks& hooks, const GitReference& selected)
{
    if (!hexCommit(selected.commitHash)) {
        throw RepositoryError(QStringLiteral("invalid_arguments"),
            QStringLiteral("目标提交哈希无效"));
    }
    validateRevision(selected.name);
    const GitContext context = makeGitContext(profile, request, QStringLiteral("kernel"));
    RepositoryHooks rollbackHooks = hooks;
    rollbackHooks.isCancelled = {};
    GitService git(hooks);
    GitService rollbackGit(rollbackHooks);
    const GitState before = rollbackGit.status(context);
    const ProcessResult tag = rollbackGit.run(context,
        {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
         QStringLiteral("refs/tags/") + selected.name + QStringLiteral("^{commit}")},
        true);
    if (!tag.succeeded() || tag.standardOutput.trimmed() != selected.commitHash) {
        throw RepositoryError(QStringLiteral("tag_mismatch"),
            QStringLiteral("正式版标签与缓存不一致，请刷新后重试。"));
    }
    if (before.head == selected.commitHash) {
        return SwitchResult{before.head, before.head, {}, {}};
    }

    QString recoveryStash;
    QJsonObject componentRepair;
    const auto validateCheckout = [&] {
        if (rollbackGit.status(context).head != selected.commitHash) {
            throw RepositoryError(QStringLiteral("concurrent_change"),
                QStringLiteral("内核版本在检查依赖时发生变化。"));
        }
        if (hooks.isCancelled && hooks.isCancelled()) {
            throw RepositoryError(QStringLiteral("cancelled"), QStringLiteral("操作已取消"));
        }
    };
    try {
        if (hasTrackedChanges(before)) {
            recoveryStash =
                stashTrackedChanges(context, rollbackHooks, QStringLiteral("before kernel switch"));
            const GitState stashed = rollbackGit.status(context);
            if (stashed.head != before.head || stashed.branch != before.branch) {
                throw RepositoryError(QStringLiteral("concurrent_change"),
                    QStringLiteral("内核版本在准备本地恢复点时发生变化，已停止切换。"));
            }
            if (hasTrackedChanges(stashed)) {
                throw RepositoryError(QStringLiteral("stash_failed"),
                    QStringLiteral("无法安全保存内核目录中的已跟踪修改，已停止切换。"));
            }
            if (recoveryStash.isEmpty()) {
                throw RepositoryError(QStringLiteral("stash_failed"),
                    QStringLiteral("没有为内核目录修改创建 Git 恢复点，已停止切换。"));
            }
            preflightStash(context, hooks, selected.commitHash, recoveryStash);
        }

        git.run(context, {QStringLiteral("checkout"), selected.commitHash});
        if (!recoveryStash.isEmpty()) {
            git.run(context,
                {QStringLiteral("stash"), QStringLiteral("apply"), QStringLiteral("--index"),
                 recoveryStash});
            if (hooks.log) {
                hooks.log(QStringLiteral("已恢复内核目录的本地修改；Git 恢复点 %1 保留。")
                              .arg(shortHash(recoveryStash)));
            }
        }

        if (hooks.isCancelled && hooks.isCancelled()) {
            throw RepositoryError(QStringLiteral("cancelled"), QStringLiteral("操作已取消"));
        }
        if (!hooks.inspectDependencies) {
            throw RepositoryError(QStringLiteral("dependency_check_unavailable"),
                QStringLiteral("依赖检查尚未接入，已取消内核切换并回滚。"));
        }
        if (hooks.log) {
            hooks.log(QStringLiteral("正在检查新版本依赖"));
        }
        QStringList missing;
        try {
            missing = hooks.inspectDependencies(profile.pythonPath, profile.comfyPath);
        } catch (const RepositoryError&) {
            throw;
        } catch (const std::exception& error) {
            throw RepositoryError(QStringLiteral("dependency_check_failed"),
                QString::fromUtf8(error.what()));
        }
        if (hooks.isCancelled && hooks.isCancelled()) {
            throw RepositoryError(QStringLiteral("cancelled"), QStringLiteral("操作已取消"));
        }
        if (!missing.isEmpty()) {
            if (!hooks.repairDependencies && !hooks.installDependencies) {
                throw RepositoryError(QStringLiteral("dependency_install_unavailable"),
                    QStringLiteral("依赖安装尚未接入，已取消内核切换并回滚。"));
            }
            try {
                if (hooks.repairDependencies)
                    componentRepair = hooks.repairDependencies(validateCheckout);
                else
                    hooks.installDependencies(missing);
            } catch (const RepositoryError&) {
                throw;
            } catch (const std::exception& error) {
                throw RepositoryError(QStringLiteral("dependency_install_failed"),
                    QString::fromUtf8(error.what()));
            }
        }
        if (componentRepair.isEmpty())
            validateCheckout();
    } catch (...) {
        std::exception_ptr failure = std::current_exception();
        try {
            restoreSwitch(context, rollbackHooks, before, selected, recoveryStash);
        } catch (const std::exception& rollback) {
            const QString checkpoint = recoveryStash.isEmpty()
                ? QString()
                : QStringLiteral("本地修改的 Git 恢复点为 %1。").arg(shortHash(recoveryStash));
            throw RepositoryError(QStringLiteral("rollback_failed"),
                QStringLiteral("切换失败，自动恢复未完成。%1请核对原提交 %2。%3")
                    .arg(checkpoint, before.head, QString::fromUtf8(rollback.what())));
        }
        std::rethrow_exception(failure);
    }

    return SwitchResult{before.head, selected.commitHash, recoveryStash, componentRepair};
}

QString installKernel(const GitProfile& profile, const QJsonObject& request,
    const RepositoryHooks& hooks, const QString& repository)
{
    validateRepository(repository);
    const QString target = normalizedFullPath(profile.comfyPath);
    if (!pathExistsNoFollow(target)) {
        const QString parentPath = QFileInfo(target).absolutePath();
        if (!QDir().mkpath(parentPath)) {
            throw RepositoryError(QStringLiteral("io_error"), QStringLiteral("无法创建内核安装目录"));
        }
        const GitContext context =
            makeGitContext(profile, request, QStringLiteral("kernel"), parentPath);
        GitService git(hooks);
        git.clone(context, repository, target);
    } else if (!QFileInfo(target).isDir()) {
        throw RepositoryError(QStringLiteral("target_exists"),
            QStringLiteral("内核安装目标不是目录，已保留原文件。"));
    } else if (!pathExistsNoFollow(QDir(target).filePath(QStringLiteral(".git")))) {
        throw RepositoryError(QStringLiteral("target_exists"),
            QStringLiteral("内核安装目标已存在且不是 Git 仓库，已保留原目录。"));
    }
    return target;
}

} // namespace

void applyReleaseFeed(const QByteArray& atomXml, QHash<QString, QString>* publishedDates)
{
    if (publishedDates == nullptr) {
        return;
    }
    QHash<QString, QString> parsed;
    QXmlStreamReader reader(atomXml);
    bool inEntry = false;
    int field = 0;
    QString title;
    QString updated;
    while (!reader.atEnd()) {
        const QXmlStreamReader::TokenType token = reader.readNext();
        if (token == QXmlStreamReader::StartElement) {
            const QStringView name = reader.name();
            if (name == QStringLiteral("entry")) {
                inEntry = true;
                field = 0;
                title.clear();
                updated.clear();
            } else if (inEntry && name == QStringLiteral("title")) {
                field = 1;
            } else if (inEntry && name == QStringLiteral("updated")) {
                field = 2;
            }
        } else if (token == QXmlStreamReader::Characters && inEntry && field != 0) {
            if (field == 1) {
                title += reader.text();
            } else {
                updated += reader.text();
            }
        } else if (token == QXmlStreamReader::EndElement) {
            const QStringView name = reader.name();
            if (name == QStringLiteral("entry") && inEntry) {
                title = title.trimmed();
                updated = updated.trimmed();
                QDateTime date = QDateTime::fromString(updated, Qt::ISODateWithMs);
                if (!date.isValid()) {
                    date = QDateTime::fromString(updated, Qt::ISODate);
                }
                if (stableTagName(title) && date.isValid()) {
                    parsed.insert(title, date.toUTC().toString(Qt::ISODateWithMs));
                }
                inEntry = false;
                field = 0;
            } else if (name == QStringLiteral("title") || name == QStringLiteral("updated")) {
                field = 0;
            }
        }
    }
    if (!reader.hasError()) {
        for (auto it = parsed.constBegin(); it != parsed.constEnd(); ++it) {
            publishedDates->insert(it.key(), it.value());
        }
    }
}

QJsonObject kernelDispatch(const RepositoryHooks& hooks, const QString& operation,
    const QJsonObject& request)
{
    const GitProfile profile = parseProfile(request);
    const QString cacheDirectory = optionalText(request, QStringLiteral("cacheDirectory"));

    if (operation == QStringLiteral("kernel.loadCached")
        || operation == QStringLiteral("kernel.list")) {
        if (cacheDirectory.isEmpty()) {
            throw RepositoryError(QStringLiteral("invalid_arguments"),
                QStringLiteral("缺少 cacheDirectory"));
        }
        return okWith(QJsonObject{
            {QStringLiteral("references"),
             publicReferences(loadCached(profile, cacheDirectory))},
        });
    }
    if (operation == QStringLiteral("kernel.refresh")) {
        const GitContext context = makeGitContext(profile, request, QStringLiteral("kernel"));
        GitService git(hooks);
        git.fetch(context);
        const QVector<GitReference> references =
            refreshFromCheckout(profile, request, hooks, fetchReleaseDatesRequested(request));
        return okWith(QJsonObject{
            {QStringLiteral("references"), publicReferences(references)},
        });
    }
    if (operation == QStringLiteral("kernel.refreshCheckout")) {
        const QVector<GitReference> references =
            refreshFromCheckout(profile, request, hooks, fetchReleaseDatesRequested(request));
        return okWith(QJsonObject{
            {QStringLiteral("references"), publicReferences(references)},
        });
    }
    if (operation == QStringLiteral("kernel.switch")) {
        const GitReference selected = selectedReference(profile, request, hooks);
        const SwitchResult result = switchKernel(profile, request, hooks, selected);
        QJsonObject response{
            {QStringLiteral("previousHead"), result.previousHead},
            {QStringLiteral("head"), result.head},
            {QStringLiteral("recoveryStash"),
             result.recoveryStash.isEmpty() ? QJsonValue(QJsonValue::Null)
                                            : QJsonValue(result.recoveryStash)},
            {QStringLiteral("version"), selected.name},
        };
        if (!result.componentRepair.isEmpty())
            response.insert(QStringLiteral("componentRepair"), result.componentRepair);
        return okWith(response);
    }
    if (operation == QStringLiteral("kernel.install")
        || operation == QStringLiteral("kernel.installFirst")) {
        QString repository =
            optionalText(request, QStringLiteral("repository"), kDefaultKernelRepository);
        const QString target = installKernel(profile, request, hooks, repository);
        QJsonObject result{{QStringLiteral("path"), target}};
        const QString revision = optionalText(request, QStringLiteral("revision"));
        if (!revision.isEmpty()) {
            GitProfile installed = profile;
            installed.comfyPath = target;
            const GitReference selected = selectedReference(installed, request, hooks);
            const SwitchResult switched = switchKernel(installed, request, hooks, selected);
            result.insert(QStringLiteral("head"), switched.head);
            result.insert(QStringLiteral("version"), selected.name);
        }
        if (!cacheDirectory.isEmpty()) {
            const QVector<GitReference> references =
                refreshFromCheckout(profile, request, hooks, false);
            result.insert(QStringLiteral("references"), publicReferences(references));
        }
        return okWith(result);
    }
    return failure(QStringLiteral("invalid_operation"), QStringLiteral("unsupported kernel operation"));
}

} // namespace cj::repositories::detail
