// src/screens/portfolio/PortfolioCommandBar.cpp
#include "screens/portfolio/PortfolioCommandBar.h"

#include "ui/theme/Theme.h"

#include <QApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QScrollArea>
#include <QStyle>
#include <QVBoxLayout>

namespace finterm::screens {

struct DetailBtnDef {
    const char* label;
    portfolio::DetailView view;
};

// Neutral tab pills — color is reserved for data, not navigation.
static const DetailBtnDef kDetailButtons[] = {
    {"SECTORS", portfolio::DetailView::AnalyticsSectors},
    {"PERF/RISK", portfolio::DetailView::PerfRisk},
    {"OPTIMIZE", portfolio::DetailView::Optimization},
    {"QUANTSTATS", portfolio::DetailView::QuantStats},
    {"REPORTS", portfolio::DetailView::ReportsPme},
    {"INDICES", portfolio::DetailView::Indices},
    {"RISK", portfolio::DetailView::RiskMgmt},
    {"PLANNING", portfolio::DetailView::Planning},
    {"ECONOMICS", portfolio::DetailView::Economics},
    {"FUTURES && EXT", portfolio::DetailView::FuturesExtHours},
};

PortfolioCommandBar::PortfolioCommandBar(QWidget* parent) : QWidget(parent) {
    build_ui();
}

void PortfolioCommandBar::build_ui() {
    setObjectName("portfolioCommandBar");
    setStyleSheet(QString("#portfolioCommandBar { background:%1; border-bottom:2px solid %2; }")
                      .arg(ui::colors::BG_SURFACE(), ui::colors::AMBER()));

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    // ── Row 1: identity + stats + refresh cluster ────────────────────────────
    row1_ = new QWidget(this);
    row1_->setFixedHeight(32);
    row1_->setObjectName("portfolioCmdRow1");
    row1_->setStyleSheet("#portfolioCmdRow1 { background:transparent; }");
    auto* row1_layout = new QHBoxLayout(row1_);
    row1_layout->setContentsMargins(8, 0, 8, 0);
    row1_layout->setSpacing(10);
    build_row1(row1_layout);
    outer->addWidget(row1_);

    // Thin divider between rows
    auto* divider = new QWidget(this);
    divider->setFixedHeight(1);
    divider->setStyleSheet(QString("background:%1;").arg(ui::colors::BORDER_DIM()));
    outer->addWidget(divider);

    // ── Row 2: trade actions + detail tabs + AI/Agent ────────────────────────
    row2_ = new QWidget(this);
    row2_->setFixedHeight(32);
    row2_->setObjectName("portfolioCmdRow2");
    row2_->setStyleSheet("#portfolioCmdRow2 { background:transparent; }");
    auto* row2_layout = new QHBoxLayout(row2_);
    row2_layout->setContentsMargins(8, 0, 8, 0);
    row2_layout->setSpacing(8);
    build_row2(row2_layout);
    outer->addWidget(row2_);

    // Initially hide secondary clusters until portfolios load
    stats_container_->hide();
    trade_cluster_->hide();
    tabs_container_->hide();
    tools_cluster_->hide();
}

// ── Row 1 ────────────────────────────────────────────────────────────────────

void PortfolioCommandBar::build_row1(QHBoxLayout* layout) {
    // Portfolio selector + inline stats (left-aligned)
    build_portfolio_selector();
    layout->addWidget(selector_btn_);

    // Inline stats cluster
    stats_container_ = new QWidget(this);
    stats_container_->setStyleSheet("background:transparent;");
    auto* stats_layout = new QHBoxLayout(stats_container_);
    stats_layout->setContentsMargins(0, 0, 0, 0);
    stats_layout->setSpacing(14);
    build_stats_cluster(stats_layout);
    layout->addWidget(stats_container_);

    layout->addStretch(1);

    // Refresh + interval (right-aligned). The icon used to be Unicode "\u21BB"
    // (CLOCKWISE TOP SEMICIRCLE ARROW) rendered as text \u2014 but on some systems
    // the default UI font lacks the glyph, so it appeared as a tiny dot/box.
    // Switching to the system's QStyle reload icon guarantees a recognizable
    // refresh symbol regardless of installed fonts.
    refresh_btn_ = new QPushButton;
    refresh_btn_->setIcon(style()->standardIcon(QStyle::SP_BrowserReload));
    refresh_btn_->setIconSize(QSize(14, 14));
    refresh_btn_->setFixedSize(24, 22);
    refresh_btn_->setCursor(Qt::PointingHandCursor);
    refresh_btn_->setToolTip("Refresh portfolio data");
    refresh_btn_->setObjectName("pfIconBtn");
    connect(refresh_btn_, &QPushButton::clicked, this, &PortfolioCommandBar::refresh_requested);
    layout->addWidget(refresh_btn_);

    interval_cb_ = new QComboBox;
    interval_cb_->setFixedHeight(22);
    interval_cb_->setToolTip("Auto-refresh interval");
    interval_cb_->addItem("1m", 60000);
    interval_cb_->addItem("5m", 300000);
    interval_cb_->addItem("10m", 600000);
    interval_cb_->addItem("30m", 1800000);
    interval_cb_->addItem("1h", 3600000);
    interval_cb_->addItem("3h", 10800000);
    interval_cb_->addItem("1d", 86400000);
    connect(interval_cb_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int idx) { emit refresh_interval_changed(interval_cb_->itemData(idx).toInt()); });
    layout->addWidget(interval_cb_);

