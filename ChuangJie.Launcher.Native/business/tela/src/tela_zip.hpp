#pragma once

#include "cj/business/tela/tela_service.hpp"

namespace cj::tela::detail {

TelaError extractZipArchive(const QString& archive, const QString& target,
    TelaCancelled cancelled);

} // namespace cj::tela::detail
