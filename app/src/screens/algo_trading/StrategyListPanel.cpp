// src/screens/algo_trading/StrategyListPanel.cpp
#include "screens/algo_trading/StrategyListPanel.h"

#include "screens/algo_trading/AlgoStyle.h"
#include "screens/algo_trading/PaperRules.h"
#include "services/algo_trading/AlgoTradingService.h"

#include <QDateTime>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QTimeZone>
#include <QVBoxLayout>

namespace finterm::screens {

using namespace finterm::services::algo;

namespace {
constexpr int kIdRole = Qt::UserRole + 1;

QString stops_text(const AlgoStrategy& s) {
    QStringList parts;
    if (s.stop_loss > 0)
        parts << QObject::tr("stop %1%").arg(s.stop_loss);
    if (s.take_profit > 0)
        parts << QObject::tr("take %1%").arg(s.take_profit);
    if (s.trailing_stop > 0)
        parts << QObject::tr("trail %1%").arg(s.trailing_stop);
    return parts.isEmpty() ? QStringLiteral("—") : parts.join(QStringLiteral(" · "));
}
} // namespace

StrategyListPanel::StrategyListPanel(QWidget* parent) : QWidget(parent) {
    build_ui();
    auto& svc = AlgoTradingService::instance();
    connect(&svc, &AlgoTradingService::strategies_loaded, this, [this](const QVector<AlgoStrategy>& list) {
        strategies_ = list;
        loaded_ = true;
        render();
    });
    connect(&svc, &AlgoTradingService::strategy_deleted, this,
            [this](const QString&) { set_status(tr("Deleted."), QStringLiteral("dim")); });
    connect(&svc, &AlgoTradingService::error_occurred, this, [this](const QString& context, const QString& msg) {
        if (context == QLatin1String("list_strategies"))
            set_status(tr("Could not read the saved strategies: %1").arg(msg), QStringLiteral("neg"));
        else if (context == QLatin1String("delete_strategy"))
            set_status(tr("Not deleted: %1").arg(msg), QStringLiteral("neg"));
    });
}

void StrategyListPanel::build_ui() {
    setStyleSheet(algo_style::inputs());
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(16, 12, 16, 12);
    v->setSpacing(8);

    auto* bar = new QHBoxLayout;
    bar->setSpacing(8);
    search_ = new QLineEdit(this);
    search_->setPlaceholderText(tr("Filter by name or rule"));
    search_->setClearButtonEnabled(true);
    search_->setMaximumWidth(280);
    open_btn_ = new QPushButton(tr("OPEN"), this);
    open_btn_->setToolTip(tr("Edit it in BUILD"));
    backtest_btn_ = new QPushButton(tr("BACKTEST"), this);
    backtest_btn_->setToolTip(tr("Run it on the past prices of the symbol beside"));
    scan_btn_ = new QPushButton(tr("SCAN"), this);
    scan_btn_->setToolTip(tr("Find the symbols that meet its BUY WHEN rules on their latest bar"));
    paper_btn_ = new QPushButton(tr("PAPER TRADE"), this);
    paper_btn_->setToolTip(tr("Follow a copy of it from today on the symbol beside with 10,000 of fake money; "
                              "no broker"));
    delete_btn_ = new QPushButton(tr("DELETE"), this);
    for (QPushButton* b : {open_btn_, backtest_btn_, scan_btn_, paper_btn_, delete_btn_}) {
        b->setStyleSheet(algo_style::ghost_button());
        b->setCursor(Qt::PointingHandCursor);
    }
    symbol_edit_ = new QLineEdit(QStringLiteral("SPY"), this);
    symbol_edit_->setMaximumWidth(100);
    symbol_edit_->setToolTip(tr("Symbol to backtest or paper trade"));
    bar->addWidget(search_);
    bar->addStretch(1);
    bar->addWidget(open_btn_);
    bar->addWidget(symbol_edit_);
    bar->addWidget(backtest_btn_);
    bar->addWidget(paper_btn_);
    bar->addWidget(scan_btn_);
    bar->addWidget(delete_btn_);
    v->addLayout(bar);

    table_ = new QTableWidget(0, 6, this);
    table_->setHorizontalHeaderLabels({tr("NAME"), tr("BARS"), tr("BUY WHEN"), tr("SELL WHEN"), tr("STOPS"), tr("SAVED")});
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    table_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    table_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setAlternatingRowColors(true);
    table_->setWordWrap(false);
    table_->verticalHeader()->setVisible(false);
    table_->setStyleSheet(algo_style::table());
    v->addWidget(table_, 1);

    status_ = new QLabel(this);
    status_->setWordWrap(true);
    status_->setStyleSheet(algo_style::text(QStringLiteral("dim")));
    v->addWidget(status_);

    connect(search_, &QLineEdit::textChanged, this, &StrategyListPanel::render);
    connect(table_, &QTableWidget::itemSelectionChanged, this, &StrategyListPanel::update_actions);
    connect(table_, &QTableWidget::cellDoubleClicked, this, [this]() {
        if (const AlgoStrategy* s = selected())
            emit open_requested(*s);
    });
    connect(open_btn_, &QPushButton::clicked, this, [this]() {
        if (const AlgoStrategy* s = selected())
            emit open_requested(*s);
    });
    connect(backtest_btn_, &QPushButton::clicked, this, [this]() {
        const AlgoStrategy* s = selected();
        const QString sym = symbol_edit_->text().trimmed();
        if (!s)
            return;
        if (sym.isEmpty()) {
            set_status(tr("Enter a symbol to test on."), QStringLiteral("neg"));
            return;
        }
        if (const QString err = AlgoTradingService::send_to_backtest(*s, sym); !err.isEmpty())
            set_status(tr("%1 Open it to change the bars.").arg(err), QStringLiteral("neg"));
    });
    connect(scan_btn_, &QPushButton::clicked, this, [this]() {
        const AlgoStrategy* s = selected();
        if (!s)
            return;
        if (const QString err = algo_timeframe_problem(s->timeframe); !err.isEmpty())
            set_status(tr("%1 Open it to change the bars.").arg(err), QStringLiteral("neg"));
        else
            emit scan_requested(*s);
    });
    connect(paper_btn_, &QPushButton::clicked, this, [this]() {
        const AlgoStrategy* s = selected();
        const QString sym = symbol_edit_->text().trimmed();
        if (!s)
            return;
        if (sym.isEmpty()) {
            set_status(tr("Enter a symbol to paper trade."), QStringLiteral("neg"));
            return;
        }
        if (s->timeframe != QLatin1String("1d")) {
            set_status(tr("Paper trading follows daily bars: open it and choose 1d."), QStringLiteral("neg"));
            return;
        }
        AlgoTradingService::instance().start_paper(*s, sym, QStringLiteral("us_equity_retail"), kPaperStartCapital);
        emit open_paper();
    });
    connect(delete_btn_, &QPushButton::clicked, this, [this]() {
        const AlgoStrategy* s = selected();
        if (!s)
            return;
        // Copies: the question runs an event loop, and a list reply arriving meanwhile replaces strategies_.
        const QString id = s->id, name = s->name;
        const auto answer = QMessageBox::question(this, tr("Delete strategy"),
                                                  tr("Delete \"%1\"? This cannot be undone.").arg(name),
                                                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (answer != QMessageBox::Yes)
            return;
        set_status(tr("Deleting…"), QStringLiteral("dim"));
        AlgoTradingService::instance().delete_strategy(id);
    });
    update_actions();
}

void StrategyListPanel::render() {
    const QString keep = selected() ? selected()->id : QString();
    const QString q = search_->text().trimmed();
    table_->setRowCount(0);
    int shown = 0;
    for (const AlgoStrategy& s : strategies_) {
        const QString buy = algo_group_text(s.entry_conditions, s.entry_logic);
        const QString sell = algo_group_text(s.exit_conditions, s.exit_logic);
        if (!q.isEmpty() && !s.name.contains(q, Qt::CaseInsensitive) && !buy.contains(q, Qt::CaseInsensitive) &&
            !sell.contains(q, Qt::CaseInsensitive))
            continue;
        const int r = table_->rowCount();
        table_->insertRow(r);
        // SQLite CURRENT_TIMESTAMP is UTC: shown in local time.
        QDateTime saved = QDateTime::fromString(s.updated_at, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        saved.setTimeZone(QTimeZone::UTC);
        const QString saved_text =
            saved.isValid() ? saved.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm")) : s.updated_at;
        const QStringList cells = {s.name, s.timeframe, buy, sell.isEmpty() ? QStringLiteral("—") : sell,
                                   stops_text(s), saved_text};
        for (int c = 0; c < cells.size(); ++c) {
            auto* item = new QTableWidgetItem(cells.at(c));
            item->setToolTip(c == 0 && !s.description.isEmpty() ? s.description : cells.at(c));
            item->setData(kIdRole, s.id);
            if (c == 0)
                item->setForeground(QColor(ui::colors::AMBER()));
            table_->setItem(r, c, item);
            if (s.id == keep && c == 0)
                table_->selectRow(r);
        }
        ++shown;
    }
    table_->resizeColumnToContents(0);
    table_->resizeColumnToContents(1);
    table_->resizeColumnToContents(4);
    table_->resizeColumnToContents(5);
    if (!loaded_)
        set_status(tr("Loading…"), QStringLiteral("dim"));
    else if (strategies_.isEmpty())
        set_status(tr("No saved strategies yet: write one in BUILD and press SAVE."), QStringLiteral("dim"));
    else
        set_status(tr("%1 of %2 strategies").arg(shown).arg(strategies_.size()), QStringLiteral("dim"));
    update_actions();
}

const AlgoStrategy* StrategyListPanel::selected() const {
    const auto items = table_->selectedItems();
    if (items.isEmpty())
        return nullptr;
    const QString id = items.first()->data(kIdRole).toString();
    for (const AlgoStrategy& s : strategies_)
        if (s.id == id)
            return &s;
    return nullptr;
}

void StrategyListPanel::update_actions() {
    const bool any = selected() != nullptr;
    for (QPushButton* b : {open_btn_, backtest_btn_, scan_btn_, paper_btn_, delete_btn_})
        b->setEnabled(any);
}

void StrategyListPanel::set_status(const QString& text, const QString& tone) {
    status_->setText(text);
    status_->setStyleSheet(algo_style::text(tone));
}

} // namespace finterm::screens
