#include "mirror_tests.hpp"
#include "network_transport.hpp"

#include <QJsonArray>
#include <QThreadPool>

#include <vector>

namespace cj::native {
namespace {

using cj::network::MirrorRouter;

QJsonObject failure(const QString& code, const QString& message)
{
    return {{QStringLiteral("ok"), false}, {QStringLiteral("code"), code},
            {QStringLiteral("message"), message}};
}

struct Probe {
    QString channel;
    cj::network::Source source;
    std::optional<qint64> latency;
};

} // namespace

QJsonObject testMirrors(const QJsonObject& payload, const QJsonObject& network,
                        const std::shared_ptr<std::atomic_bool>& cancelled)
{
    static const QStringList channels{
        QStringLiteral("git"), QStringLiteral("files"), QStringLiteral("python"),
        QStringLiteral("pip"), QStringLiteral("torch"), QStringLiteral("cuda"),
        QStringLiteral("models"), QStringLiteral("kernel"), QStringLiteral("plugins"),
        QStringLiteral("launcher")};
    QStringList requested;
    if (payload.contains(QStringLiteral("ids"))) {
        const auto ids = payload.value(QStringLiteral("ids")).toArray();
        if (ids.isEmpty() || ids.size() > 16)
            return failure(QStringLiteral("invalid_payload"), QStringLiteral("请选择要测试的镜像通道。"));
        for (const auto& entry : ids) {
            const auto id = entry.toString();
            if (!channels.contains(id))
                return failure(QStringLiteral("invalid_payload"), QStringLiteral("未知镜像通道。"));
            if (!requested.contains(id)) requested.append(id);
        }
    } else {
        requested = channels;
    }

    QNetworkProxy proxy;
    QString error;
    const auto address = network.value(QStringLiteral("ProxyAddress")).toString(
        network.value(QStringLiteral("proxyAddress")).toString());
    if (!MirrorRouter::parseProxy(address, &proxy, &error))
        return failure(QStringLiteral("invalid_proxy"), error);

    const auto choices = MirrorRouter::configuredChoices(network);
    std::vector<Probe> probes;
    for (const QString& channel : requested) {
        const auto sources = MirrorRouter::sources(channel, choices.value(channel).toString());
        for (const auto& source : sources)
            probes.push_back({channel, source, std::nullopt});
    }

    // Keep the original launcher's six concurrent probes. Each worker owns a
    // distinct output slot, so slow requests cannot reorder the displayed list.
    const auto stopped = [cancelled] { return cancelled && cancelled->load(); };
    QThreadPool workers;
    workers.setMaxThreadCount(6);
    for (auto& probe : probes) {
        workers.start([&probe, proxy, stopped] {
            if (stopped()) return;
            probe.latency = MirrorRouter::probe(probe.channel, probe.source, {}, proxy,
                                                std::chrono::seconds(6), stopped).latencyMs;
        });
    }
    workers.waitForDone();
    if (stopped())
        return failure(QStringLiteral("cancelled"), QStringLiteral("镜像测试已取消。"));

    QJsonArray samples;
    int reachable = 0;
    for (const QString& channel : requested) {
        QJsonArray values;
        for (const auto& probe : probes) {
            if (probe.channel != channel) continue;
            if (probe.latency) ++reachable;
            values.append(QJsonObject{{QStringLiteral("key"), probe.source.key},
                {QStringLiteral("ms"), probe.latency ? QJsonValue(*probe.latency) : QJsonValue(QJsonValue::Null)}});
        }
        samples.append(QJsonObject{{QStringLiteral("id"), channel}, {QStringLiteral("values"), values}});
    }
    return {{QStringLiteral("type"), QStringLiteral("mirrorResults")},
            {QStringLiteral("ok"), true}, {QStringLiteral("done"), true},
            {QStringLiteral("samples"), samples},
            {QStringLiteral("message"), QStringLiteral("镜像测试完成，%1 / %2 个源可用。")
                                            .arg(reachable).arg(probes.size())}};
}

} // namespace cj::native
