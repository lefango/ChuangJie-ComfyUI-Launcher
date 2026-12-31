#include "cj/business/route/business_router.hpp"

#include "cj/native/business_route.hpp"

#include <QJsonObject>
#include <QStringList>

namespace cj::business::route {

BusinessRouter& routerInstance()
{
    static BusinessRouter router;
    return router;
}

QStringList routeCommands()
{
    return {
        QStringLiteral("lora.request"),
        QStringLiteral("models.move"),
        QStringLiteral("materials.request"),
        QStringLiteral("output.request"),
        QStringLiteral("ai.configs.get"),
        QStringLiteral("ai.configs.save"),
        QStringLiteral("ai.models.list"),
        QStringLiteral("ai.config.test"),
        QStringLiteral("ai.chat"),
        QStringLiteral("ai.agents.list"),
        QStringLiteral("ai.agents.get"),
        QStringLiteral("ai.agents.save"),
        QStringLiteral("ai.agents.delete"),
        QStringLiteral("ai.agents.message"),
        QStringLiteral("ai.agents.importLocalStorage"),
        QStringLiteral("ai.agents.exportLocalStorage"),
        QStringLiteral("ai.templates.list"),
        QStringLiteral("ai.templates.save"),
        QStringLiteral("ai.templates.delete"),
        QStringLiteral("tela.status"),
        QStringLiteral("tela.models"),
        QStringLiteral("tela.assets"),
        QStringLiteral("tela.render"),
        QStringLiteral("tela.cancel"),
        QStringLiteral("tela.checkUpdates"),
        QStringLiteral("tela.installVersion"),
        QStringLiteral("tela.importAsset"),
        QStringLiteral("tela.favoriteOutput"),
        QStringLiteral("shares.request"),
        QStringLiteral("extensions.refresh"),
        QStringLiteral("extensions.open"),
        QStringLiteral("extensions.execute"),
        QStringLiteral("extensions.cancel"),
    };
}

QJsonObject dispatchRoute(const cj::native::BusinessContext& context)
{
    return routerInstance().dispatch(context);
}

void cancelRoute()
{
    routerInstance().cancelAll();
}

void shutdownRoute()
{
    routerInstance().shutdown();
}

} // namespace cj::business::route

namespace cj::native {

const BusinessRouteApi& businessRouteApi()
{
    static const BusinessRouteApi api{
        &cj::business::route::routeCommands,
        &cj::business::route::dispatchRoute,
        &cj::business::route::cancelRoute,
        &cj::business::route::shutdownRoute,
    };
    return api;
}

} // namespace cj::native
