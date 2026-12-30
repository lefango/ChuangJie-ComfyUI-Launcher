#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

namespace cj::environment::detail {

QJsonObject errorResponse(const QString& code, const QString& message);
QJsonObject okResponse();

QJsonValue field(const QJsonObject& object, const QString& name, bool* duplicate = nullptr);
QString stringField(const QJsonObject& object, const QString& name, const QString& fallback = {});
bool boolField(const QJsonObject& object, const QString& name, bool fallback = false);
int intField(const QJsonObject& object, const QString& name, int fallback = 0);

bool readRequiredString(const QJsonObject& object, const QString& name, QString* output,
                        QString* error, bool allowEmpty = false);
bool readOptionalString(const QJsonObject& object, const QString& name, QString* output,
                        QString* error);
bool readOptionalBool(const QJsonObject& object, const QString& name, bool* output,
                      QString* error);
bool readOptionalInt(const QJsonObject& object, const QString& name, int* output,
                     QString* error);

QString cleanAbsolutePath(const QString& path);
bool requireAbsolutePath(const QString& path, const QString& fieldName, QString* error);
bool samePath(const QString& left, const QString& right);
QString pathKey(const QString& path);

QJsonObject launchDefaults();
QJsonObject canonicalLaunch(const QJsonObject& source);
QJsonObject canonicalProfile(const QJsonObject& source);
QJsonObject mergeProfile(const QJsonObject& existing, const QJsonObject& update);

QJsonObject detectProfile(const QJsonObject& request, QString* errorCode, QString* errorMessage);
QJsonObject importDrawThingPreference(const QString& rootPath, const QString& comfyPath,
                                      QJsonObject* profile, bool* imported,
                                      QString* errorCode, QString* errorMessage);

QJsonArray profileArray(const QJsonObject& settings);
QJsonObject findProfile(const QJsonObject& settings, const QString& profileId);
int findProfileIndex(const QJsonObject& settings, const QString& profileId);
int nextAvailablePort(const QJsonObject& settings, const QString& exceptProfileId = {});
void ensureUniquePort(QJsonObject* profile, const QJsonObject& settings,
                      const QString& exceptProfileId, bool* adjusted);

bool readObjectFile(const QString& path, QJsonObject* object, bool* exists,
                    QString* errorCode, QString* errorMessage);
bool writeJsonAtomic(const QString& path, const QJsonObject& object,
                     QString* errorCode, QString* errorMessage);

} // namespace cj::environment::detail