    apply_row1_styles();
}

void PortfolioCommandBar::build_portfolio_selector() {
    selector_btn_ = new QPushButton("SELECT PORTFOLIO \u25BE");
    selector_btn_->setFixedHeight(24);
    selector_btn_->setMinimumWidth(180);
    selector_btn_->setMaximumWidth(260);
    selector_btn_->setCursor(Qt::PointingHandCursor);
    connect(selector_btn_, &QPushButton::clicked, this, &PortfolioCommandBar::toggle_dropdown);

    // Dropdown panel
    dropdown_ = new QWidget(this);
    dropdown_->setWindowFlags(Qt::Popup);
    dropdown_->setFixedWidth(280);

    auto* dd_layout = new QVBoxLayout(dropdown_);
    dd_layout->setContentsMargins(4, 4, 4, 4);
    dd_layout->setSpacing(2);

    search_edit_ = new QLineEdit;
    search_edit_->setPlaceholderText("Search portfolios...");
    search_edit_->setFixedHeight(26);
    dd_layout->addWidget(search_edit_);

    portfolio_list_ = new QListWidget;
    portfolio_list_->setFixedHeight(180);
    dd_layout->addWidget(portfolio_list_);

    connect(portfolio_list_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        QString id = item->data(Qt::UserRole).toString();
        if (!id.isEmpty()) {
            selected_id_ = id;
            update_selector_label();
            dropdown_->hide();
            dropdown_visible_ = false;
            emit portfolio_selected(id);
        }
    });

    connect(search_edit_, &QLineEdit::textChanged, this, [this](const QString& text) {
        for (int i = 0; i < portfolio_list_->count(); ++i) {
            auto* item = portfolio_list_->item(i);
            bool match = text.isEmpty() || item->text().contains(text, Qt::CaseInsensitive);
            item->setHidden(!match);
        }
    });

    auto* btn_row = new QHBoxLayout;
    btn_row->setSpacing(4);

    dd_create_btn_ = new QPushButton("+ CREATE NEW");
    dd_create_btn_->setFixedHeight(24);
    dd_create_btn_->setCursor(Qt::PointingHandCursor);
    connect(dd_create_btn_, &QPushButton::clicked, this, [this]() {
        dropdown_->hide();
        dropdown_visible_ = false;
        emit create_requested();
    });
    btn_row->addWidget(dd_create_btn_);

    // Rename lives next to Delete because that is where a user goes looking
    // for "do something to this portfolio". Without it the name was fixed at
    // creation — the repository could rename, nothing called it.
    dd_rename_btn_ = new QPushButton("RENAME");
    dd_rename_btn_->setFixedHeight(24);
    dd_rename_btn_->setCursor(Qt::PointingHandCursor);
    connect(dd_rename_btn_, &QPushButton::clicked, this, [this]() {
        if (!selected_id_.isEmpty()) {
            dropdown_->hide();
            dropdown_visible_ = false;
            emit edit_requested(selected_id_);
        }
    });
    btn_row->addWidget(dd_rename_btn_);

    dd_delete_btn_ = new QPushButton("DELETE");
    dd_delete_btn_->setFixedHeight(24);
    dd_delete_btn_->setCursor(Qt::PointingHandCursor);
    connect(dd_delete_btn_, &QPushButton::clicked, this, [this]() {
        if (!selected_id_.isEmpty()) {
            dropdown_->hide();
            dropdown_visible_ = false;
            emit delete_requested(selected_id_);
        }
    });
    btn_row->addWidget(dd_delete_btn_);

    dd_layout->addLayout(btn_row);

    // Portfolio-level I/O — previously hidden in a "⋯" overflow menu on
    // the title bar (undiscoverable). Surfaced here next to Create/Delete
    // since they're portfolio-management ops, not stats/analytics actions.
    auto* io_row = new QHBoxLayout;
    io_row->setSpacing(4);
    auto make_io = [&](const QString& label, QPushButton*& slot, auto signal) {
        auto* b = new QPushButton(label);
        b->setFixedHeight(22);
        b->setCursor(Qt::PointingHandCursor);
        connect(b, &QPushButton::clicked, this, [this, signal]() {
            dropdown_->hide();
            dropdown_visible_ = false;
            emit(this->*signal)();
        });
        io_row->addWidget(b);
        slot = b;
    };
    make_io("EXPORT CSV", dd_export_csv_btn_, &PortfolioCommandBar::export_csv_requested);
    make_io("EXPORT JSON", dd_export_json_btn_, &PortfolioCommandBar::export_json_requested);
    make_io("IMPORT", dd_import_json_btn_, &PortfolioCommandBar::import_requested);
    dd_layout->addLayout(io_row);

    apply_dropdown_styles();
    dropdown_->hide();
}

