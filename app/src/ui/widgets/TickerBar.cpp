#include "ui/widgets/TickerBar.h"

#include "core/symbol/SymbolContext.h"
#include "core/symbol/SymbolDragSource.h"
#include "core/symbol/SymbolGroupRegistry.h"
#include "screens/markets/MarketChartDialog.h"
#include "services/markets/MarketDataService.h"
#include "services/pushpins/PushpinService.h"
#include "storage/repositories/SettingsRepository.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/theme/ThemeManager.h"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPointer>
#include <QResizeEvent>

#include <cmath>
#include <utility>

namespace finterm::ui {

static constexpr int kItemSpacing = 40;
static constexpr int kSegmentGap = 8;
static constexpr int kEditBarHeight = 24;
static const char* kSettingsKey = "ticker_bar_symbols";
static const char* kSettingsCategory = "dashboard";

static QString price_text(double price) {
    return std::isfinite(price) ? QString::number(price, 'f', 2) : QStringLiteral("\u2014");
}

// Every live tape (one per main window's banner), to share a default-list edit.
static QList<QPointer<TickerBar>>& all_tickers() {
    static QList<QPointer<TickerBar>> k;
    k.removeAll(nullptr);
    return k;
}

TickerBar::~TickerBar() {
    all_tickers().removeAll(this);
}

// ─────────────────────────────────────────────────────────────────────────────
// Constructor
// ─────────────────────────────────────────────────────────────────────────────

TickerBar::TickerBar(QWidget* parent) : QWidget(parent) {
    setFixedHeight(kEditBarHeight);
    setContextMenuPolicy(Qt::DefaultContextMenu);
    all_tickers().append(this);
    setToolTip(QStringLiteral("Click: chart · drag: send to a panel · right-click: pin, broadcast, edit\n"
                              "Drag any symbol here to pin it"));

    auto apply_bg = [this]() { setStyleSheet(QString("background-color: %1;").arg(ui::colors::BG_BASE())); };
    apply_bg();
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::theme_changed, this,
            [this, apply_bg](const ui::ThemeTokens&) {
                apply_bg();
                update();
            });

    connect(&scroll_timer_, &QTimer::timeout, this, [this]() {
        // Time-delta animation. If the timer fired exactly on schedule the
        // delta is ~50 ms and we advance ~1px (matching the old behaviour);
        // if it fired late (event loop was busy), the delta is larger and
        // we advance proportionally so the visible position keeps up with
        // wall-clock instead of stuttering.
        if (!scroll_clock_.isValid()) {
            scroll_clock_.start();
            return;
        }
        const qint64 ms = scroll_clock_.restart();
        // Clamp absurd deltas (e.g. wake from suspend) so we don't teleport
        // the ticker by hundreds of pixels and lose the "calm crawl" feel.
        const double delta_s = std::min<qint64>(ms, 250) / 1000.0;
        offset_ += kScrollPixelsPerSec * delta_s;
        if (total_width_ > 0 && offset_ >= total_width_)
            offset_ -= total_width_;
        update();
    });
    scroll_timer_.setInterval(50); // 20fps — started by showEvent (P3)

    // ── Inline edit overlay (hidden by default) ───────────────────────────────
    edit_bar_ = new QWidget(this);
    edit_bar_->setFixedHeight(kEditBarHeight);
    edit_bar_->hide();

    auto* hl = new QHBoxLayout(edit_bar_);
    hl->setContentsMargins(6, 2, 6, 2);
    hl->setSpacing(4);

    auto* lbl = new QLabel("SYMBOLS:", edit_bar_);
    lbl->setStyleSheet(QString("color:%1; font-size:12px; font-weight:bold; background:transparent;")
                           .arg(ui::colors::TEXT_SECONDARY()));
    hl->addWidget(lbl);

