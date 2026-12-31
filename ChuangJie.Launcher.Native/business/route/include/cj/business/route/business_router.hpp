#pragma once

#include "cj/native/business_route.hpp"

#include <QJsonObject>
#include <QString>

#include <memory>

namespace cj::business::route {

// Owns the business services used by the Native ABI dispatcher. The same
// instance may be called from several Native worker threads. Long-running Qt
// based work (AI, Tela, sharing, extensions) is serialized on dedicated
// threads that provide a Qt event loop.
class BusinessRouter final {
public:
    BusinessRouter();
    ~BusinessRouter();

    BusinessRouter(const BusinessRouter&) = delete;
    BusinessRouter& operator=(const BusinessRouter&) = delete;

    QJsonObject dispatch(const cj::native::BusinessContext& context);
    void cancelAll();
    void shutdown();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cj::business::route