void PortfolioCommandBar::build_stats_cluster(QHBoxLayout* layout) {
    auto make_stat = [](QLabel*& lbl) {
        lbl = new QLabel("--");
        // QSS does not honour `color:inherit` — the labels would render in
        // Qt's default (often near-black on a dark theme, invisible until
        // populate() lands and sets a real color). Seed with TEXT_SECONDARY
        // so the "--" placeholders are legible during the initial load.
        lbl->setStyleSheet(QString("color:%1; font-size:12px; font-weight:700; letter-spacing:0.3px;")
                               .arg(ui::colors::TEXT_SECONDARY()));
    };
    make_stat(nav_label_);
    make_stat(pnl_label_);
    make_stat(day_label_);
    make_stat(pos_label_);
    layout->addWidget(nav_label_);
    layout->addWidget(pnl_label_);
    layout->addWidget(day_label_);
    layout->addWidget(pos_label_);
}

// ── Row 2 ────────────────────────────────────────────────────────────────────

void PortfolioCommandBar::build_row2(QHBoxLayout* layout) {
    // Left: trade cluster
    trade_cluster_ = new QWidget(this);
    trade_cluster_->setStyleSheet("background:transparent;");
    auto* trade_layout = new QHBoxLayout(trade_cluster_);
    trade_layout->setContentsMargins(0, 0, 0, 0);
    trade_layout->setSpacing(4);
    build_trade_cluster(trade_layout);
    layout->addWidget(trade_cluster_);

    // Vertical separator
    auto* sep = new QWidget(this);
    sep->setFixedSize(1, 18);
    sep->setStyleSheet(QString("background:%1;").arg(ui::colors::BORDER_MED()));
    layout->addWidget(sep);

    // Middle: detail tabs (pill-style)
    tabs_container_ = new QWidget(this);
    tabs_container_->setStyleSheet("background:transparent;");
    auto* tabs_layout = new QHBoxLayout(tabs_container_);
    tabs_layout->setContentsMargins(0, 0, 0, 0);
    tabs_layout->setSpacing(2);
    build_detail_tabs(tabs_layout);
    layout->addWidget(tabs_container_);

    layout->addStretch(1);

    // Right: AI / Agent
    tools_cluster_ = new QWidget(this);
    tools_cluster_->setStyleSheet("background:transparent;");
    auto* tools_layout = new QHBoxLayout(tools_cluster_);
    tools_layout->setContentsMargins(0, 0, 0, 0);
    tools_layout->setSpacing(4);
    build_tools_cluster(tools_layout);
    layout->addWidget(tools_cluster_);

    apply_row2_styles();
}

