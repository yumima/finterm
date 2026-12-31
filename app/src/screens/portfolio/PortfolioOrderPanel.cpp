// src/screens/portfolio/PortfolioOrderPanel.cpp
#include "screens/portfolio/PortfolioOrderPanel.h"

#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"

#include <QColor>
#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <cmath>

namespace finterm::screens {

PortfolioOrderPanel::PortfolioOrderPanel(QWidget* parent) : QWidget(parent) {
    setObjectName("PortfolioOrderPanel");
    // A plain QWidget subclass does NOT paint a stylesheet `background` unless
    // this attribute is set — without it the panel was see-through over the
    // holdings table behind it. This is the core "transparent popup" fix.
    setAttribute(Qt::WA_StyledBackground, true);
    setFixedWidth(200);

    // Lift the overlay off the table so it reads as a distinct panel.
    auto* shadow = new QGraphicsDropShadowEffect(this);
    shadow->setBlurRadius(28);
    // Panel docks to the LEFT of the content (right of the heatmap), so the
    // shadow falls to the right, over the table it overlays.
    shadow->setXOffset(6);
    shadow->setYOffset(0);
    shadow->setColor(QColor(0, 0, 0, 170));
    setGraphicsEffect(shadow);

    build_ui();
}

void PortfolioOrderPanel::build_ui() {
    // Scope the background to the panel itself (#id) so it paints solid over
    // the table without cascading onto child widgets. update_tabs() recolors
    // the left accent to the active side.
    setStyleSheet(QString("#PortfolioOrderPanel { background:%1; border:1px solid %2;"
                          " border-left:3px solid %3; }")
                      .arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_MED(), ui::colors::POSITIVE()));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(10);

    // Header + close
    auto* header_row = new QHBoxLayout;
    auto* title = new QLabel("ORDER ENTRY");
    title->setStyleSheet(
        QString("color:%1; font-size:12px; font-weight:700; letter-spacing:1px;").arg(ui::colors::POSITIVE()));
    header_row->addWidget(title);
    header_row->addStretch();

    // "\u00d7" (\u00d7) renders in every font; the heavy \u2715 (U+2715) used before fell
    // back to a tofu box/dot in fonts that lack it \u2014 which is what made the
    // close affordance read as a "dot" instead of an obvious X.
    close_btn_ = new QPushButton("\u00d7");
    close_btn_->setFixedSize(20, 20);
    close_btn_->setCursor(Qt::PointingHandCursor);
    close_btn_->setToolTip("Close");
    close_btn_->setStyleSheet(QString("QPushButton { background:%5; border:1px solid %6; border-radius:3px; color:%1; "
                                      "  font-size:18px; font-weight:700; }"
                                      "QPushButton:hover { background:%3; border-color:%4; color:%2; }")
                                  .arg(ui::colors::TEXT_ACTION(), ui::colors::TEXT_PRIMARY()).arg(finterm::ui::colors::BG_ACTION_HOVER()).arg(finterm::ui::colors::TEXT_SECONDARY())
                                  .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION()));
    connect(close_btn_, &QPushButton::clicked, this, &PortfolioOrderPanel::close_requested);
    header_row->addWidget(close_btn_);

    layout->addLayout(header_row);

    // Side toggle: BUY | SELL
    auto* side_row = new QHBoxLayout;
    side_row->setSpacing(0);

    buy_tab_ = new QPushButton("BUY");
    buy_tab_->setFixedHeight(26);
    buy_tab_->setCursor(Qt::PointingHandCursor);
    buy_tab_->setCheckable(true);
    buy_tab_->setChecked(true);
    side_row->addWidget(buy_tab_);

    sell_tab_ = new QPushButton("SELL");
    sell_tab_->setFixedHeight(26);
    sell_tab_->setCursor(Qt::PointingHandCursor);
    sell_tab_->setCheckable(true);
    side_row->addWidget(sell_tab_);

    // Both tabs route through set_side() so a user click and a programmatic
    // open (on_buy_requested / on_sell_requested) take the exact same path —
    // there is one place that writes side_ and one place that repaints from it.
    connect(buy_tab_, &QPushButton::clicked, this, [this]() { set_side(QStringLiteral("BUY")); });
    connect(sell_tab_, &QPushButton::clicked, this, [this]() { set_side(QStringLiteral("SELL")); });

    layout->addLayout(side_row);

    // Selected holding info
    symbol_label_ = new QLabel;
    symbol_label_->setStyleSheet(QString("color:%1; font-size:16px; font-weight:700;").arg(ui::colors::CYAN()));
    layout->addWidget(symbol_label_);

    auto add_info = [&](QLabel*& lbl, const QString& prefix) {
        auto* row = new QHBoxLayout;
        auto* lab = new QLabel(prefix);
        lab->setStyleSheet(QString("color:%1; font-size:12px;").arg(ui::colors::TEXT_SECONDARY()));
        row->addWidget(lab);
        lbl = new QLabel("--");
        lbl->setAlignment(Qt::AlignRight);
        lbl->setStyleSheet(QString("color:%1; font-size:12px; font-weight:600;").arg(ui::colors::TEXT_PRIMARY()));
        row->addWidget(lbl);
        layout->addLayout(row);
    };

    add_info(price_label_, "PRICE");
    add_info(qty_label_, "QTY HELD");
    add_info(mv_label_, "MKT VAL");

    // Submit button — label and colour come from update_submit().
    submit_btn_ = new QPushButton;
    submit_btn_->setFixedHeight(32);
    submit_btn_->setCursor(Qt::PointingHandCursor);
    connect(submit_btn_, &QPushButton::clicked, this, [this]() {
        if (side_ == "BUY")
            emit buy_submitted();
        else
            emit sell_submitted();
    });
    layout->addWidget(submit_btn_);

    layout->addStretch();

    // Footer note
    auto* note = new QLabel("Orders are recorded\nin your portfolio");
    note->setWordWrap(true);
    note->setAlignment(Qt::AlignCenter);
    note->setStyleSheet(QString("color:%1; font-size:12px;").arg(ui::colors::TEXT_SECONDARY()));
    layout->addWidget(note);

    update_tabs();
    update_submit();
}

