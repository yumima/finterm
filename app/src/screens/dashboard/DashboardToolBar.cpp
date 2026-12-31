#include "screens/dashboard/DashboardToolBar.h"

#include "ui/theme/Theme.h"
#include "ui/theme/ThemeManager.h"

#include <QHBoxLayout>
#include <QPalette>
#include <QStyle>

namespace {

void apply_solid_background(QWidget* widget, const QColor& color) {
    if (!widget)
        return;

    widget->setAttribute(Qt::WA_StyledBackground, true);
    widget->setAutoFillBackground(true);

    QPalette pal = widget->palette();
    pal.setColor(QPalette::Window, color);
    widget->setPalette(pal);
}

} // namespace

namespace finterm::screens {

DashboardToolBar::DashboardToolBar(QWidget* parent) : QWidget(parent) {
    setFixedHeight(26);
    setObjectName("dashToolBar");
    apply_solid_background(this, QColor(ui::colors::BG_SURFACE()));

    auto* hl = new QHBoxLayout(this);
    hl->setContentsMargins(12, 0, 12, 0);
    hl->setSpacing(0);

    left_container_ = new QWidget(this);
    left_container_->setObjectName("dtLeftContainer");
    apply_solid_background(left_container_, QColor(ui::colors::BG_SURFACE()));
    auto* left = left_container_;
    auto* ll = new QHBoxLayout(left);
    ll->setContentsMargins(0, 0, 0, 0);
    ll->setSpacing(8);

    auto make_sep = [&](QBoxLayout* layout) {
        auto* s = new QLabel("|");
        s->setObjectName("dtSep");
        layout->addWidget(s);
    };

    auto* brand = new QLabel("FINTERM");
    brand->setObjectName("dtBrand");
    ll->addWidget(brand);

    make_sep(ll);

    clock_btn_ = new QPushButton;
    clock_btn_->setObjectName("dtClock");
    clock_btn_->setFlat(true);
    clock_btn_->setCursor(Qt::PointingHandCursor);
    clock_btn_->setToolTip("Click to toggle UTC / local time");
    connect(clock_btn_, &QPushButton::clicked, this, [this]() {
        clock_is_utc_ = !clock_is_utc_;
        update_clock();
    });
    ll->addWidget(clock_btn_);
    update_clock();

    make_sep(ll);

    widget_count_ = new QLabel("0 WIDGETS");
    widget_count_->setObjectName("dtWidgetCount");
    ll->addWidget(widget_count_);

    hl->addWidget(left);
    hl->addStretch();

    right_container_ = new QWidget(this);
    right_container_->setObjectName("dtRightContainer");
    apply_solid_background(right_container_, QColor(ui::colors::BG_SURFACE()));
    auto* right = right_container_;
    auto* rl = new QHBoxLayout(right);
    rl->setContentsMargins(0, 0, 0, 0);
    rl->setSpacing(4);

    compact_btn_ = new QPushButton("COMPACT");
    compact_btn_->setFixedHeight(20);
    compact_btn_->setObjectName("dtBtn");
    connect(compact_btn_, &QPushButton::clicked, this, &DashboardToolBar::toggle_compact_clicked);
    rl->addWidget(compact_btn_);

    pulse_btn_ = new QPushButton("PULSE");
    pulse_btn_->setFixedHeight(20);
    pulse_btn_->setObjectName("dtBtn");
    connect(pulse_btn_, &QPushButton::clicked, this, &DashboardToolBar::toggle_pulse_clicked);
    rl->addWidget(pulse_btn_);

    make_sep(rl);

    auto* add_btn = new QPushButton("+ ADD");
    add_btn->setFixedHeight(20);
    add_btn->setObjectName("dtAddBtn");
    connect(add_btn, &QPushButton::clicked, this, &DashboardToolBar::add_widget_clicked);
    rl->addWidget(add_btn);

    auto* save_btn = new QPushButton("SAVE");
    save_btn->setFixedHeight(20);
    save_btn->setObjectName("dtBtn");
    connect(save_btn, &QPushButton::clicked, this, &DashboardToolBar::save_layout_clicked);
    rl->addWidget(save_btn);

    auto* reset_btn = new QPushButton("RESET");
    reset_btn->setFixedHeight(20);
    reset_btn->setObjectName("dtResetBtn");
    connect(reset_btn, &QPushButton::clicked, this, &DashboardToolBar::reset_layout_clicked);
    rl->addWidget(reset_btn);

    hl->addWidget(right);

    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::theme_changed, this,
            [this](const ui::ThemeTokens&) { refresh_theme(); });

    connect(&clock_timer_, &QTimer::timeout, this, &DashboardToolBar::update_clock);
    clock_timer_.start(1000);

    refresh_theme();
}

