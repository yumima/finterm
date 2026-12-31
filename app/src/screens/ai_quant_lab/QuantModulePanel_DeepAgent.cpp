// src/screens/ai_quant_lab/QuantModulePanel_DeepAgent.cpp
// The Deep Agent module: Deep Analysis (one research task through deepagents/cli.py) and
// RD-Agent (autonomous factor / model research jobs, its log viewer and MCP server). finterm's
// own panel and service calls (AIQuantLabService run_deep_agent / rd_agent_*), not upstream's.
#include "screens/ai_quant_lab/QuantModulePanel.h"

#include "core/logging/Logger.h"
#include "screens/ai_quant_lab/QuantModulePanel_Styles.h"
#include "services/ai_quant_lab/AIQuantLabService.h"
#include "storage/repositories/LlmProfileRepository.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"

#include <QComboBox>
#include <QDesktopServices>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTextEdit>
#include <QUrl>
#include <QVBoxLayout>

#include <cmath>
#include <limits>

namespace finterm::screens {

using namespace finterm::screens::quant_styles;
using finterm::services::quant::AIQuantLabService;

namespace {

double jnum(const QJsonValue& v) {
    double d = std::numeric_limits<double>::quiet_NaN();
    if (v.isDouble()) {
        d = v.toDouble();
    } else if (v.isString()) {
        bool ok = false;
        const double p = v.toString().trimmed().toDouble(&ok);
        if (ok)
            d = p;
    }
    return std::isfinite(d) ? d : std::numeric_limits<double>::quiet_NaN();
}

/// Fixed-point text for a possibly-missing value; NaN -> placeholder ("—").
QString num_txt(double v, int dp, const QString& suffix = {}) {
    return std::isfinite(v) ? QString::number(v, 'f', dp) + suffix : ui::formatting::placeholder();
}

QString jnum_txt(const QJsonValue& v, int dp, const QString& suffix = {}) {
    return num_txt(jnum(v), dp, suffix);
}

/// String field; missing/empty -> placeholder.
QString jstr_txt(const QJsonValue& v) {
    const QString s = v.toString();
    return s.isEmpty() ? ui::formatting::placeholder() : s;
}

} // namespace

// ── LLM picker helpers ────────────────────────────────────────────────────────

QWidget* QuantModulePanel::build_llm_picker(QWidget* parent, QComboBox** out_combo) {
    auto* combo = new QComboBox(parent);
    combo->setStyleSheet(combo_ss());

    // First the model agents use by default, which needs no profile (a local
    // engine found at start has none); then the saved profiles.
    const QJsonObject def = AIQuantLabService::llm_config();
    if (!def.isEmpty())
        combo->addItem(QString("Default  [%1 / %2]").arg(def["llm_provider"].toString(), def["llm_model"].toString()),
                       QStringLiteral("default"));
    auto profiles_result = LlmProfileRepository::instance().list_profiles();
    if (profiles_result.is_ok()) {
        for (const auto& p : profiles_result.value()) {
            combo->addItem(QString("%1  [%2 / %3]").arg(p.name, p.provider, p.model_id), p.id);
        }
    }
    if (combo->count() == 0)
        combo->addItem("No LLM profiles — configure in Settings → AI Config", QVariant());

    // Pre-select the global default if present
    auto resolved = LlmProfileRepository::instance().resolve_for_context("ai_quant_lab");
    if (!resolved.profile_id.isEmpty()) {
        int idx = combo->findData(resolved.profile_id);
        if (idx >= 0)
            combo->setCurrentIndex(idx);
    }

    if (out_combo)
        *out_combo = combo;
    return build_input_row("LLM Profile", combo, parent);
}

QJsonObject QuantModulePanel::llm_config_from_combo(QComboBox* combo) const {
    if (!combo)
        return {};
    QString profile_id = combo->currentData().toString();
    if (profile_id.isEmpty())
        return {};

    return AIQuantLabService::llm_config(profile_id == QLatin1String("default") ? QString() : profile_id);
}

QWidget* QuantModulePanel::build_deep_agent_panel() {
    auto* w = new QWidget(this);
    auto* vl = new QVBoxLayout(w);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->setSpacing(0);

    // ── Shared LLM profile picker (used by both Deep Analysis and RD-Agent) ──
    QComboBox* llm_combo = nullptr;
    auto* llm_bar = new QWidget(w);
    llm_bar->setStyleSheet(
        QString("background:%1; border-bottom:1px solid %2;").arg(ui::colors::BG_RAISED(), ui::colors::BORDER_DIM()));
    auto* llm_bar_l = new QHBoxLayout(llm_bar);
    llm_bar_l->setContentsMargins(16, 8, 16, 8);
    llm_bar_l->setSpacing(0);
    llm_bar_l->addWidget(build_llm_picker(llm_bar, &llm_combo));
    vl->addWidget(llm_bar);

    auto* tabs = new QTabWidget(w);
    tabs->setStyleSheet(tab_ss(module_.color.name()));

    // ── Tab 1: LangGraph Deep Analysis ──────────────────────────────────────
    auto* da_w = new QWidget(tabs);
    auto* da_vl = new QVBoxLayout(da_w);
    da_vl->setContentsMargins(16, 16, 16, 16);
    da_vl->setSpacing(12);

    auto* desc =
        new QLabel("Multi-agent financial analysis powered by LangGraph. Delegates to specialist subagents "
                   "(research, data-analyst, trading, risk-analyzer, portfolio-optimizer, backtester, reporter).",
                   da_w);
    desc->setWordWrap(true);
    desc->setStyleSheet(QString("color:%1; font-size:%2px; font-family:%3;")
                            .arg(ui::colors::TEXT_SECONDARY())
                            .arg(ui::fonts::SMALL)
                            .arg(ui::fonts::DATA_FAMILY));
    da_vl->addWidget(desc);

    auto* task_edit = new QTextEdit(da_w);
    task_edit->setPlaceholderText("Describe your analysis task...\n"
                                  "e.g. \"Conduct a full investment analysis of NVDA: research fundamentals, "
                                  "assess risks, and give a buy/sell/hold recommendation with price target\"");
    task_edit->setFixedHeight(90);
    task_edit->setStyleSheet(QString("QTextEdit { background:%1; color:%2; border:1px solid %3;"
                                     "font-family:%4; font-size:%5px; padding:6px; }")
                                 .arg(ui::colors::BG_RAISED(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_MED())
                                 .arg(ui::fonts::DATA_FAMILY)
                                 .arg(ui::fonts::SMALL));
    da_vl->addWidget(build_input_row("Task", task_edit, da_w));

    auto* agent_type = new QComboBox(da_w);
    agent_type->addItems({"general", "research", "trading_strategy", "portfolio_management", "risk_assessment"});
    agent_type->setStyleSheet(combo_ss());
    combo_inputs_["agent_type"] = agent_type;
    da_vl->addWidget(build_input_row("Agent Type", agent_type, da_w));

    auto* thread_id = new QLineEdit(da_w);
    thread_id->setPlaceholderText("Optional — leave blank to auto-generate");
    thread_id->setStyleSheet(QString("QLineEdit { background:%1; color:%2; border:1px solid %3;"
                                     "font-family:%4; font-size:%5px; padding:6px 8px; }")
                                 .arg(ui::colors::BG_RAISED(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_MED())
                                 .arg(ui::fonts::DATA_FAMILY)
                                 .arg(ui::fonts::SMALL));
    text_inputs_["thread_id"] = thread_id;
    da_vl->addWidget(build_input_row("Thread ID", thread_id, da_w));

    auto* da_run = make_run_button("RUN DEEP ANALYSIS", da_w);
    connect(da_run, &QPushButton::clicked, this, [this, task_edit, agent_type, thread_id, llm_combo]() {
        auto task = task_edit->toPlainText().trimmed();
        if (task.isEmpty()) {
            display_error("Please enter an analysis task.");
            return;
        }
        auto cfg = llm_config_from_combo(llm_combo);
        if (cfg.isEmpty()) {
            display_error("Select an LLM profile before running.");
            return;
        }
        status_label_->setText("Running...");
        clear_results();
        QJsonObject params;
        params["task"] = task;
        params["agent_type"] = agent_type->currentText();
        params["config"] = cfg;
        auto tid = thread_id->text().trimmed();
        if (!tid.isEmpty())
            params["thread_id"] = tid;
        AIQuantLabService::instance().run_deep_agent(params);
    });
    da_vl->addWidget(da_run);

    agent_output_ = new QTextEdit(da_w);
    agent_output_->setReadOnly(true);
    agent_output_->setPlaceholderText("Analysis results will appear here...");
    agent_output_->setMinimumHeight(300);
    agent_output_->setStyleSheet(output_ss());
    da_vl->addWidget(agent_output_, 1);

    auto* rc = new QWidget(da_w);
    results_layout_ = new QVBoxLayout(rc);
    results_layout_->setContentsMargins(0, 0, 0, 0);
    results_layout_->setSpacing(0);
    da_vl->addWidget(rc);

    tabs->addTab(da_w, "Deep Analysis");

    // ── Tab 2: RD-Agent ─────────────────────────────────────────────────────
    tabs->addTab(build_rd_agent_tab(llm_combo), "RD-Agent");

    vl->addWidget(tabs, 1);
    return w;
}

// ═══════════════════════════════════════════════════════════════════════════════
// RD-AGENT TAB — Autonomous factor/model research (Microsoft RD-Agent)
// ═══════════════════════════════════════════════════════════════════════════════

QWidget* QuantModulePanel::build_rd_agent_tab(QComboBox* llm_combo) {
    auto* w = new QWidget(this);
    auto* vl = new QVBoxLayout(w);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->setSpacing(0);

    // shared styles

    auto* sub = new QTabWidget(w);
    sub->setStyleSheet(sub_tab_ss(module_.color.name()));

    // ── Status bar ───────────────────────────────────────────────────────────
    auto* status_bar = new QWidget(w);
    status_bar->setFixedHeight(28);
    status_bar->setStyleSheet(
        QString("background:%1; border-bottom:1px solid %2;").arg(ui::colors::BG_RAISED(), ui::colors::BORDER_DIM()));
    auto* sbl = new QHBoxLayout(status_bar);
    sbl->setContentsMargins(12, 0, 12, 0);
    sbl->setSpacing(8);
    auto* status_dot = new QLabel("●", status_bar);
    status_dot->setStyleSheet(QString("color:%1;").arg(ui::colors::TEXT_SECONDARY()));
    sbl->addWidget(status_dot);
    auto* status_txt = new QLabel("RD-Agent — press CHECK STATUS", status_bar);
    status_txt->setObjectName("rdStatusTxt");
    status_txt->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); // a long one must not widen the panel
    status_txt->setStyleSheet(QString("color:%1; font-size:%2px; font-family:%3;")
                                  .arg(ui::colors::TEXT_SECONDARY())
                                  .arg(ui::fonts::TINY)
                                  .arg(ui::fonts::DATA_FAMILY));
    sbl->addWidget(status_txt, 1);
    auto* check_btn = new QPushButton("CHECK STATUS", status_bar);
    check_btn->setCursor(Qt::PointingHandCursor);
    check_btn->setStyleSheet(QString("QPushButton { background:%6; border:1px solid %7; color:%1; "
                                     "font-family:%2; font-size:%3px; padding:2px 8px; border-radius:2px; }"
                                     "QPushButton:hover { background:%4; border-color:%5; }")
                                 .arg(ui::colors::TEXT_ACTION())
                                 .arg(ui::fonts::DATA_FAMILY)
                                 .arg(ui::fonts::TINY).arg(finterm::ui::colors::BG_ACTION_HOVER()).arg(finterm::ui::colors::TEXT_SECONDARY())
                                 .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION()));
    connect(check_btn, &QPushButton::clicked, this, [status_txt]() {
        status_txt->setText("Checking...");
        AIQuantLabService::instance().rd_agent_check_status();
    });
    sbl->addWidget(check_btn);

    auto* ui_btn = new QPushButton("OPEN LOG VIEWER", status_bar);
    ui_btn->setCursor(Qt::PointingHandCursor);
    ui_btn->setStyleSheet(QString("QPushButton { background:%6; border:1px solid %7; color:%3; "
                                  "font-family:%1; font-size:%2px; padding:2px 8px; border-radius:2px; }"
                                  "QPushButton:hover { background:%4; border-color:%5; }")
                              .arg(ui::fonts::DATA_FAMILY)
                              .arg(ui::fonts::TINY)
                              .arg(ui::colors::TEXT_ACTION()).arg(finterm::ui::colors::BG_ACTION_HOVER()).arg(finterm::ui::colors::TEXT_SECONDARY())
                              .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION()));
    connect(ui_btn, &QPushButton::clicked, this, [status_txt]() {
        status_txt->setText("Starting log viewer...");
        AIQuantLabService::instance().rd_agent_start_ui();
    });
    sbl->addWidget(ui_btn);

