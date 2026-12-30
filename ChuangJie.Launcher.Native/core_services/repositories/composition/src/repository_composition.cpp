#include "cj/core/repositories_composition.hpp"

#include "cj/core/packages.hpp"
#include "cj/core/environment.hpp"
#include "cj/core/launch.hpp"

#include <QJsonArray>
#include <QJsonValue>
#include <QDir>

#include <utility>

namespace cj::repositories {
namespace {

void copyIfPresent(const QJsonObject& source, QJsonObject& target, const QString& key)
{
    const QJsonValue value = source.value(key);
    if (!value.isUndefined()) {
        target.insert(key, value);
    }
}

QString auditCode(const QJsonObject& response)
{
    const QString code = response.value(QStringLiteral("code")).toString().trimmed();
    return code.isEmpty() ? QStringLiteral("dependency_check_failed") : code;
}

QString auditMessage(const QJsonObject& response)
{
    const QString message = response.value(QStringLiteral("message")).toString().trimmed();
    return message.isEmpty() ? QStringLiteral("dependency audit failed") : message;
}

} // namespace

CompositionService::CompositionService(CompositionOptions options)
    : options_(std::move(options))
{
}

QJsonObject CompositionService::packageRequest(const QJsonObject& overrides) const
{
    QJsonObject request = options_.packageDefaults;
    for (auto it = overrides.constBegin(); it != overrides.constEnd(); ++it) {
        request.insert(it.key(), it.value());
    }
    return request;
}

QJsonObject CompositionService::invokePackage(const QString& operation,
    const QJsonObject& request) const
{
    if (options_.packageInvoker) {
        return options_.packageInvoker(operation, request);
    }
    return cj::packages::invoke(operation, request, options_.progress,
        options_.hooks.isCancelled,
        options_.hooks.log);
}

RepositoryHooks CompositionService::hooksFor(const QJsonObject& request) const
{
    RepositoryHooks hooks = options_.hooks;
    if (hooks.inspectDependencies) {
        return hooks;
    }

    QJsonObject forwarded = options_.packageDefaults;
    const QJsonObject profile = request.value(QStringLiteral("profile")).toObject();
    for (const QString& key : {QStringLiteral("network"), QStringLiteral("environment"),
             QStringLiteral("timeoutMs"), QStringLiteral("workingDirectory")}) {
        copyIfPresent(request, forwarded, key);
        copyIfPresent(profile, forwarded, key);
    }

    hooks.inspectDependencies = [this, forwarded](const QString& pythonPath,
                                    const QString& comfyPath) -> QStringList {
        if (pythonPath.trimmed().isEmpty() || comfyPath.trimmed().isEmpty()) {
            throw RepositoryError(QStringLiteral("invalid_arguments"),
                QStringLiteral("依赖审计缺少 pythonPath 或 comfyPath"));
        }
        QJsonObject audit = forwarded;
        audit.insert(QStringLiteral("pythonPath"), pythonPath);
        audit.insert(QStringLiteral("comfyPath"), comfyPath);
        const QJsonObject response =
            invokePackage(QStringLiteral("packages.dependencies.audit"), audit);
        if (!response.value(QStringLiteral("ok")).toBool(false)) {
            throw RepositoryError(auditCode(response), auditMessage(response));
        }
        const QJsonValue missingValue = response.value(QStringLiteral("missing"));
        if (!missingValue.isArray()) {
            throw RepositoryError(QStringLiteral("dependency_check_failed"),
                QStringLiteral("依赖审计结果缺少 missing 数组"));
        }
        QStringList missing;
        for (const QJsonValue& value : missingValue.toArray()) {
            if (!value.isString()) {
                throw RepositoryError(QStringLiteral("dependency_check_failed"),
                    QStringLiteral("依赖审计结果包含非字符串项"));
            }
            missing.append(value.toString());
        }
        return missing;
    };
    return hooks;
}

QStringList CompositionService::operations() const
{
    QStringList names = RepositoryService::operationNames();
    names.append(cj::packages::operations());
    names.append(cj::environment::operations());
    names.append(QStringLiteral("environment.component.commit"));
    names.append(cj::launch_control::operations());
    names.removeDuplicates();
    names.sort(Qt::CaseSensitive);
    return names;
}

QJsonObject CompositionService::invoke(const QString& operation,
    const QJsonObject& request) const
{
    if (operation == QStringLiteral("environment.component.commit")) {
        return commitComponent(request);
    }
    if (operation.startsWith(QStringLiteral("packages."))) {
        return invokePackage(operation, packageRequest(request));
    }
    if (operation.startsWith(QStringLiteral("environment."))) {
        return cj::environment::invoke(operation, request, options_.progress,
            options_.hooks.isCancelled);
    }
    if (operation.startsWith(QStringLiteral("launch."))) {
        return cj::launch_control::invoke(operation, request, options_.progress,
            options_.hooks.isCancelled);
    }
    auto hooks = hooksFor(request);
    if (operation == QStringLiteral("kernel.switch") && request.contains(QStringLiteral("dependencyRepair"))
        && !hooks.installDependencies && !hooks.repairDependencies) {
        hooks.repairDependencies = [this, request](const std::function<void()>& validateCheckout) {
            return repairKernelDependencies(request, validateCheckout);
        };
    }
    return RepositoryService(std::move(hooks)).invoke(operation, request);
}

QJsonObject CompositionService::repairKernelDependencies(const QJsonObject& request,
    const std::function<void()>& validateCheckout) const
{
    const QJsonObject repair = request.value(QStringLiteral("dependencyRepair")).toObject();
    const QString settingsPath = repair.value(QStringLiteral("settingsPath")).toString();
    const QString candidateRoot = repair.value(QStringLiteral("candidateRoot")).toString();
    const auto profile = request.value(QStringLiteral("profile")).toObject();
    QString comfyPath;
    for (auto it = profile.constBegin(); it != profile.constEnd(); ++it) {
        if (it.key().compare(QStringLiteral("comfyPath"), Qt::CaseInsensitive) == 0) {
            comfyPath = it.value().toString();
            break;
        }
    }
    if (!QDir::isAbsolutePath(settingsPath) || !QDir::isAbsolutePath(candidateRoot)
        || !QDir::isAbsolutePath(comfyPath)) {
        throw RepositoryError(QStringLiteral("invalid_arguments"),
            QStringLiteral("内核依赖修复需要环境路径、配置文件及隔离候选目录"));
    }
    QJsonObject package = packageRequest(repair);
    copyIfPresent(request, package, QStringLiteral("network"));
    package.insert(QStringLiteral("profile"), profile);
    package.insert(QStringLiteral("auditComfy"), true);
    package.insert(QStringLiteral("change"), QJsonObject{
        {QStringLiteral("action"), QStringLiteral("kernelRequirements")},
        {QStringLiteral("requirementsPath"), QDir(comfyPath).filePath(QStringLiteral("requirements.txt"))},
    });
    const auto candidate = invokePackage(QStringLiteral("packages.candidate.prepare"), package);
    if (!candidate.value(QStringLiteral("ok")).toBool())
        throw RepositoryError(auditCode(candidate), auditMessage(candidate));
    const QJsonObject token{{QStringLiteral("candidateToken"), candidate.value(QStringLiteral("candidateToken"))}};
    const auto release = [&] {
        // Releasing the in-memory token is best-effort after the durable commit.
        try {
            (void)invokePackage(QStringLiteral("packages.candidate.release"), token);
        } catch (...) {
        }
    };
    QJsonObject committed;
    try {
        validateCheckout();
        auto commit = token;
        commit.insert(QStringLiteral("SettingsPath"), settingsPath);
        committed = commitComponent(commit);
        if (!committed.value(QStringLiteral("ok")).toBool())
            throw RepositoryError(auditCode(committed), auditMessage(committed));
    } catch (...) {
        release();
        throw;
    }
    release();
    committed.remove(QStringLiteral("candidateToken"));
    return committed;
}

QJsonObject CompositionService::commitComponent(const QJsonObject& request) const
{
    const QString candidateToken =
        request.value(QStringLiteral("candidateToken")).toString().trimmed();
    if (candidateToken.isEmpty() || candidateToken.contains(QChar::Null)) {
        return QJsonObject{
            {QStringLiteral("ok"), false},
            {QStringLiteral("code"), QStringLiteral("invalid_arguments")},
            {QStringLiteral("message"), QStringLiteral("candidateToken must be a non-empty string")},
        };
    }
    const QJsonObject candidate = invokePackage(
        QStringLiteral("packages.candidate.get"),
        QJsonObject{{QStringLiteral("candidateToken"), candidateToken}});
    if (!candidate.value(QStringLiteral("ok")).toBool()) {
        return candidate;
    }
    const QJsonObject original = candidate.value(QStringLiteral("originalProfile")).toObject();
    const QJsonObject prepared = candidate.value(QStringLiteral("preparedProfile")).toObject();
    if (original.isEmpty() || prepared.isEmpty()) {
        return QJsonObject{
            {QStringLiteral("ok"), false},
            {QStringLiteral("code"), QStringLiteral("invalid_candidate")},
            {QStringLiteral("message"),
             QStringLiteral("candidate does not contain original and prepared profiles")},
        };
    }

    QJsonObject environmentRequest = request;
    if (environmentRequest.value(QStringLiteral("ProfileId")).toString().trimmed().isEmpty()) {
        QString profileId = prepared.value(QStringLiteral("id")).toString().trimmed();
        if (profileId.isEmpty()) {
            profileId = prepared.value(QStringLiteral("Id")).toString().trimmed();
        }
        if (profileId.isEmpty()) {
            profileId = original.value(QStringLiteral("id")).toString().trimmed();
            if (profileId.isEmpty()) {
                profileId = original.value(QStringLiteral("Id")).toString().trimmed();
            }
        }
        environmentRequest.insert(QStringLiteral("ProfileId"), profileId);
    }
    QJsonObject committed = cj::environment::commitComponentProfile(
        environmentRequest, original, prepared, options_.hooks.isCancelled);
    if (committed.value(QStringLiteral("ok")).toBool()) {
        committed.insert(QStringLiteral("candidateToken"), candidateToken);
        if (candidate.contains(QStringLiteral("candidatePath"))) {
            committed.insert(QStringLiteral("candidatePath"),
                candidate.value(QStringLiteral("candidatePath")));
        }
    }
    return committed;
}

QJsonObject CompositionService::auditDependencies(const QString& pythonPath,
    const QString& comfyPath, const QJsonObject& options) const
{
    QJsonObject request = packageRequest(options);
    request.insert(QStringLiteral("pythonPath"), pythonPath);
    request.insert(QStringLiteral("comfyPath"), comfyPath);
    return invokePackage(QStringLiteral("packages.dependencies.audit"), request);
}

QJsonObject CompositionService::installRequirements(const QString& pythonPath,
    const QString& comfyPath, const QString& requirementsPath,
    const QJsonObject& options) const
{
    QJsonObject request = packageRequest(options);
    request.insert(QStringLiteral("pythonPath"), pythonPath);
    request.insert(QStringLiteral("requirementsPath"), requirementsPath);
    if (!request.contains(QStringLiteral("workingDirectory"))) {
        request.insert(QStringLiteral("workingDirectory"), comfyPath);
    }
    return invokePackage(QStringLiteral("packages.installRequirements"), request);
}

QStringList compositionOperations()
{
    return CompositionService{}.operations();
}

QJsonObject compositionInvoke(const QString& operation, const QJsonObject& request)
{
    return CompositionService{}.invoke(operation, request);
}

} // namespace cj::repositories
