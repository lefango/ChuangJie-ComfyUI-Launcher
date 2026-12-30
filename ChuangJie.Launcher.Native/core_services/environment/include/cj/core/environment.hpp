#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>

namespace cj::environment {

constexpr int kAbiVersion = 1;
constexpr int kSnapshotVersion = 1;

using ProgressCallback = std::function<void(const QJsonObject&)>;
using CancelledCallback = std::function<bool()>;

struct WorkflowContext {
    QString action;
    QString workflowId;
    QString ownershipToken;
    QString operationId;
    QJsonObject request;
    ProgressCallback progress;
    CancelledCallback cancelled;
};

using WorkflowExecutor = std::function<QJsonObject(const WorkflowContext&)>;

QStringList operations();
QJsonObject capabilities();
QJsonObject invoke(
    const QString& operation,
    const QJsonObject& request,
    ProgressCallback progress = {},
    CancelledCallback cancelled = {},
    WorkflowExecutor executor = {});
QJsonObject invoke(
    const QJsonObject& request,
    ProgressCallback progress = {},
    CancelledCallback cancelled = {});

// Supply profiles from the verified package candidate while holding the host launch guard.
QJsonObject commitComponentProfile(const QJsonObject& request, const QJsonObject& original,
    const QJsonObject& prepared, CancelledCallback cancelled = {});
void setWorkflowExecutor(WorkflowExecutor executor);
void clearWorkflowExecutor();

} // namespace cj::environment