    auto* mcp_btn = new QPushButton("MCP TOOLS", status_bar);
    mcp_btn->setCursor(Qt::PointingHandCursor);
    mcp_btn->setCheckable(true);
    mcp_btn->setToolTip("Serve finterm's read-only tools to an MCP client on this computer");
    mcp_btn->setStyleSheet(QString("QPushButton { background:%8; border:1px solid %9; color:%5; "
                                   "font-family:%1; font-size:%2px; padding:2px 8px; border-radius:2px; }"
                                   "QPushButton:hover { background:%6; border-color:%7; }"
                                   "QPushButton:checked { background:%4; color:%3; border-color:%3; }")
                               .arg(ui::fonts::DATA_FAMILY)
                               .arg(ui::fonts::TINY)
                               .arg(module_.color.name())
                               .arg(ui::colors::ACCENT_BG(), ui::colors::TEXT_ACTION()).arg(finterm::ui::colors::BG_ACTION_HOVER()).arg(finterm::ui::colors::TEXT_SECONDARY())
                               .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION()));
    connect(mcp_btn, &QPushButton::toggled, this, [status_txt](bool checked) {
        status_txt->setText(checked ? "Starting MCP tool server..." : "Stopping MCP tool server...");
        if (checked)
            AIQuantLabService::instance().rd_agent_start_mcp_server();
        else
            AIQuantLabService::instance().rd_agent_stop_mcp_server();
    });
    // It may end by itself, or never start: the button says what is so.
    connect(&AIQuantLabService::instance(), &AIQuantLabService::service_stopped, mcp_btn,
            [mcp_btn, status_txt](const QString& command) {
                if (command != QLatin1String("start_mcp_server"))
                    return;
                const QSignalBlocker block(mcp_btn);
                mcp_btn->setChecked(false);
                status_txt->setText("MCP tool server stopped");
            });
    connect(&AIQuantLabService::instance(), &AIQuantLabService::result_ready, status_txt,
            [status_txt](const QString& module, const QString& command, const QJsonObject& o) {
                if (module == QLatin1String("deep_agent") && command == QLatin1String("start_mcp_server"))
                    status_txt->setText(QString("MCP tool server on port %1").arg(o["port"].toInt()));
            });
    sbl->addWidget(mcp_btn);
    vl->addWidget(status_bar);

    // ── Sub-tab 1: Factor Mining ─────────────────────────────────────────────
    auto* fm_w = new QWidget(sub);
    auto* fm_vl = new QVBoxLayout(fm_w);
    fm_vl->setContentsMargins(14, 14, 14, 14);
    fm_vl->setSpacing(10);

    auto* fm_desc = new QLabel("Microsoft's RD-Agent proposes, codes, backtests and judges factors, one iteration "
                               "after another. It works on China's CSI 300 (data it downloads), needs Docker, and runs "
                               "the code the model writes on this computer. Linux and macOS.",
                               fm_w);
    fm_desc->setWordWrap(true);
    fm_desc->setStyleSheet(QString("color:%1; font-size:%2px; font-family:%3;")
                               .arg(ui::colors::TEXT_SECONDARY())
                               .arg(ui::fonts::SMALL)
                               .arg(ui::fonts::DATA_FAMILY));
    fm_vl->addWidget(fm_desc);

    auto* fm_task = new QTextEdit(fm_w);
    fm_task->setPlaceholderText(
        "Describe the factor hypothesis...\ne.g. \"Discover momentum factors that hold up after costs\"");
    fm_task->setFixedHeight(70);
    fm_task->setStyleSheet(input_ss());
    fm_vl->addWidget(build_input_row("Task Description", fm_task, fm_w));

    auto* fm_iter = new QSpinBox(fm_w);
    fm_iter->setRange(1, 100);
    fm_iter->setValue(10);
    fm_iter->setStyleSheet(input_ss());
    fm_vl->addWidget(build_input_row("Max Iterations", fm_iter, fm_w));

    auto* fm_ic = make_double_spin(0.01, 0.50, 0.05, 3, "", fm_w);
    fm_vl->addWidget(build_input_row("Target IC", fm_ic, fm_w));

    auto* fm_run = make_run_button("START FACTOR MINING", fm_w);
    connect(fm_run, &QPushButton::clicked, this, [this, fm_task, fm_iter, fm_ic, status_txt, llm_combo]() {
        auto desc_text = fm_task->toPlainText().trimmed();
        if (desc_text.isEmpty()) {
            display_error("Enter a task description.");
            return;
        }
        auto cfg = llm_config_from_combo(llm_combo);
        if (cfg.isEmpty()) {
            display_error("Select an LLM profile before running.");
            return;
        }
        status_label_->setText("Starting...");
        status_txt->setText("Factor mining started...");
        QJsonObject params;
        params["task_description"] = desc_text;
        params["max_iterations"] = fm_iter->value();
        params["target_ic"] = fm_ic->value();
        params["config"] = cfg;
        AIQuantLabService::instance().rd_agent_start_factor_mining(params);
    });
    fm_vl->addWidget(fm_run);
    fm_vl->addStretch();
    sub->addTab(fm_w, "Factor Mining");

    // ── Sub-tab 2: Model Optimization ────────────────────────────────────────
    auto* mo_w = new QWidget(sub);
    auto* mo_vl = new QVBoxLayout(mo_w);
    mo_vl->setContentsMargins(14, 14, 14, 14);
    mo_vl->setSpacing(10);

    auto* mo_desc = new QLabel("RD-Agent designs, codes and backtests models, one iteration after another. The model "
                               "type and the aim go to it as your request. It works on China's CSI 300, needs Docker, "
                               "and runs the code the model writes on this computer. Linux and macOS.",
                               mo_w);
    mo_desc->setWordWrap(true);
    mo_desc->setStyleSheet(QString("color:%1; font-size:%2px; font-family:%3;")
                               .arg(ui::colors::TEXT_SECONDARY())
                               .arg(ui::fonts::SMALL)
                               .arg(ui::fonts::DATA_FAMILY));
    mo_vl->addWidget(mo_desc);

    auto* mo_model = new QComboBox(mo_w);
    mo_model->addItems({"lightgbm", "xgboost", "lstm", "gru", "transformer", "tcn"});
    mo_model->setStyleSheet(combo_ss());
    mo_vl->addWidget(build_input_row("Model Type", mo_model, mo_w));

    auto* mo_target = new QComboBox(mo_w);
    mo_target->addItems({"sharpe", "ic", "max_drawdown", "win_rate", "calmar_ratio"});
    mo_target->setStyleSheet(combo_ss());
    mo_vl->addWidget(build_input_row("Optimize For", mo_target, mo_w));

    auto* mo_iter = new QSpinBox(mo_w);
    mo_iter->setRange(1, 100);
    mo_iter->setValue(10);
    mo_iter->setStyleSheet(input_ss());
    mo_vl->addWidget(build_input_row("Max Iterations", mo_iter, mo_w));

    auto* mo_run = make_run_button("START MODEL OPTIMIZATION", mo_w);
    connect(mo_run, &QPushButton::clicked, this, [this, mo_model, mo_target, mo_iter, status_txt, llm_combo]() {
        auto cfg = llm_config_from_combo(llm_combo);
        if (cfg.isEmpty()) {
            display_error("Select an LLM profile before running.");
            return;
        }
        status_label_->setText("Starting...");
        status_txt->setText("Model optimization started...");
        QJsonObject params;
        params["model_type"] = mo_model->currentText();
        params["optimization_target"] = mo_target->currentText();
        params["max_iterations"] = mo_iter->value();
        params["config"] = cfg;
        AIQuantLabService::instance().rd_agent_start_model_optimization(params);
    });
    mo_vl->addWidget(mo_run);
    mo_vl->addStretch();
    sub->addTab(mo_w, "Model Optimization");

    // ── Sub-tab 3: Quant Research ─────────────────────────────────────────────
    auto* qr_w = new QWidget(sub);
    auto* qr_vl = new QVBoxLayout(qr_w);
    qr_vl->setContentsMargins(14, 14, 14, 14);
    qr_vl->setSpacing(10);

    auto* qr_desc = new QLabel("Factors and models together: RD-Agent chooses which to work on at each iteration. It "
                               "works on China's CSI 300, needs Docker, and runs the code the model writes on this "
                               "computer. Linux and macOS.",
                               qr_w);
    qr_desc->setWordWrap(true);
    qr_desc->setStyleSheet(QString("color:%1; font-size:%2px; font-family:%3;")
                               .arg(ui::colors::TEXT_SECONDARY())
                               .arg(ui::fonts::SMALL)
                               .arg(ui::fonts::DATA_FAMILY));
    qr_vl->addWidget(qr_desc);

    auto* qr_goal = new QTextEdit(qr_w);
    qr_goal->setPlaceholderText("Research goal...\ne.g. \"Combine value and momentum factors with a tree model\"");
    qr_goal->setFixedHeight(70);
    qr_goal->setStyleSheet(input_ss());
    qr_vl->addWidget(build_input_row("Research Goal", qr_goal, qr_w));

    auto* qr_iter = new QSpinBox(qr_w);
    qr_iter->setRange(1, 100);
    qr_iter->setValue(15);
    qr_iter->setStyleSheet(input_ss());
    qr_vl->addWidget(build_input_row("Max Iterations", qr_iter, qr_w));

    auto* qr_run = make_run_button("START QUANT RESEARCH", qr_w);
    connect(qr_run, &QPushButton::clicked, this, [this, qr_goal, qr_iter, status_txt, llm_combo]() {
        auto goal = qr_goal->toPlainText().trimmed();
        if (goal.isEmpty()) {
            display_error("Enter a research goal.");
            return;
        }
        auto cfg = llm_config_from_combo(llm_combo);
        if (cfg.isEmpty()) {
            display_error("Select an LLM profile before running.");
            return;
        }
        status_label_->setText("Starting...");
        status_txt->setText("Quant research started...");
        QJsonObject params;
        params["research_goal"] = goal;
        params["max_iterations"] = qr_iter->value();
        params["config"] = cfg;
        AIQuantLabService::instance().rd_agent_start_quant_research(params);
    });
    qr_vl->addWidget(qr_run);
    qr_vl->addStretch();
    sub->addTab(qr_w, "Quant Research");

    // ── Sub-tab 4: Task Monitor ───────────────────────────────────────────────
    auto* tm_w = new QWidget(sub);
    auto* tm_vl = new QVBoxLayout(tm_w);
    tm_vl->setContentsMargins(14, 14, 14, 14);
    tm_vl->setSpacing(8);

    // Toolbar: filter + buttons
    auto* tm_toolbar = new QWidget(tm_w);
    auto* tm_hl = new QHBoxLayout(tm_toolbar);
    tm_hl->setContentsMargins(0, 0, 0, 0);
    tm_hl->setSpacing(6);

    auto* filter_combo = new QComboBox(tm_toolbar);
    filter_combo->addItems({"All", "running", "completed", "stopped", "failed", "interrupted"});
    filter_combo->setFixedWidth(120);
    filter_combo->setStyleSheet(combo_ss());
    tm_hl->addWidget(filter_combo);

    auto* refresh_btn = new QPushButton("REFRESH", tm_toolbar);
    refresh_btn->setCursor(Qt::PointingHandCursor);
    refresh_btn->setStyleSheet(
        QString("QPushButton { background:%1; color:%2; border:none;"
                "font-family:%3; font-size:%4px; font-weight:700; padding:5px 12px; border-radius:2px; }"
                "QPushButton:hover { background:%5; }")
            .arg(module_.color.name())
            .arg(ui::colors::BG_BASE())
            .arg(ui::fonts::DATA_FAMILY)
            .arg(ui::fonts::TINY)
            .arg(module_.color.lighter(120).name()));
    tm_hl->addWidget(refresh_btn);

    auto* task_id_input = new QLineEdit(tm_toolbar);
    task_id_input->setPlaceholderText("Task ID...");
    task_id_input->setStyleSheet(input_ss());
    task_id_input->setFixedWidth(200);
    tm_hl->addWidget(task_id_input);

    auto* stop_btn = new QPushButton("STOP", tm_toolbar);
    stop_btn->setCursor(Qt::PointingHandCursor);
    stop_btn->setStyleSheet(
        QString("QPushButton { background:" + QString(ui::colors::NEGATIVE()) +
                "; color:" + QString(ui::colors::TEXT_PRIMARY()) +
                "; border:none;"
                "font-family:%1; font-size:%2px; font-weight:700; padding:5px 12px; border-radius:2px; }"
                "QPushButton:hover { background:" +
                QString(ui::colors::NEGATIVE()) + "; }")
            .arg(ui::fonts::DATA_FAMILY)
            .arg(ui::fonts::TINY));
    tm_hl->addWidget(stop_btn);

    auto* resume_btn = new QPushButton("RESUME", tm_toolbar);
    resume_btn->setCursor(Qt::PointingHandCursor);
    resume_btn->setStyleSheet(
        QString("QPushButton { background:transparent; color:" + QString(ui::colors::TEXT_ACTION()) +
                "; border:1px solid " + QString(ui::colors::BORDER_BRIGHT()) +
                ";"
                "font-family:%1; font-size:%2px; font-weight:700; padding:5px 12px; border-radius:2px; }"
                "QPushButton:hover { background:" +
                QString(ui::colors::BG_HOVER()) + "; }")
            .arg(ui::fonts::DATA_FAMILY)
            .arg(ui::fonts::TINY));
    tm_hl->addWidget(resume_btn);

    auto* factors_btn = new QPushButton("GET FACTORS", tm_toolbar);
    factors_btn->setCursor(Qt::PointingHandCursor);
    factors_btn->setStyleSheet(
        QString("QPushButton { background:%6; border:1px solid %7; color:%1; "
                "font-family:%2; font-size:%3px; font-weight:700; padding:5px 10px; border-radius:2px; }"
                "QPushButton:hover { background:%4; border-color:%5; }")
            .arg(ui::colors::TEXT_ACTION())
            .arg(ui::fonts::DATA_FAMILY)
            .arg(ui::fonts::TINY).arg(finterm::ui::colors::BG_ACTION_HOVER()).arg(finterm::ui::colors::TEXT_SECONDARY())
            .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION()));
    tm_hl->addWidget(factors_btn);
    tm_hl->addStretch();
    tm_vl->addWidget(tm_toolbar);

    // Task table
    rd_task_table_ = new QTableWidget(0, 6, tm_w);
    rd_task_table_->setHorizontalHeaderLabels({"Task ID", "Type", "Status", "Progress", "Best IC", "Elapsed"});
    rd_task_table_->horizontalHeader()->setStretchLastSection(true);
    rd_task_table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    rd_task_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    rd_task_table_->setAlternatingRowColors(true);
    rd_task_table_->setStyleSheet(table_ss());
    tm_vl->addWidget(rd_task_table_, 1);

    // Output area for factor results
    rd_agent_output_ = new QTextEdit(tm_w);
    rd_agent_output_->setReadOnly(true);
    rd_agent_output_->setPlaceholderText("Select a task and click GET FACTORS / GET MODEL to view results...");
    rd_agent_output_->setFixedHeight(160);
    rd_agent_output_->setStyleSheet(output_ss());
    tm_vl->addWidget(rd_agent_output_);

    // Wire toolbar buttons
    connect(refresh_btn, &QPushButton::clicked, this, [filter_combo]() {
        auto filter = filter_combo->currentText();
        AIQuantLabService::instance().rd_agent_list_tasks(filter == "All" ? QString{} : filter);
    });

    connect(stop_btn, &QPushButton::clicked, this, [this, task_id_input]() {
        auto tid = task_id_input->text().trimmed();
        if (tid.isEmpty() && rd_task_table_->currentRow() >= 0)
            tid = rd_task_table_->item(rd_task_table_->currentRow(), 0)->text();
        if (tid.isEmpty()) {
            display_error("Select or enter a task ID.");
            return;
        }
        AIQuantLabService::instance().rd_agent_stop_task(tid);
    });

    connect(resume_btn, &QPushButton::clicked, this, [this, task_id_input, llm_combo]() {
        auto tid = task_id_input->text().trimmed();
        if (tid.isEmpty() && rd_task_table_->currentRow() >= 0)
            tid = rd_task_table_->item(rd_task_table_->currentRow(), 0)->text();
        if (tid.isEmpty()) {
            display_error("Select or enter a task ID.");
            return;
        }
        AIQuantLabService::instance().rd_agent_resume_task(tid, llm_config_from_combo(llm_combo));
    });

    connect(factors_btn, &QPushButton::clicked, this, [this, task_id_input]() {
        auto tid = task_id_input->text().trimmed();
        if (tid.isEmpty() && rd_task_table_->currentRow() >= 0)
            tid = rd_task_table_->item(rd_task_table_->currentRow(), 0)->text();
        if (tid.isEmpty()) {
            display_error("Select or enter a task ID.");
            return;
        }
        AIQuantLabService::instance().rd_agent_get_discovered_factors(tid);
    });

    // Populate task_id_input on row click
    connect(rd_task_table_, &QTableWidget::currentCellChanged, this, [task_id_input, this](int row, int, int, int) {
        if (row >= 0 && rd_task_table_->item(row, 0))
            task_id_input->setText(rd_task_table_->item(row, 0)->text());
    });

    sub->addTab(tm_w, "Task Monitor");

    vl->addWidget(sub, 1);
    return w;
}