void PortfolioCommandBar::build_trade_cluster(QHBoxLayout* layout) {
    auto make_trade_btn = [&](QPushButton*& out, const QString& text, const char* accent, auto signal) {
        out = new QPushButton(text);
        out->setFixedHeight(22);
        out->setMinimumWidth(48);
        out->setCursor(Qt::PointingHandCursor);
        out->setProperty("accent", QString(accent));
        connect(out, &QPushButton::clicked, this, signal);
        layout->addWidget(out);
    };

    make_trade_btn(buy_btn_, "BUY", ui::colors::POSITIVE(), &PortfolioCommandBar::buy_requested);
    make_trade_btn(sell_btn_, "SELL", ui::colors::NEGATIVE(), &PortfolioCommandBar::sell_requested);
    make_trade_btn(div_btn_, "DIV", ui::colors::CYAN(), &PortfolioCommandBar::dividend_requested);
}

void PortfolioCommandBar::build_detail_tabs(QHBoxLayout* layout) {
    for (const auto& def : kDetailButtons) {
        auto* btn = new QPushButton(def.label);
        btn->setFixedHeight(22);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setProperty("detailView", static_cast<int>(def.view));
        btn->setObjectName("pfTab");
        connect(btn, &QPushButton::clicked, this, [this, view = def.view]() { emit detail_view_selected(view); });
        layout->addWidget(btn);
        detail_btns_.append(btn);
    }

    // FFN Analysis — used to be tucked into the "⋯" overflow menu (hidden,
    // undiscoverable). Promoted to a visible pill next to the analytics
    // tabs since it IS an analytics view, just one that uses a different
    // state path (show_ffn_) than the active_detail_ pills above.
    ffn_btn_ = new QPushButton("FFN");
    ffn_btn_->setFixedHeight(22);
    ffn_btn_->setCursor(Qt::PointingHandCursor);
    ffn_btn_->setObjectName("pfTab");
    ffn_btn_->setToolTip("FFN portfolio analysis");
    connect(ffn_btn_, &QPushButton::clicked, this, &PortfolioCommandBar::ffn_toggled);
    layout->addWidget(ffn_btn_);
}

void PortfolioCommandBar::build_tools_cluster(QHBoxLayout* layout) {
    auto make_tool_btn = [&](QPushButton*& out, const QString& text, auto signal) {
        out = new QPushButton(text);
        out->setFixedHeight(22);
        out->setMinimumWidth(52);
        out->setCursor(Qt::PointingHandCursor);
        out->setObjectName("pfToolBtn");
        connect(out, &QPushButton::clicked, this, signal);
        layout->addWidget(out);
    };

    make_tool_btn(ai_btn_, "AI", &PortfolioCommandBar::ai_analyze_requested);
    make_tool_btn(agent_btn_, "AGENT", &PortfolioCommandBar::agent_run_requested);
}

// ── Styling ──────────────────────────────────────────────────────────────────

void PortfolioCommandBar::apply_row1_styles() {
    selector_btn_->setStyleSheet(
        QString("QPushButton { background:%3; border:1px solid %4; color:%1; border-radius:2px;"
                "  padding:0 12px; font-size:12px; font-weight:700; letter-spacing:0.5px; text-align:left; }"
                "QPushButton:hover { border-color:%2; color:%2; }")
            .arg(ui::colors::TEXT_PRIMARY(), ui::colors::AMBER())
            .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION()));

    refresh_btn_->setStyleSheet(QString("QPushButton#pfIconBtn { background:transparent; color:%1;"
                                        "  border:1px solid %2; border-radius:2px; font-size:13px; }"
                                        "QPushButton#pfIconBtn:hover { border-color:%1; color:%1; }"
                                        "QPushButton#pfIconBtn:disabled { background:%4; border-color:%5; color:%3; }")
                                    .arg(ui::colors::AMBER(), ui::colors::BORDER_ACTION(), ui::colors::TEXT_DIM())
                                    .arg(finterm::ui::colors::BG_RAISED()).arg(finterm::ui::colors::BORDER_MED()));

    interval_cb_->setStyleSheet(
        QString("QComboBox { background:%1; color:%2; border:1px solid %3; border-radius:2px;"
                "  padding:0 6px; font-size:12px; font-weight:600; min-width:42px; }"
                "QComboBox::drop-down { border:none; width:14px; }"
                "QComboBox QAbstractItemView { background:%1; color:%2; selection-background-color:%4; }")
            .arg(ui::colors::BG_RAISED(), ui::colors::TEXT_SECONDARY(), ui::colors::BORDER_DIM(),
                 ui::colors::AMBER_DIM()));
}

