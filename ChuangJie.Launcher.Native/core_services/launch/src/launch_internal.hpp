#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>

namespace cj::launch_control::detail {

QJsonObject errorResponse(const QString& code, const QString& message);
QJsonObject okResponse();

QJsonValue field(const QJsonObject& object, const QString& name, bool* duplicate = nullptr);
bool readString(const QJsonObject& object, const QString& name, QString* output,
                bool required = false, QString* error = nullptr);
bool readOptionalString(const QJsonObject& object, const QString& name, QString* output,
                        QString* error = nullptr);
bool readOptionalInt(const QJsonObject& object, const QString& name, int* output,
                     QString* error = nullptr);
bool readOptionalBool(const QJsonObject& object, const QString& name, bool* output,
                      QString* error = nullptr);
QString stringField(const QJsonObject& object, const QString& name,
                    const QString& fallback = {});
bool boolField(const QJsonObject& object, const QString& name, bool fallback = false);
int intField(const QJsonObject& object, const QString& name, int fallback = 0);

QJsonObject buildPlan(const QJsonObject& request, bool prepareFiles);
QJsonObject readProfile(const QJsonObject& request);
bool profileFromSettings(const QJsonObject& request, QJsonObject* profile, QJsonObject* error);
bool isHighLevelRequest(const QJsonObject& request);
bool looksLikeMissingSageAttention(const QString& output);
QString outputTail(const QString& output, int maxLines = 24, int maxChars = 6000);

namespace paths {
QString cleanAbsolute(const QString& path);
QString samePathKey(const QString& path);
bool samePath(const QString& left, const QString& right);
bool isWithin(const QString& child, const QString& parent);
}

} // namespace cj::launch_control::detail