void DashboardToolBar::set_in_tab_row(bool on) {
    if (in_tab_row_ == on)
        return;
    in_tab_row_ = on;
    if (on) {
        // The tab row's height, and room after the tab label.
        setMinimumHeight(0);
        setMaximumHeight(QWIDGETSIZE_MAX);
        layout()->setContentsMargins(16, 0, 8, 0);
    } else {
        setFixedHeight(26);
        layout()->setContentsMargins(12, 0, 12, 0);
    }
    // One stylesheet covers both modes (the [inTabRow] selector): switching
    // re-polishes this widget alone, not a setStyleSheet over every child —
    // it happens on every show and hide of the dashboard.
    setAutoFillBackground(!on);
    setProperty("inTabRow", on);
    style()->unpolish(this);
    style()->polish(this);
    update();
}

void DashboardToolBar::refresh_theme() {
    // A restyle re-polishes every child — only when the theme changed (it ran
    // on every show; see the per-show restyle cost on the dashboard).
    const QString key =
        QString::fromLatin1(ui::colors::BG_SURFACE()) + ui::colors::AMBER() + ui::colors::TEXT_PRIMARY();
    if (key == applied_theme_key_)
        return;
    applied_theme_key_ = key;

    // The bar paints its own background (none in the tab row); the
    // containers are transparent over it.
    const QColor surface(ui::colors::BG_SURFACE());
    apply_solid_background(this, surface);
    setAutoFillBackground(!in_tab_row_);
    for (QWidget* w : {left_container_, right_container_}) {
        w->setAutoFillBackground(false);
        w->setAttribute(Qt::WA_StyledBackground, true);
    }
    const QString tmpl = QStringLiteral(
        "#dashToolBar { background:%1; border-bottom:1px solid %2; }"
        "#dashToolBar[inTabRow=\"true\"] { background:transparent; border:none; }"
        "#dtLeftContainer, #dtRightContainer { background:transparent; }"
        "#dtSep { color:%3; background:transparent; }"
        "#dtBrand { color:%9; font-weight:bold; letter-spacing:1px; background:transparent; }"
        "QPushButton#dtClock { color:%5; background:transparent; border:none; padding:0; "
        "text-align:left; }"
        "QPushButton#dtClock:hover { color:%9; }"
        "#dtWidgetCount { color:%6; font-weight:bold; background:transparent; }"
        "#dtBtn { background:%13; border:1px solid %14; border-radius:3px; color:%5; padding:0 10px; font-weight:bold; }"
        "#dtBtn:hover { background:%15; color:%9; border-color:%10; }"
        "#dtAddBtn { background:%7; border:1px solid %11; color:%4; padding:0 10px; font-weight:bold; }"
        "#dtAddBtn:hover { background:%8; color:%9; border-color:%10; }"
        "#dtResetBtn { background:%7; border:1px solid %12; color:%12; padding:0 10px; font-weight:bold; }"
        "#dtResetBtn:hover { background:%8; color:%9; border-color:%10; }");
    setStyleSheet(tmpl.arg(ui::colors::BG_SURFACE())     // %1
                      .arg(ui::colors::BORDER_DIM())     // %2
                      .arg(ui::colors::BORDER_BRIGHT())  // %3
                      .arg(ui::colors::AMBER())          // %4
                      .arg(ui::colors::TEXT_ACTION())    // %5
                      .arg(ui::colors::CYAN())           // %6
                      .arg(ui::colors::BG_RAISED())      // %7
                      .arg(ui::colors::BG_HOVER())       // %8
                      .arg(ui::colors::TEXT_PRIMARY())   // %9
                      .arg(ui::colors::TEXT_SECONDARY()) // %10
                      .arg(ui::colors::AMBER())          // %11
                      .arg(ui::colors::NEGATIVE())       // %12
                      .arg(ui::colors::BG_ACTION())      // %13
                      .arg(ui::colors::BORDER_ACTION())  // %14
                      .arg(ui::colors::BG_ACTION_HOVER())); // %15

    // Force child containers to re-evaluate their background after stylesheet change.
    // Without this, Qt may repaint them with the default palette grey on show events.
    auto repolish = [](QWidget* w) {
        if (!w)
            return;
        w->style()->unpolish(w);
        w->style()->polish(w);
        w->update();
    };
    repolish(left_container_);
    repolish(right_container_);
    repolish(this);
}

void DashboardToolBar::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    refresh_theme();
}

void DashboardToolBar::update_clock() {
    const QDateTime now = clock_is_utc_ ? QDateTime::currentDateTimeUtc() : QDateTime::currentDateTime();
    const char* suffix = clock_is_utc_ ? " UTC" : " LOCAL";
    clock_btn_->setText(now.toString("yyyy-MM-dd HH:mm:ss") + QString::fromLatin1(suffix));
}

void DashboardToolBar::set_widget_count(int count) {
    widget_count_->setText(QString("%1 WIDGETS").arg(count));
}

} // namespace finterm::screens