void PortfolioCommandBar::apply_row2_styles() {
    auto trade_style = [](QPushButton* btn, const char* accent, const char* fg) {
        btn->setStyleSheet(QString("QPushButton { background:%1; color:%2; border:none; border-radius:2px;"
                                   "  padding:0 10px; font-size:12px; font-weight:700; letter-spacing:0.5px; }"
                                   "QPushButton:hover { background:%1; opacity:0.85; }")
                               .arg(accent, fg));
    };
    trade_style(buy_btn_, ui::colors::POSITIVE(), ui::colors::BG_BASE());
    trade_style(sell_btn_, ui::colors::NEGATIVE(), ui::colors::TEXT_PRIMARY());
    trade_style(div_btn_, ui::colors::CYAN(), ui::colors::BG_BASE());

    // Neutral pill tabs — single style, color reserved for data, not navigation.
    const QString tab_qss =
        QString("QPushButton#pfTab { background:%5; border:1px solid %6; color:%1; "
                "  border-radius:11px; padding:0 10px; font-size:12px; font-weight:600; letter-spacing:0.4px; }"
                "QPushButton#pfTab:hover { background:%3; border-color:%4; color:%2; }"
                "QPushButton#pfTab[active=\"true\"] { background:%7; color:%8; border-color:%8; }")
            .arg(ui::colors::TEXT_ACTION(), ui::colors::TEXT_PRIMARY()).arg(finterm::ui::colors::BG_ACTION_HOVER()).arg(finterm::ui::colors::TEXT_SECONDARY())
            .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION())
            .arg(finterm::ui::colors::ACCENT_BG()).arg(finterm::ui::colors::AMBER());
    for (auto* btn : detail_btns_) {
        btn->setStyleSheet(tab_qss);
    }

    auto tool_style = [](QPushButton* btn) {
        btn->setStyleSheet(QString("QPushButton#pfToolBtn { background:%5; border:1px solid %6; color:%1; "
                                   "  border-radius:2px; padding:0 10px; font-size:12px; font-weight:700;"
                                   "  letter-spacing:0.5px; }"
                                   "QPushButton#pfToolBtn:hover { background:%3; border-color:%4; color:%2; }")
                               .arg(ui::colors::TEXT_ACTION(),
                                    ui::colors::TEXT_PRIMARY()).arg(finterm::ui::colors::BG_ACTION_HOVER()).arg(finterm::ui::colors::TEXT_SECONDARY())
                               .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION()));
    };
    tool_style(ai_btn_);
    tool_style(agent_btn_);
}

// ── Dropdown ─────────────────────────────────────────────────────────────────

void PortfolioCommandBar::toggle_dropdown() {
    dropdown_visible_ = !dropdown_visible_;
    if (dropdown_visible_) {
        QPoint pos = selector_btn_->mapToGlobal(QPoint(0, selector_btn_->height()));
        dropdown_->move(pos);
        dropdown_->show();
        search_edit_->setFocus();
        search_edit_->clear();
    } else {
        dropdown_->hide();
    }
}

void PortfolioCommandBar::update_selector_label() {
    for (const auto& p : portfolios_) {
        if (p.id == selected_id_) {
            selector_btn_->setText(QString("%1 (%2)  \u25BE").arg(p.name.toUpper(), p.currency));
            return;
        }
    }
    selector_btn_->setText("SELECT PORTFOLIO  \u25BE");
}

// ── Public setters ───────────────────────────────────────────────────────────

void PortfolioCommandBar::set_portfolios(const QVector<portfolio::Portfolio>& portfolios) {
    portfolios_ = portfolios;
    portfolio_list_->clear();
    for (const auto& p : portfolios) {
        auto* item = new QListWidgetItem(QString("%1  (%2)").arg(p.name, p.currency));
        item->setData(Qt::UserRole, p.id);
        portfolio_list_->addItem(item);
    }
    update_selector_label();
}