void PortfolioOrderPanel::update_tabs() {
    const bool is_buy = (side_ == "BUY");
    const char* active_color = is_buy ? ui::colors::POSITIVE : ui::colors::NEGATIVE;

    // A checkable QPushButton toggles itself *before* clicked() reaches our
    // handler, so re-assert both states from side_ rather than trusting them.
    // Block signals: setChecked() on a checkable button emits toggled(), and
    // we are frequently called from inside a clicked() handler.
    QSignalBlocker buy_block(buy_tab_);
    QSignalBlocker sell_block(sell_tab_);
    buy_tab_->setChecked(is_buy);
    sell_tab_->setChecked(!is_buy);

    // Segmented BUY|SELL: the active side is a solid filled button; the
    // inactive side stays clearly legible (raised fill + secondary text +
    // border) so it reads as a tappable toggle, not a disabled control.
    buy_tab_->setStyleSheet(QString("QPushButton { background:%1; color:%2; border:1px solid %3;"
                                    "  font-size:13px; font-weight:700; }")
                                .arg(is_buy ? ui::colors::POSITIVE() : ui::colors::BG_RAISED(),
                                     is_buy ? "#000" : ui::colors::TEXT_ACTION(),
                                     is_buy ? ui::colors::POSITIVE() : ui::colors::BORDER_ACTION()));
    sell_tab_->setStyleSheet(QString("QPushButton { background:%1; color:%2; border:1px solid %3;"
                                     "  font-size:13px; font-weight:700; }")
                                 .arg(!is_buy ? ui::colors::NEGATIVE() : ui::colors::BG_RAISED(),
                                      !is_buy ? ui::colors::TEXT_ON_ACCENT() : ui::colors::TEXT_ACTION(),
                                      !is_buy ? ui::colors::NEGATIVE() : ui::colors::BORDER_ACTION()));

    // Recolor the panel's left accent to match the active side.
    setStyleSheet(QString("#PortfolioOrderPanel { background:%1; border:1px solid %2;"
                          " border-left:3px solid %3; }")
                      .arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_MED(), active_color));
}

void PortfolioOrderPanel::update_submit() {
    const bool is_buy = (side_ == "BUY");
    submit_btn_->setText(QString("OPEN %1 ORDER").arg(side_));
    submit_btn_->setStyleSheet(
        QString("QPushButton { background:%1; color:%2; border:none;"
                "  font-size:12px; font-weight:700; letter-spacing:0.5px; }"
                "QPushButton:hover { opacity:0.9; }")
            .arg(is_buy ? ui::colors::POSITIVE() : ui::colors::NEGATIVE(), ui::colors::TEXT_ON_ACCENT()));
}

void PortfolioOrderPanel::set_holding(const portfolio::HoldingWithQuote* holding) {
    holding_ = holding;
    update_display();
}

void PortfolioOrderPanel::set_currency(const QString& currency) {
    currency_ = currency;
}

void PortfolioOrderPanel::set_side(const QString& side) {
    // Previously this synthesised button clicks (buy_tab_->click(), then
    // sell_tab_->click() for SELL) to "trigger the styling". That routed a
    // SELL open through a transient BUY state, and — because the submit
    // button was only ever restyled by update_display(), which early-returns
    // when no holding is selected — left the button reading "OPEN SELL ORDER"
    // after clicking BUY (and vice versa). Write the state, then repaint.
    side_ = (side.compare("SELL", Qt::CaseInsensitive) == 0) ? QStringLiteral("SELL") : QStringLiteral("BUY");
    update_tabs();
    update_submit();
}

void PortfolioOrderPanel::update_display() {
    if (!holding_) {
        symbol_label_->setText("--");
        price_label_->setText("--");
        qty_label_->setText("--");
        mv_label_->setText("--");
        return;
    }

    symbol_label_->setText(holding_->symbol);
    // No price → "—" (see HoldingWithQuote::price_known), never "nan" or 0.
    price_label_->setText(holding_->price_known ? QString::number(holding_->current_price, 'f', 2)
                                                : ui::formatting::placeholder());
    qty_label_->setText(
        QString::number(holding_->quantity, 'f', holding_->quantity == std::floor(holding_->quantity) ? 0 : 2));
    mv_label_->setText(holding_->valued()
                           ? QString("%1 %2").arg(currency_).arg(QString::number(holding_->market_value, 'f', 2))
                           : ui::formatting::placeholder());
}

} // namespace finterm::screens
