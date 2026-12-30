#pragma once

#include "cj/core/repositories.hpp"

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>

namespace cj::repositories {

using PackageInvoker = std::function<QJsonObject(const QString& operation,
    const QJsonObject& request)>;

struct CompositionOptions {
    RepositoryHooks hooks;
    QJsonObject packageDefaults;
    PackageInvoker packageInvoker;
    std::function<void(const QJsonObject&)> progress;
};

// Synchronous composition boundary for repository operations and the packages
// dependency audit/install contract. The shared Native ABI dispatcher does not
// depend on this layer.
class CompositionService final {
public:
    explicit CompositionService(CompositionOptions options = {});

    [[nodiscard]] QStringList operations() const;
    [[nodiscard]] QJsonObject invoke(const QString& operation,
        const QJsonObject& request) const;

    // These two methods are explicit opt-in entry points for callers that want
    // real dependency checks or installation. Plugin installation itself keeps
    // the baseline behaviour of cloning code and reporting requirementsPath.
    [[nodiscard]] QJsonObject auditDependencies(const QString& pythonPath,
        const QString& comfyPath, const QJsonObject& options = {}) const;
    [[nodiscard]] QJsonObject installRequirements(const QString& pythonPath,
        const QString& comfyPath, const QString& requirementsPath,
        const QJsonObject& options = {}) const;

private:
    [[nodiscard]] QJsonObject invokePackage(const QString& operation,
        const QJsonObject& request) const;
    [[nodiscard]] QJsonObject packageRequest(const QJsonObject& overrides) const;
    [[nodiscard]] RepositoryHooks hooksFor(const QJsonObject& request) const;
    [[nodiscard]] QJsonObject commitComponent(const QJsonObject& request) const;
    [[nodiscard]] QJsonObject repairKernelDependencies(const QJsonObject& request,
        const std::function<void()>& validateCheckout) const;

    CompositionOptions options_;
};

QStringList compositionOperations();

QJsonObject compositionInvoke(const QString& operation, const QJsonObject& request);

} // namespace cj::repositories
