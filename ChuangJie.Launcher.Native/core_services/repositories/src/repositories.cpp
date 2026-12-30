#include "cj/core/repositories.hpp"

#include "kernel_service.hpp"
#include "plugin_service.hpp"
#include "repository_internal.hpp"

#include <utility>

namespace cj::repositories {
namespace {

QStringList declaredOperations()
{
    return {
        QStringLiteral("git.validateRepository"),
        QStringLiteral("git.status"),
        QStringLiteral("git.history"),
        QStringLiteral("git.references"),
        QStringLiteral("git.branches"),
        QStringLiteral("git.fetch"),
        QStringLiteral("git.update"),
        QStringLiteral("git.updateDefault"),
        QStringLiteral("git.fastForward"),
        QStringLiteral("git.checkout"),
        QStringLiteral("git.switchBranch"),
        QStringLiteral("plugins.list"),
        QStringLiteral("plugins.refresh"),
        QStringLiteral("plugins.refreshList"),
        QStringLiteral("plugins.install"),
        QStringLiteral("plugins.enable"),
        QStringLiteral("plugins.disable"),
        QStringLiteral("plugins.setEnabled"),
        QStringLiteral("plugins.versions"),
        QStringLiteral("plugins.switch"),
        QStringLiteral("plugins.update"),
        QStringLiteral("plugins.updateAll"),
        QStringLiteral("plugins.checkUpdates"),
        QStringLiteral("plugins.applyUpdates"),
        QStringLiteral("plugins.ensureRequired"),
        QStringLiteral("plugins.uninstall"),
        QStringLiteral("plugins.loadCache"),
        QStringLiteral("plugins.saveCache"),
        QStringLiteral("kernel.list"),
        QStringLiteral("kernel.loadCached"),
        QStringLiteral("kernel.refresh"),
        QStringLiteral("kernel.refreshCheckout"),
        QStringLiteral("kernel.switch"),
        QStringLiteral("kernel.install"),
        QStringLiteral("kernel.installFirst"),
    };
}

QJsonObject dispatch(const RepositoryHooks& hooks, const QString& operation, const QJsonObject& request)
{
    if (operation.startsWith(QStringLiteral("git."))) {
        return detail::gitDispatch(hooks, operation, request);
    }
    if (operation.startsWith(QStringLiteral("plugins."))) {
        return detail::pluginDispatch(hooks, operation, request);
    }
    if (operation.startsWith(QStringLiteral("kernel."))) {
        return detail::kernelDispatch(hooks, operation, request);
    }
    return detail::failure(QStringLiteral("invalid_operation"), QStringLiteral("unsupported operation"));
}

} // namespace

RepositoryService::RepositoryService(RepositoryHooks hooks)
    : hooks_(std::move(hooks))
{
    if (!hooks_.processRunner) {
        hooks_.processRunner = detail::defaultProcessRunner();
    }
}

QStringList RepositoryService::operations() const
{
    return operationNames();
}

QJsonObject RepositoryService::invoke(const QString& operation, const QJsonObject& request) const
{
    if (operation.trimmed().isEmpty()) {
        return detail::failure(QStringLiteral("invalid_operation"), QStringLiteral("operation must not be empty"));
    }
    if (!operationNames().contains(operation)) {
        return detail::failure(QStringLiteral("invalid_operation"), QStringLiteral("unsupported operation"));
    }
    try {
        RepositoryHooks hooks = hooks_;
        hooks.operationId = detail::optionalString(request, QStringLiteral("operationId"), hooks.operationId);
        return dispatch(hooks, operation, request);
    } catch (const RepositoryError& error) {
        return detail::failure(error.code(), QString::fromUtf8(error.what()));
    } catch (const std::exception& error) {
        return detail::failure(QStringLiteral("internal_error"), QString::fromUtf8(error.what()));
    }
}

QStringList RepositoryService::operationNames()
{
    QStringList names = declaredOperations();
    names.removeDuplicates();
    names.sort(Qt::CaseSensitive);
    return names;
}

QStringList operations()
{
    return RepositoryService::operationNames();
}

QJsonObject invoke(const QString& operation, const QJsonObject& request)
{
    return RepositoryService{}.invoke(operation, request);
}

} // namespace cj::repositories
