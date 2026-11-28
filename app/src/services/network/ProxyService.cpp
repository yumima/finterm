#include "services/network/ProxyService.h"

#include "python/PythonWorker.h"

namespace finterm::services::network {

QString switch_proxy(const proxy::Config& config) {
    proxy::save(config);
    const QString in_use = proxy::apply(config);
    python::PythonWorker::instance().restart();
    return in_use;
}

} // namespace finterm::services::network
