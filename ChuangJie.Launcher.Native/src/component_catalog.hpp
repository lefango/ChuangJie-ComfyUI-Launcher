#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>

namespace cj::component_catalog {

using ProgressCallback = std::function<void(const QJsonObject&)>;
using CancelledCallback = std::function<bool()>;
using LogCallback = std::function<void(const QString&)>;

QStringList operations();

// Real read-only detection of the selected Python environment, Git, NVIDIA
// driver/GPU compute capabilities and optional system CUDA Toolkit. The
// response contains the complete ComponentDetection-shaped JSON object:
// ok, pythonPath, pythonVersion, basePythonPath, pythonTag, platform, isVenv,
// torchVersion, torchVisionVersion, torchAudioVersion, cudaRuntime,
// cudaAvailable, packages[], gitPath, gitVersion, driverVersion, driverCuda,
// gpuNames[], gpuComputeCapabilities[], caps[], toolkitVersion, warnings[].
// Request fields: pythonPath, comfyPath (optional), gitPath (optional),
// timeoutMs (optional).
QJsonObject detect(
    const QJsonObject& request,
    ProgressCallback progress = {},
    CancelledCallback cancelled = {},
    LogCallback log = {});

// Builds a verified, installable option list for one component. Supported
// components are python, torch (pytorch/cuda aliases) and git. Options are
// Windows x64 only, filtered by the supplied ComponentDetection JSON, and
// include only real official releases with trusted checksums.
// Returns ok=true, component, hasCatalog, options[]; failures return ok=false
// with code/message so callers can preserve a previous persistent cache.
// Request fields: component, detection, network (optional), timeoutMs
// (optional), catalog (optional bootstrap.catalog fallback object).
QJsonObject options(
    const QJsonObject& request,
    ProgressCallback progress = {},
    CancelledCallback cancelled = {},
    LogCallback log = {});

QJsonObject options(
    const QString& component,
    const QJsonObject& detection,
    const QJsonObject& request = {},
    ProgressCallback progress = {},
    CancelledCallback cancelled = {},
    LogCallback log = {});

// Selects an option by id (or version) from a previously returned options
// list and produces the real execution plan for the dispatcher. The returned
// object has ok=true, component, option, stageRequest (packages.tools.stage
// for python/git), and either:
//   - python/git: candidateChange {action, expectedVersion} and the staged
//     tool path contract (candidate.prepare expects profile.pythonPath or
//     change.gitPath to be updated by the caller after staging); or
//   - torch: candidateRequest {change {action:"torch", packages, indexUrl,
//     expectedCuda, requireCuda}} for packages.candidate.prepare.
// Legacy component=packages requests are accepted and normalized to
// change {action, packages/requirementsPath}; unknown ids are rejected.
QJsonObject installRequest(
    const QJsonObject& request,
    ProgressCallback progress = {},
    CancelledCallback cancelled = {},
    LogCallback log = {});

} // namespace cj::component_catalog
