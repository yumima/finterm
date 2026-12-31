// src/ui/widgets/PageBar.cpp
#include "ui/widgets/PageBar.h"

#include "ui/theme/Theme.h"
#include "ui/theme/ThemeManager.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>

namespace finterm::ui {

PageBar::PageBar(Style style, const QString& title, QWidget* parent) : QWidget(parent), style_(style) {
    setObjectName(QStringLiteral("pageBar"));
    setAttribute(Qt::WA_StyledBackground, true);
    setFixedHeight(style_ == Style::Header ? 36 : 32);
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 1); // the bottom border
    scroll_ = new QScrollArea(this);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setWidgetResizable(true);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll_->setFocusPolicy(Qt::NoFocus);
    scroll_->viewport()->installEventFilter(this);
    root->addWidget(scroll_);
    row_ = new QWidget;
    layout_ = new QHBoxLayout(row_);
    layout_->setContentsMargins(12, 0, 12, 0);
    layout_->setSpacing(6);
    if (!title.isEmpty()) {
        auto* label = new QLabel(title, row_);
        label->setObjectName(QStringLiteral("pbTitle"));
        layout_->addWidget(label);
        layout_->addSpacing(8);
    }
    first_page_ = layout_->count();
    layout_->addStretch(1);
    scroll_->setWidget(row_);

    connect(&ThemeManager::instance(), &ThemeManager::theme_changed, this,
            [this](const ThemeTokens&) { refresh_theme(); });
    refresh_theme();
}

void PageBar::add_page(const QString& id, const QString& text, const QString& tooltip, bool step) {
    if (step) {
        auto* arrow = new QLabel(QStringLiteral("›"), row_);
        arrow->setObjectName(QStringLiteral("pbStep"));
        layout_->insertWidget(layout_->count() - 1, arrow);
    }
    auto* b = new QPushButton(text, row_);
    b->setObjectName(style_ == Style::Header ? QStringLiteral("pbPage") : QStringLiteral("pbTab"));
    b->setProperty("page_id", id);
    b->setCheckable(true);
    b->setChecked(id == current_);
    b->setFixedHeight(22);
    b->setCursor(Qt::PointingHandCursor);
    b->setToolTip(tooltip);
    b->setAccessibleDescription(tooltip);
    connect(b, &QPushButton::clicked, this, [this, id]() {
        set_current(id); // also undoes the un-check of a click on the lit page
        emit page_selected(id);
    });
    layout_->insertWidget(layout_->count() - 1, b);
    buttons_.append(b);
}

void PageBar::add_rule() {
    auto* rule = new QFrame(row_);
    rule->setObjectName(QStringLiteral("pbRule"));
    rule->setFixedSize(17, 18); // 1 px drawn, 8 px clear on each side (its margin)
    layout_->insertWidget(layout_->count() - 1, rule);
}

void PageBar::clear() {
    while (layout_->count() > first_page_ + 1) {
        QLayoutItem* item = layout_->takeAt(first_page_);
        if (QWidget* w = item->widget()) {
            w->hide();
            w->deleteLater(); // may be the button whose click brought us here
        }
        delete item;
    }
    buttons_.clear();
    current_.clear();
}

void PageBar::set_current(const QString& id) {
    current_ = id;
    for (QPushButton* b : buttons_) {
        const bool on = b->property("page_id").toString() == id;
        b->setChecked(on);
        if (on) // once the row is laid out
            QTimer::singleShot(0, b, [this, b]() { scroll_->ensureWidgetVisible(b, 24, 0); });
    }
}

QStringList PageBar::page_ids() const {
    QStringList ids;
    for (const QPushButton* b : buttons_)
        ids << b->property("page_id").toString();
    return ids;
}

bool PageBar::eventFilter(QObject* watched, QEvent* event) {
    if (watched == scroll_->viewport() && event->type() == QEvent::Wheel) {
        const QPoint d = static_cast<QWheelEvent*>(event)->angleDelta();
        QScrollBar* bar = scroll_->horizontalScrollBar();
        bar->setValue(bar->value() - (d.x() != 0 ? d.x() : d.y()));
        return true;
    }
    return QWidget::eventFilter(watched, event);
}

void PageBar::refresh_theme() {
    using namespace colors;
    const QString ground = style_ == Style::Header ? QString(BG_RAISED()) : QString(BG_BASE());
    setStyleSheet(QString("QWidget#pageBar{background:%1;border-bottom:1px solid %2;}"
                          "QScrollArea,QScrollArea>QWidget>QWidget{background:%1;border:none;}")
                      .arg(ground, BORDER_MED()) +
                  QString("QLabel{background:transparent;border:none;font-family:'%1';font-size:%2px;}"
                          "QLabel#pbTitle{color:%3;font-weight:700;%6}"
                          "QLabel#pbStep{color:%4;}"
                          "QFrame#pbRule{background:%5;margin:0 8px;border:none;}")
                      .arg(fonts::DATA_FAMILY())
                      .arg(fonts::font_px(-3))
                      .arg(TEXT_PRIMARY(), TEXT_TERTIARY(), BORDER_BRIGHT(), HEADING_MARK) +
                  // Every page is a box; the open one is filled amber in a header, tinted amber in the row below.
                  QString("QPushButton{ background:%7; border:1px solid %8; border-radius:3px; color:%3;padding:0 8px;"
                          "font-family:'%1';font-size:%2px;}"
                          "QPushButton:hover:!checked{background:%4;border-color:%5;color:%6;}")
                      .arg(fonts::DATA_FAMILY())
                      .arg(fonts::font_px(-3))
                      .arg(TEXT_ACTION(), BG_ACTION_HOVER(), TEXT_SECONDARY(),
                           TEXT_PRIMARY())
                      .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION()) +
                  QString("QPushButton#pbPage{font-weight:700;}"
                          "QPushButton#pbPage:checked{background:%1;color:%2;border-color:%1;}"
                          "QPushButton#pbTab:checked{background:%3;color:%1;border-color:%1;font-weight:700;}")
                      .arg(AMBER(), TEXT_ON_ACCENT(), ACCENT_BG()));
}

} // namespace finterm::ui
