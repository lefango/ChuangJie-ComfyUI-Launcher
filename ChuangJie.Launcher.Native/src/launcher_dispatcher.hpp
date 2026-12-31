#pragma once

#include <QJsonObject>

#include <memory>

namespace cj::native::detail {

class LauncherDispatcher final
{
public:
    LauncherDispatcher();
    ~LauncherDispatcher();

    LauncherDispatcher(const LauncherDispatcher&) = delete;
    LauncherDispatcher& operator=(const LauncherDispatcher&) = delete;

    [[nodiscard]] QJsonObject invoke(const QJsonObject& request);
    [[nodiscard]] QJsonObject pollEvent();
    void shutdown();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace cj::native::detail