    edit_input_ = new QLineEdit(edit_bar_);
    edit_input_->setPlaceholderText("AAPL, MSFT, ^GSPC, BTC-USD ...");
    edit_input_->setStyleSheet(
        QString("QLineEdit { background:%1; color:%2; border:1px solid %3;"
                " font-size:12px; padding:1px 6px; font-family:Consolas; }"
                "QLineEdit:focus { border-color:%4; }")
            .arg(ui::colors::BG_BASE(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_DIM(), ui::colors::AMBER()));
    connect(edit_input_, &QLineEdit::returnPressed, this, &TickerBar::commit_edit);
    hl->addWidget(edit_input_, 1);

    edit_ok_ = new QPushButton("OK", edit_bar_);
    edit_ok_->setFixedWidth(32);
    edit_ok_->setStyleSheet(QString("QPushButton { background:%1; color:%2; border:none;"
                                    " font-size:12px; font-weight:bold; padding:2px; }"
                                    "QPushButton:hover { background:%3; }")
                                .arg(ui::colors::AMBER(), ui::colors::BG_BASE(), ui::colors::AMBER()));
    connect(edit_ok_, &QPushButton::clicked, this, &TickerBar::commit_edit);
    hl->addWidget(edit_ok_);

    edit_cancel_ = new QPushButton("✕", edit_bar_);
    edit_cancel_->setFixedWidth(24);
    edit_cancel_->setStyleSheet(QString("QPushButton { background:%3; border:1px solid %4; border-radius:3px; color:%1; "
                                        " font-size:12px; padding:2px; }"
                                        "QPushButton:hover { color:%2; }")
                                    .arg(ui::colors::TEXT_ACTION(), ui::colors::RED())
                                    .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION()));
    connect(edit_cancel_, &QPushButton::clicked, this, &TickerBar::hide_edit_bar);
    hl->addWidget(edit_cancel_);

    // Load persisted symbols (falls back to defaults if nothing saved yet).
    load_symbols();
}

// ─────────────────────────────────────────────────────────────────────────────
// Symbol persistence
// ─────────────────────────────────────────────────────────────────────────────

void TickerBar::load_symbols() {
    const QStringList defaults =
        services::MarketDataService::indices_symbols() + services::MarketDataService::mover_symbols();

    auto result = finterm::SettingsRepository::instance().get(kSettingsKey);
    QStringList loaded;
    if (result.is_ok() && !result.value().isEmpty()) {
        for (const QString& s : result.value().split(',')) {
            const QString t = s.trimmed().toUpper();
            if (!t.isEmpty())
                loaded << t;
        }
    }
    symbols_ = loaded.isEmpty() ? defaults : loaded;
    emit symbols_changed(symbols_);
}

void TickerBar::save_symbols() {
    finterm::SettingsRepository::instance().set(kSettingsKey, symbols_.join(","), kSettingsCategory);
}

// ─────────────────────────────────────────────────────────────────────────────
// set_data — called by the banner (PushpinBar) as quotes arrive
// ─────────────────────────────────────────────────────────────────────────────

void TickerBar::set_data(const QVector<Entry>& entries) {
    entries_ = entries;

    // Recompute total width — paintEvent runs every 50ms, no per-frame allocation.
    QFont font(ui::fonts::DATA_FAMILY(), ui::fonts::font_px(-2));
    QFontMetrics fm(font);
    total_width_ = 0;
    entry_widths_.clear();
    for (const auto& e : entries_) {
        const int symbol_w = fm.horizontalAdvance(e.symbol);
        const int price_w = fm.horizontalAdvance(price_text(e.price));
        const QString change_str = ui::formatting::format_percent(e.change, 2, true);
        const int change_w = fm.horizontalAdvance(change_str);
        const int w = symbol_w + kSegmentGap + price_w + kSegmentGap + change_w + kItemSpacing;
        entry_widths_.append(w);
        total_width_ += w;
    }

    // Preserve scroll offset across periodic re-data. Resetting to 0 made
    // the ticker jump back to the start every ~30 s when MarketData
    // published fresh prices — visible as the "stop, jerk back, resume,
    // flash back" stutter near ^DJI. Wrap with fmod in case total_width_
    // shrank (fewer symbols, narrower digit count).
    if (total_width_ > 0)
        offset_ = std::fmod(offset_, static_cast<double>(total_width_));
    else
        offset_ = 0;

    // Only kick the scroll timer + clock if they weren't already running.
    // A live re-data call would otherwise restart the 50 ms timer (up to
    // ~50 ms of dead time before next tick) and invalidate the wall-clock
    // (the first tick after invalidate doesn't advance offset, costing
    // another ~50 ms) — together that's the visible "stops" before the
    // jump-back. We only need those resets for cold-start (first data
    // after launch / after hide/show) where the timer is idle.
    if (total_width_ > 0 && isVisible() && !edit_bar_->isVisible() && !scroll_timer_.isActive()) {
        scroll_clock_.invalidate();
        scroll_timer_.start();
    }

    update();
}

