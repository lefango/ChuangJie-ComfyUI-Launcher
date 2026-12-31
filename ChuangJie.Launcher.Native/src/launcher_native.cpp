#include "chuangjie_launcher_native.h"

#include "launcher_dispatcher.hpp"

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QString>

#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>

namespace {

constexpr std::uint32_t kAbiVersion = 1;

QJsonObject errorResponse(const QString& code, const QString& message)
{
    return QJsonObject{
        {QStringLiteral("ok"), false},
        {QStringLiteral("code"), code},
        {QStringLiteral("message"), message},
    };
}

std::mutex& dispatcherMutex()
{
    static std::mutex mutex;
    return mutex;
}

std::unique_ptr<cj::native::detail::LauncherDispatcher>& dispatcher()
{
    static std::unique_ptr<cj::native::detail::LauncherDispatcher> instance;
    return instance;
}

cj::native::detail::LauncherDispatcher& sharedDispatcher()
{
    std::lock_guard lock(dispatcherMutex());
    auto& instance = dispatcher();
    if (!instance) {
        instance = std::make_unique<cj::native::detail::LauncherDispatcher>();
    }
    return *instance;
}

QJsonObject parseRequest(const char* request)
{
    if (request == nullptr) {
        return errorResponse(
            QStringLiteral("invalid_request"),
            QStringLiteral("request must be a UTF-8 JSON object"));
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(QByteArray(request), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return errorResponse(
            QStringLiteral("invalid_request"),
            QStringLiteral("request must be a UTF-8 JSON object"));
    }
    return document.object();
}

void* allocateJson(const QJsonObject& object, std::size_t* responseSize)
{
    const QByteArray bytes =
        QJsonDocument(object).toJson(QJsonDocument::Compact);
    void* memory = std::malloc(static_cast<std::size_t>(bytes.size()) + 1U);
    if (memory == nullptr) {
        if (responseSize != nullptr) {
            *responseSize = 0;
        }
        return nullptr;
    }
    std::memcpy(memory, bytes.constData(), static_cast<std::size_t>(bytes.size()));
    static_cast<char*>(memory)[bytes.size()] = '\0';
    if (responseSize != nullptr) {
        *responseSize = static_cast<std::size_t>(bytes.size());
    }
    return memory;
}

} // namespace

extern "C" {

std::uint32_t CJ_LAUNCHER_NATIVE_CALL cj_launcher_abi_version()
{
    return kAbiVersion;
}

void* CJ_LAUNCHER_NATIVE_CALL cj_launcher_invoke(
    const char* request,
    std::size_t* responseSize)
{
    if (responseSize != nullptr) {
        *responseSize = 0;
    }
    try {
        const QJsonObject parsed = parseRequest(request);
        if (!parsed.value(QStringLiteral("ok")).toBool(true)) {
            return allocateJson(parsed, responseSize);
        }
        return allocateJson(sharedDispatcher().invoke(parsed), responseSize);
    } catch (const std::exception& error) {
        return allocateJson(
            errorResponse(
                QStringLiteral("internal_error"),
                QStringLiteral("Native request failed: ") + QString::fromUtf8(error.what())),
            responseSize);
    } catch (...) {
        return allocateJson(
            errorResponse(
                QStringLiteral("internal_error"),
                QStringLiteral("Native request failed")),
            responseSize);
    }
}

void* CJ_LAUNCHER_NATIVE_CALL cj_launcher_poll_event(std::size_t* responseSize)
{
    if (responseSize != nullptr) {
        *responseSize = 0;
    }
    try {
        const QJsonObject event = sharedDispatcher().pollEvent();
        if (event.isEmpty()) {
            return nullptr;
        }
        return allocateJson(event, responseSize);
    } catch (...) {
        return nullptr;
    }
}

void CJ_LAUNCHER_NATIVE_CALL cj_launcher_shutdown()
{
    try {
        std::lock_guard lock(dispatcherMutex());
        auto& instance = dispatcher();
        if (instance) {
            instance->shutdown();
            instance.reset();
        }
    } catch (...) {
    }
}

void CJ_LAUNCHER_NATIVE_CALL cj_launcher_free(void* pointer)
{
    std::free(pointer);
}

} // extern "C"