void PortfolioCommandBar::set_selected_portfolio(const portfolio::Portfolio& p) {
    selected_id_ = p.id;
    update_selector_label();
}

void PortfolioCommandBar::set_summary(const portfolio::PortfolioSummary& s) {
    auto fmt = [](double v) { return QString::number(v, 'f', 2); };
    auto color = [](double v) { return v >= 0 ? ui::colors::POSITIVE() : ui::colors::NEGATIVE(); };
    const QString base_css = "font-size:12px; font-weight:700; letter-spacing:0.3px;";

    // No holding valued: unknown, not 0 (and not coloured as a gain). Some
    // left out: the NAV says which; P&L covers the same holdings; DAY says
    // so only when it leaves out more (holdings whose move today is unknown).
    const bool none = s.nothing_valued();
    const auto tone = [&](double v) { return none ? ui::colors::TEXT_SECONDARY() : color(v); };
    nav_label_->setText(QStringLiteral("NAV  ") + s.total_text(fmt(s.total_market_value)));
    nav_label_->setStyleSheet(QString("color:%1; %2").arg(ui::colors::WARNING(), base_css));

    pnl_label_->setText(
        QStringLiteral("P&L  ") +
        s.total_text(
            QString("%1%2%").arg(s.total_unrealized_pnl >= 0 ? "+" : "").arg(fmt(s.total_unrealized_pnl_percent)),
            QStringLiteral("")));
    pnl_label_->setStyleSheet(QString("color:%1; %2").arg(tone(s.total_unrealized_pnl), base_css));

    const QString day_note = s.day_note() == s.exclusion_note() ? QStringLiteral("") : s.day_note();
    day_label_->setText(
        QStringLiteral("DAY  ") +
        s.total_text(QString("%1%2%").arg(s.total_day_change >= 0 ? "+" : "").arg(fmt(s.total_day_change_percent)),
                     day_note));
    day_label_->setStyleSheet(QString("color:%1; %2").arg(tone(s.total_day_change), base_css));

    pos_label_->setText(QString("POS %1  \u25B4%2  \u25BE%3").arg(s.total_positions).arg(s.gainers).arg(s.losers));
    pos_label_->setStyleSheet(QString("color:%1; %2").arg(ui::colors::TEXT_SECONDARY(), base_css));
}

void PortfolioCommandBar::set_refreshing(bool refreshing) {
    // setEnabled drives the visual state via the :disabled QSS rule \u2014
    // the button greys out while a refresh is in flight, then returns
    // to normal. We deliberately do NOT swap the icon for a text glyph
    // (the previous "\u23F3" / "\u21BB" path triggered the same missing-font
    // fallback that the icon swap was meant to eliminate, putting the
    // orange dot right back).
    refresh_btn_->setEnabled(!refreshing);
}

void PortfolioCommandBar::set_detail_view(std::optional<portfolio::DetailView> view) {
    active_detail_ = view;
    for (auto* btn : detail_btns_) {
        auto btn_view = static_cast<portfolio::DetailView>(btn->property("detailView").toInt());
        btn->setProperty("active", view.has_value() && *view == btn_view);
        btn->style()->unpolish(btn);
        btn->style()->polish(btn);
    }
    // Mutually-exclusive with FFN — opening a detail view should clear the
    // FFN pill's active highlight even though show_ffn_ is owned by
    // PortfolioScreen. PortfolioScreen also calls set_ffn_active(true)
    // when FFN is opened and clears active_detail_, so the two stays in
    // sync.
    if (ffn_btn_ && view.has_value()) {
        ffn_btn_->setProperty("active", false);
        ffn_btn_->style()->unpolish(ffn_btn_);
        ffn_btn_->style()->polish(ffn_btn_);
    }
}

void PortfolioCommandBar::set_ffn_active(bool active) {
    if (!ffn_btn_)
        return;
    ffn_btn_->setProperty("active", active);
    ffn_btn_->style()->unpolish(ffn_btn_);
    ffn_btn_->style()->polish(ffn_btn_);
}

void PortfolioCommandBar::set_has_selection(bool has) {
    stats_container_->setVisible(has);
    trade_cluster_->setVisible(has);
    tabs_container_->setVisible(has);
    tools_cluster_->setVisible(has);
}