// ── Results ──────────────────────────────────────────────────────────────────
// The untagged replies of the Deep Agent module (on_result hands them here).
void QuantModulePanel::on_deep_agent_result(const QString& command, const QJsonObject& payload) {
    // ── LangGraph deep analysis result ───────────────────────────────────────
    if (command == "execute_task") {
        if (!payload["success"].toBool()) {
            display_error(payload["error"].toString("Unknown error"));
            return;
        }
        auto text = payload["result"].toString();
        if (text.isEmpty())
            text = QJsonDocument(payload).toJson(QJsonDocument::Indented);
        if (agent_output_)
            agent_output_->setPlainText(text);
        auto tid = payload["thread_id"].toString();
        status_label_->setText(tid.isEmpty() ? "Done" : QString("Done — thread: %1").arg(tid));
        return;
    }

    // ── RD-Agent: check_status ────────────────────────────────────────────────
    if (command == "check_status") {
        QStringList lacks;
        for (const auto& m : payload["missing"].toArray())
            lacks << m.toString();
        const QString text =
            payload["ready"].toBool() ? QStringLiteral("Ready") : QString("Not ready: %1").arg(lacks.join("; "));
        status_label_->setText(QString("rdagent %1").arg(payload["rdagent_version"].toString("not installed")));
        if (auto* t = findChild<QLabel*>("rdStatusTxt"))
            t->setText(text), t->setToolTip(text);
        if (rd_agent_output_)
            rd_agent_output_->setPlainText(text);
        return;
    }

    // ── RD-Agent: task started (factor_mining / model_optimization / quant_research) ──
    if (command == "start_factor_mining" || command == "start_model_optimization" ||
        command == "start_quant_research") {
        if (!payload["success"].toBool()) {
            display_error(payload["error"].toString("Unknown error"));
            return;
        }
        auto task_id = payload["task_id"].toString();
        status_label_->setText(QString("Task %1 started").arg(task_id));
        if (rd_agent_output_)
            rd_agent_output_->setPlainText(
                QString("Task started: %1\n\nUse Task Monitor → REFRESH to track progress.\nLog: %2")
                    .arg(task_id, payload["log"].toString()));
        if (auto* t = findChild<QLabel*>("rdStatusTxt"))
            t->setText(QString("%1 is running").arg(task_id));
        return;
    }

    // ── RD-Agent: list_tasks ──────────────────────────────────────────────────
    if (command == "list_tasks" && rd_task_table_) {
        auto tasks = payload["tasks"].toArray();
        rd_task_table_->setRowCount(0);
        for (const auto& t : tasks) {
            auto obj = t.toObject();
            int row = rd_task_table_->rowCount();
            rd_task_table_->insertRow(row);
            rd_task_table_->setItem(row, 0, new QTableWidgetItem(obj["task_id"].toString()));
            rd_task_table_->setItem(row, 1, new QTableWidgetItem(obj["type"].toString()));
            auto status_str = obj["status"].toString();
            auto* status_item = new QTableWidgetItem(status_str);
            if (status_str == "running")
                status_item->setForeground(QColor("" + QString(ui::colors::WARNING()) + ""));
            else if (status_str == "completed")
                status_item->setForeground(QColor("" + QString(ui::colors::POSITIVE()) + ""));
            else if (status_str == "failed" || status_str == "stopped" || status_str == "interrupted")
                status_item->setForeground(QColor("" + QString(ui::colors::NEGATIVE()) + ""));
            rd_task_table_->setItem(row, 2, status_item);
            rd_task_table_->setItem(row, 3, new QTableWidgetItem(num_txt(jnum(obj["progress"]) * 100, 0, "%")));
            auto ic = obj["best_ic"];
            rd_task_table_->setItem(row, 4, new QTableWidgetItem(jnum_txt(ic, 4)));
            rd_task_table_->setItem(row, 5, new QTableWidgetItem(obj["elapsed_time"].toString("-")));
        }
        status_label_->setText(QString("%1 task(s)").arg(tasks.size()));
        return;
    }

    // ── RD-Agent: get_task_status ─────────────────────────────────────────────
    if (command == "get_task_status") {
        if (!payload["success"].toBool()) {
            display_error(payload["error"].toString());
            return;
        }
        auto task_id = payload["task_id"].toString();
        const double progress = jnum(payload["progress"]) * 100;
        auto step = payload["current_step"].toString();
        auto ic = payload["best_ic"];
        status_label_->setText(QString("Task %1 — %2 — %3").arg(task_id).arg(num_txt(progress, 0, "%")).arg(step));
        if (rd_agent_output_) {
            rd_agent_output_->setPlainText(
                QString(
                    "Task ID:    %1\nStatus:     %2\nProgress:   %3\nStep:       %4\nBest IC:    %5\nElapsed:    %6")
                    .arg(task_id, payload["status"].toString())
                    .arg(num_txt(progress, 0, "%"))
                    .arg(step)
                    .arg(jnum_txt(ic, 4))
                    .arg(payload["elapsed_time"].toString("-")));
        }
        return;
    }

    // ── RD-Agent: get_discovered_factors ──────────────────────────────────────
    if (command == "get_discovered_factors" && rd_agent_output_) {
        if (!payload["success"].toBool()) {
            display_error(payload["error"].toString());
            return;
        }
        auto factors = payload["factors"].toArray();
        auto best_ic = payload["best_ic"];
        QString out =
            QString("Discovered Factors: %1  |  Best IC: %2\n\n").arg(factors.size()).arg(jnum_txt(best_ic, 4));
        int idx = 1;
        for (const auto& f : factors) {
            auto obj = f.toObject();
            out += QString("[%1] %2%3\n  Iteration %4's backtest — IC: %5  Information ratio: %6\n  %7\n\n")
                       .arg(idx++)
                       .arg(jstr_txt(obj["name"]), obj["accepted"].toBool() ? "" : "  (not kept)")
                       .arg(obj["iteration"].toInt())
                       .arg(jnum_txt(obj["ic"], 4))
                       .arg(jnum_txt(obj["information_ratio"], 3))
                       .arg(obj["description"].toString());
        }
        rd_agent_output_->setPlainText(out);
        status_label_->setText(QString("Found %1 factor(s)").arg(factors.size()));
        return;
    }

    // ── RD-Agent: get_optimized_model ─────────────────────────────────────────
    if (command == "get_optimized_model" && rd_agent_output_) {
        if (!payload["success"].toBool()) {
            display_error(payload["error"].toString());
            return;
        }
        auto models = payload["models"].toArray();
        QString out = QString("Optimized Models: %1\n\n").arg(models.size());
        int idx = 1;
        for (const auto& m : models) {
            auto obj = m.toObject();
            out += QString("[%1] %2%3\n  Iteration %4's backtest — IC: %5  Information ratio: %6\n  %7\n\n")
                       .arg(idx++)
                       .arg(jstr_txt(obj["name"]), obj["accepted"].toBool() ? "" : "  (not kept)")
                       .arg(obj["iteration"].toInt())
                       .arg(jnum_txt(obj["ic"], 4))
                       .arg(jnum_txt(obj["information_ratio"], 3))
                       .arg(obj["description"].toString());
        }
        rd_agent_output_->setPlainText(out);
        return;
    }

    // ── RD-Agent: stop_task / resume_task ────────────────────────────────────
    if (command == "stop_task" || command == "resume_task") {
        if (!payload["success"].toBool()) {
            display_error(payload["error"].toString("Unknown error"));
            return;
        }
        status_label_->setText(payload["message"].toString(command));
        if (rd_agent_output_)
            rd_agent_output_->setPlainText(payload["message"].toString());
        return;
    }

    // ── RD-Agent: start_ui ───────────────────────────────────────────────────
    if (command == "start_ui") {
        if (!payload["success"].toBool()) {
            display_error(payload["error"].toString("Unknown error"));
            return;
        }
        auto url = payload["url"].toString();
        if (!url.isEmpty()) {
            status_label_->setText(QString("Log viewer: %1").arg(url));
            QDesktopServices::openUrl(QUrl(url));
        }
        return;
    }

    // ── RD-Agent: start_mcp_server ────────────────────────────────────────────
    if (command == "start_mcp_server") {
        QStringList names;
        for (const auto& t : payload["tools"].toArray())
            names << t.toString();
        status_label_->setText(QString("MCP ready on port %1").arg(payload["port"].toInt()));
        if (rd_agent_output_)
            rd_agent_output_->setPlainText(
                QString(
                    "finterm's read-only tools, for an MCP client on this computer:\n\n  %1\n\nThe address is the "
                    "key: whoever has it can read what the tools read, your portfolios included. It changes at every "
                    "start.\n\nTools:\n  %2")
                    .arg(payload["url"].toString(), names.join("\n  ")));
        return;
    }

    // ── RD-Agent: mcp_status ─────────────────────────────────────────────────
    if (command == "mcp_status") {
        status_label_->setText(payload["running"].toBool() ? QString("MCP on port %1").arg(payload["port"].toInt())
                                                           : QStringLiteral("MCP server not running"));
        return;
    }

}

// A failure of a Deep Agent request: shown where the user is looking (either tab).
void QuantModulePanel::on_deep_agent_error(const QString& message) {
    display_error(message);
    if (agent_output_)
        agent_output_->setPlainText(message);
    if (auto* t = findChild<QLabel*>("rdStatusTxt")) { // the RD-Agent tab does not show the above
        t->setText(message);
        t->setToolTip(message);
    }
    if (rd_agent_output_)
        rd_agent_output_->setPlainText(message);
}

} // namespace finterm::screens
