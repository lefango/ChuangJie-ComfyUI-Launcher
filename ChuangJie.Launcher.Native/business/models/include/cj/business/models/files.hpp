#pragma once

#include "cj/business/models/bridge.hpp"

#include <QString>
#include <QStringList>
#include <QVector>

namespace cj::business::models {

namespace shared {

QString modsRoot(const QString& installationRoot);
QString configPath(const QString& installationRoot);
QStringList allFolderNames();
QStringList scopeRoots(const QString& installationRoot, LibraryScope scope);
QStringList extraModelPathArguments(const QString& installationRoot);
bool ensure(const QString& installationRoot, QString* error = nullptr);

} // namespace shared

struct FileMoveOutcome {
    QString source;
    QString destination;
    bool moved = false;
    QString error;
};

struct FileMoveBatch {
    QVector<FileMoveOutcome> outcomes;
    int moved = 0;
};

class ModelFileMover final {
public:
    FileMoveBatch moveFiles(const QString& installationRoot,
        LibraryScope scope,
        const QStringList& categoryParts,
        const QStringList& files) const;
};

} // namespace cj::business::models
