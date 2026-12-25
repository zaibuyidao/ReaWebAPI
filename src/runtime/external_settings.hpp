#pragma once
#include "core/core.hpp"

// Shared token source used by WebViews, JSFX, diagnostics and native handles.
namespace reaweb {
std::string external_token();
struct ExternalSettings;
}
#ifdef REAWEB_EXTERNAL_CLIENTS
#include "external_clients/settings.hpp"
#endif
