#pragma once
#include "core/network/ProxySettings.h"

#include <QString>

namespace finterm::services::network {

/// Switch finterm to `config` (Settings › Network › Apply): keep it for the
/// next launch, use it for this process's requests from now on, and restart
/// the Python data service — it took its proxy when it started. Scripts
/// already running finish as they started. Returns what is in use, as
/// proxy::apply() describes it.
QString switch_proxy(const proxy::Config& config);

} // namespace finterm::services::network
