// skill_store::vendor_diff_process — apart from SkillStore.cpp, which the
// skill-store test links on its own: this one needs the Python runner.
#include "python/PythonRunner.h"
#include "services/agents/SkillStore.h"

#include <QFileInfo>
#include <QProcess>

namespace finterm::services::skill_store {

QProcess* vendor_diff_process(const QString& upstream, QObject* parent, QString& error) {
    auto& runner = python::PythonRunner::instance();
    const QString script = runner.scripts_dir() + QStringLiteral("/agents/ci/vendor_skills_diff.py");
    if (!QFileInfo::exists(script)) {
        error = QStringLiteral("vendor_skills_diff.py not found in scripts/agents/ci/");
        return nullptr;
    }
    const QString python = runner.python_path();
    if (python.isEmpty()) {
        error = QStringLiteral("Python isn't set up yet (Settings › Python Env)");
        return nullptr;
    }
    auto* proc = new QProcess(parent);
    proc->setProgram(python);
    proc->setWorkingDirectory(python::PythonRunner::work_dir());
    proc->setArguments({script, "--upstream", upstream, "--local", shipped_root(), "--overlay", user_root(), "--json"});
    return proc;
}

} // namespace finterm::services::skill_store