void PortfolioCommandBar::set_has_portfolios(bool has) {
    stats_container_->setVisible(false);
    trade_cluster_->setVisible(false);
    tabs_container_->setVisible(false);
    tools_cluster_->setVisible(false);
    if (!has) {
        selector_btn_->setText("NO PORTFOLIOS \u2014 CREATE ONE  \u25BE");
    }
}

void PortfolioCommandBar::set_refresh_interval(int ms) {
    for (int i = 0; i < interval_cb_->count(); ++i) {
        if (interval_cb_->itemData(i).toInt() == ms) {
            QSignalBlocker blocker(interval_cb_);
            interval_cb_->setCurrentIndex(i);
            break;
        }
    }
}

void PortfolioCommandBar::refresh_theme() {
    setStyleSheet(QString("#portfolioCommandBar { background:%1; border-bottom:2px solid %2; }")
                      .arg(ui::colors::BG_SURFACE(), ui::colors::AMBER()));

    apply_row1_styles();
    apply_row2_styles();
    apply_dropdown_styles();
}

void PortfolioCommandBar::apply_dropdown_styles() {
    if (dropdown_) {
        dropdown_->setStyleSheet(
            QString("background:%1; border:1px solid %2;").arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_MED()));
    }
    if (search_edit_) {
        search_edit_->setStyleSheet(
            QString("QLineEdit { background:%1; color:%2; border:1px solid %3;"
                    "  padding:0 8px; font-size:12px; }"
                    "QLineEdit:focus { border-color:%4; }")
                .arg(ui::colors::BG_BASE(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_DIM(), ui::colors::AMBER()));
    }
    if (portfolio_list_) {
        portfolio_list_->setStyleSheet(QString("QListWidget { background:%1; color:%2; border:none; font-size:12px; }"
                                               "QListWidget::item { padding:5px 8px; }"
                                               "QListWidget::item:selected { background:%5; color:%3; }"
                                               "QListWidget::item:hover { background:%4; }")
                                           .arg(ui::colors::BG_BASE(), ui::colors::TEXT_PRIMARY(), ui::colors::AMBER(), ui::colors::BG_HOVER())
                                           .arg(finterm::ui::colors::ACCENT_BG()));
    }
    if (dd_create_btn_) {
        dd_create_btn_->setStyleSheet(QString("QPushButton { background:%1; color:%3; border:none;"
                                              "  font-size:12px; font-weight:700; letter-spacing:0.5px; }"
                                              "QPushButton:hover, QPushButton:focus { background:%2; outline:none; }")
                                          .arg(ui::colors::AMBER(), ui::colors::WARNING(), ui::colors::BG_BASE()));
    }
    // Coloured outline at rest, fills with the accent on hover/focus.
    // :focus mirrors :hover so keyboard nav gets the same cue as the mouse.
    auto outline_lg = [](QPushButton* b, const QString& accent) {
        if (!b)
            return;
        b->setStyleSheet(QString("QPushButton { background:transparent; color:%1; border:1px solid %1;"
                                 "  font-size:12px; font-weight:700; letter-spacing:0.5px; }"
                                 "QPushButton:hover, QPushButton:focus { background:%1; color:%2; outline:none; }")
                             .arg(accent, ui::colors::BG_BASE()));
    };
    auto outline_sm = [](QPushButton* b, const QString& accent) {
        if (!b)
            return;
        b->setStyleSheet(QString("QPushButton { background:transparent; color:%1; border:1px solid %1;"
                                 "  font-size:11px; font-weight:700; letter-spacing:0.3px; }"
                                 "QPushButton:hover, QPushButton:focus { background:%1; color:%2; outline:none; }")
                             .arg(accent, ui::colors::BG_BASE()));
    };
    outline_lg(dd_rename_btn_, ui::colors::AMBER());
    outline_lg(dd_delete_btn_, ui::colors::NEGATIVE());
    outline_sm(dd_export_csv_btn_, ui::colors::TEXT_ACTION());
    outline_sm(dd_export_json_btn_, ui::colors::TEXT_ACTION());
    outline_sm(dd_import_json_btn_, ui::colors::TEXT_ACTION());
}

} // namespace finterm::screens