// ─────────────────────────────────────────────────────────────────────────────
// Show / Hide
// ─────────────────────────────────────────────────────────────────────────────

void TickerBar::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (total_width_ > 0) {
        scroll_clock_.invalidate();
        scroll_timer_.start();
    }
}

void TickerBar::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    scroll_timer_.stop();
    hide_edit_bar();
}

void TickerBar::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (edit_bar_)
        edit_bar_->setGeometry(0, 0, width(), kEditBarHeight);
}

// ─────────────────────────────────────────────────────────────────────────────
// Context menu — the entry under the cursor, and the default list
// ─────────────────────────────────────────────────────────────────────────────

void TickerBar::contextMenuEvent(QContextMenuEvent* event) {
    QMenu menu(this);
    menu.setStyleSheet(QString("QMenu { background:%1; color:%2; border:1px solid %3; font-size:12px; }"
                               "QMenu::item:selected { background:%4; color:%5; }")
                           .arg(ui::colors::BG_RAISED(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_DIM(),
                                ui::colors::AMBER(), ui::colors::BG_BASE()));

    // The entry under the cursor: what a pin chip's menu used to offer.
    const int i = entry_at(event->pos().x());
    if (i >= 0) {
        const QString sym = entries_[i].symbol;
        const bool pinned = entries_[i].pinned;
        menu.addAction(QStringLiteral("Chart %1").arg(sym), this,
                       [this, sym]() { screens::MarketChartDialog::show_for(sym, QString(), this); });
        menu.addAction(pinned ? QStringLiteral("Unpin %1").arg(sym) : QStringLiteral("Pin %1").arg(sym), this,
                       [sym, pinned]() {
                           auto& pins = PushpinService::instance();
                           if (pinned) {
                               for (const SymbolRef& r : pins.pins())
                                   if (r.symbol.compare(sym, Qt::CaseInsensitive) == 0)
                                       pins.unpin(r);
                           } else {
                               SymbolRef r;
                               r.symbol = sym;
                               pins.pin(r); // offered only when no pin has this symbol
                           }
                       });
        menu.addAction(QStringLiteral("Copy Ticker"), this, [sym]() { QApplication::clipboard()->setText(sym); });
        auto& registry = SymbolGroupRegistry::instance();
        const auto groups = registry.enabled_groups();
        if (!groups.isEmpty()) {
            menu.addSeparator();
            for (SymbolGroup g : groups)
                menu.addAction(
                    QStringLiteral("Broadcast to %1  (%2)").arg(registry.name(g)).arg(symbol_group_letter(g)), this,
                    [this, sym, g]() {
                        SymbolRef r;
                        r.symbol = sym;
                        SymbolContext::instance().set_group_symbol(g, r, this);
                    });
        }
        menu.addSeparator();
    }
    menu.addAction(QStringLiteral("Edit Default Symbols..."), this, &TickerBar::show_edit_bar);
    menu.exec(event->globalPos());
}

// ─────────────────────────────────────────────────────────────────────────────
// Inline edit bar
// ─────────────────────────────────────────────────────────────────────────────

void TickerBar::show_edit_bar() {
    scroll_timer_.stop();
    edit_input_->setText(symbols_.join(", "));
    edit_bar_->setGeometry(0, 0, width(), kEditBarHeight);
    edit_bar_->raise();
    edit_bar_->show();
    edit_input_->setFocus();
    edit_input_->selectAll();
}

void TickerBar::hide_edit_bar() {
    edit_bar_->hide();
    if (total_width_ > 0 && isVisible()) {
        scroll_clock_.invalidate();
        scroll_timer_.start();
    }
}

void TickerBar::commit_edit() {
    QStringList updated;
    for (const QString& s : edit_input_->text().split(',')) {
        const QString t = s.trimmed().toUpper();
        if (!t.isEmpty())
            updated << t;
    }

    hide_edit_bar();

    if (updated.isEmpty() || updated == symbols_)
        return;

    symbols_ = updated;
    save_symbols();
    emit symbols_changed(symbols_);
    // Every other window's banner shows the same default list.
    for (TickerBar* other : std::as_const(all_tickers()))
        if (other && other != this)
            other->load_symbols();
}

// ─────────────────────────────────────────────────────────────────────────────
// Paint
// ─────────────────────────────────────────────────────────────────────────────

void TickerBar::paintEvent(QPaintEvent*) {
    if (entries_.isEmpty() || total_width_ <= 0)
        return;

    QPainter p(this);
    p.setRenderHint(QPainter::TextAntialiasing);

    QFont font(ui::fonts::DATA_FAMILY(), ui::fonts::font_px(-2));
    p.setFont(font);
    QFontMetrics fm(font);

    const int text_y = (height() + fm.ascent() - fm.descent()) / 2;
    double x = -offset_;
    const int passes = (width() / total_width_) + 2;

    for (int pass = 0; pass < passes; ++pass) {
        for (const auto& e : entries_) {
            // Symbol — primary text; a pinned symbol in the accent colour
            p.setPen(QColor(e.pinned ? ui::colors::AMBER() : ui::colors::WHITE()));
            p.drawText(QPointF(x, text_y), e.symbol);
            x += fm.horizontalAdvance(e.symbol) + kSegmentGap;

            // Price — muted
            const QString price_str = price_text(e.price);
            p.setPen(QColor(ui::colors::GRAY()));
            p.drawText(QPointF(x, text_y), price_str);
            x += fm.horizontalAdvance(price_str) + kSegmentGap;

            // Change — green / red
            const QString change_str = ui::formatting::format_percent(e.change, 2, true);
            p.setPen(QColor(ui::change_color(e.change)));
            p.drawText(QPointF(x, text_y), change_str);
            x += fm.horizontalAdvance(change_str) + kItemSpacing;
        }
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// Click → chart, drag → symbol
// ─────────────────────────────────────────────────────────────────────────────

int TickerBar::entry_at(double x) const {
    if (total_width_ <= 0 || entry_widths_.size() != entries_.size())
        return -1;
    // paintEvent lays entries out from x = -offset_, repeating every
    // total_width_ pixels; fold the point back into one pass and walk it.
    double pos = std::fmod(offset_ + x, static_cast<double>(total_width_));
    if (pos < 0)
        pos += total_width_;
    for (int i = 0; i < entries_.size(); ++i) {
        if (pos < entry_widths_[i])
            return i;
        pos -= entry_widths_[i];
    }
    return -1;
}

void TickerBar::mousePressEvent(QMouseEvent* event) {
    const int i = event->button() == Qt::LeftButton ? entry_at(event->position().x()) : -1;
    pressed_symbol_ = i >= 0 ? entries_[i].symbol : QString();
    press_pos_ = event->position().toPoint();
    if (pressed_symbol_.isEmpty())
        QWidget::mousePressEvent(event);
}

void TickerBar::mouseMoveEvent(QMouseEvent* event) {
    if (pressed_symbol_.isEmpty() || !(event->buttons() & Qt::LeftButton) ||
        (event->position().toPoint() - press_pos_).manhattanLength() < QApplication::startDragDistance())
        return;
    // A drag: send the symbol to any panel (or onto this banner to pin it).
    SymbolRef ref;
    ref.symbol = std::exchange(pressed_symbol_, QString());
    dragging_ = true; // QDrag::exec runs the drag to its end
    symbol_dnd::startSymbolDrag(this, ref);
    dragging_ = false;
}

void TickerBar::mouseReleaseEvent(QMouseEvent* event) {
    const QString sym = std::exchange(pressed_symbol_, QString());
    // The tape moved under the press: open what was pressed, not what is
    // under the cursor now.
    if (event->button() == Qt::LeftButton && !sym.isEmpty())
        screens::MarketChartDialog::show_for(sym, QString(), this);
    QWidget::mouseReleaseEvent(event);
}

} // namespace finterm::ui
