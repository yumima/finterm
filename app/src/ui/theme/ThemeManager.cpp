#include "ui/theme/ThemeManager.h"

#include "core/logging/Logger.h"
#include "ui/theme/QssSlots.h"

#include <QApplication>
#include <QGuiApplication>
#include <QPalette>
#include <QStyleHints>
#include <QToolTip>
#include <QWidget>

namespace finterm::ui {

// ---------------------------------------------------------------------------
// Built-in theme preset definitions
// ---------------------------------------------------------------------------

const ThemeTokens THEME_OBSIDIAN = {
    .name = "Obsidian",
    .bg_base = "#080808",
    .bg_surface = "#0a0a0a",
    .bg_raised = "#111111",
    .bg_hover = "#161616",
    .border_dim = "#1a1a1a",
    .border_med = "#222222",
    .border_bright = "#3a3a3a",
    .border_action = "#626262",
    .bg_action = "#1c1c1c",
    .bg_action_hover = "#333333",
    .text_primary = "#e5e5e5",
    .text_secondary = "#8a8a8a",
    // Contrast floors, not aesthetic choices. Against the #0a0a0a ground the
    // previous values measured 2.53:1 and 1.91:1 — WCAG asks 4.5:1 for body
    // text and 3:1 even for large text, so both failed for ANY text. They were
    // used for captions, footnotes and the lines explaining where a number came
    // from, which is exactly the text a reader needs when they doubt a figure.
    //
    // Raised to clear 3:1 while keeping the hierarchy visible:
    //   primary   #e5e5e5  15.72:1
    //   action    #e5e5e5  15.7:1   (anything to click that is not selected)
    //   secondary #8a8a8a   5.7:1   (captions, labels: only read)
    //   tertiary  #7f7f7f   4.9:1
    //   dim       #666666   3.45:1  (not available)
    .text_tertiary = "#7f7f7f",
    .text_dim = "#666666",
    .text_action = "#e5e5e5",
    .text_nav = "#c8c8c8",
    .accent = "#d97706",
    .accent_dim = "#78350f",
    .accent_hover = "#f28507",
    .text_on_accent = "#0a0a0a", // 6.2:1 on the accent; white is 3.2:1
    .icon_dim = "#808080",
    .icon_hover = "#e5e5e5",
    .positive = "#16a34a",
    .positive_dim = "#14532d",
    .negative = "#e5403f", // #dc2626 is 4.1:1 on black, under the 4.5:1 of small text
    .negative_dim = "#7f1d1d",
    .warning = "#ca8a04",
    .info = "#3b82f6",
    .cyan = "#0891b2",
    .accent_bg = "#241600",
    .positive_bg = "#0a1a0f",
    .negative_bg = "#1a0a0a",
    .row_alt = "#0c0c0c",
    .font_family = "'Consolas','Courier New',monospace",
    .font_size_base = 14,
    .chart_colors = {"#d97706", "#0891b2", "#16a34a", "#dc2626", "#2563eb", "#ca8a04"},
    .success = "#16a34a",
    .danger = "#e5403f",
    // amber, sky, purple, pink, blue, tan, periwinkle, magenta, cyan, orange, lavender,
    // yellow: twelve distinct hues on a near-black ground, none of them green or red.
    .chart_palette = {"#f5ae39", "#3fb1ea", "#9c51cc", "#ffb8df", "#4680f1", "#b98749", "#b7c9fc", "#e45cbe",
                      "#5ed9e6", "#f67f2f", "#b7a1f5", "#f0d947"},
    .chart_neutral = "#3d3d3d",
    .seq_low = "#142a41",
    .seq_high = "#78c7fd",
};

// ---------------------------------------------------------------------------
// ThemeManager implementation
// ---------------------------------------------------------------------------

ThemeManager::ThemeManager() : QObject(nullptr), current_(THEME_OBSIDIAN) {}

ThemeManager& ThemeManager::instance() {
    static ThemeManager inst;
    return inst;
}

void ThemeManager::apply_theme(const QString& /*name*/) {
    current_ = THEME_OBSIDIAN;
    rebuild_and_apply();
}

void ThemeManager::apply_density(const QString& density) {
    if (density == "Compact")
        density_pad_ = 2;
    else if (density == "Comfortable")
        density_pad_ = 8;
    else
        density_pad_ = 4;

    rebuild_and_apply();
}

QString ThemeManager::current_theme_name() const {
    return QString(current_.name);
}

QStringList ThemeManager::available_densities() {
    return {"Compact", "Default", "Comfortable"};
}

void ThemeManager::rebuild_and_apply() {
    LOG_INFO("ThemeManager", QString("rebuild_and_apply: font=%1 size=%2px density_pad=%3")
                                 .arg(font_family_)
                                 .arg(font_size_px_)
                                 .arg(density_pad_));

    QFont f(font_family_);
    f.setStyleHint(QFont::Monospace);
    f.setPixelSize(font_size_px_);
    if (qApp->font() != f) {
        LOG_INFO("ThemeManager", "Applying new QFont to qApp");
        qApp->setFont(f);
    }

    // Many per-widget stylesheets hardcode font-family:'Consolas'/'Courier New'
    // (the historical default), which bypasses the user's configured font and,
    // on systems without Consolas, falls back to an unrelated monospace. Remap
    // those family names to the configured family so the Settings font choice
    // takes effect app-wide without editing every call site. Only when a real
    // single family is configured — the default value is a fontconfig-style
    // comma list, which isn't a valid substitution target.
    if (!font_family_.isEmpty() && !font_family_.contains(QLatin1Char(','))) {
        QFont::insertSubstitution(QStringLiteral("Consolas"), font_family_);
        QFont::insertSubstitution(QStringLiteral("Courier New"), font_family_);
    }

    QString qss = build_global_qss();
    LOG_INFO("ThemeManager", QString("Global QSS length: %1 chars").arg(qss.length()));
    if (qss != cached_qss_) {
        LOG_INFO("ThemeManager", "QSS changed — calling qApp->setStyleSheet()");
        cached_qss_ = qss;
        qApp->setStyleSheet(qss);
        LOG_INFO("ThemeManager", "qApp->setStyleSheet() complete");
    } else {
        LOG_INFO("ThemeManager", "QSS unchanged — skipping setStyleSheet");
    }

    // Tooltip colors via palette, not QSS.
    //
    // The QSS-only fix (`QToolTip { background-color: …; }`) doesn't actually
    // win against the broader `QFrame { background: transparent }` rule on
    // every Qt/Linux/Wayland combination — QTipLabel inherits QFrame and the
    // cascade ordering is ambiguous in practice. QTipLabel's paintEvent
    // reads QPalette::ToolTipBase / ToolTipText directly, so writing them
    // here bypasses the QSS argument entirely and lands an opaque tooltip
    // on every platform we care about.
    QPalette tip_pal = QToolTip::palette();
    tip_pal.setColor(QPalette::ToolTipBase, QColor(current_.bg_surface));
    tip_pal.setColor(QPalette::ToolTipText, QColor(current_.text_primary));
    QToolTip::setPalette(tip_pal);

    // The application palette, complete and from the theme. Most widgets are
    // coloured by the QSS above; the palette is what paints everything the QSS
    // doesn't reach — and the window title bar. On Wayland (GNOME has no
    // server-side decorations) Qt draws the bar itself: its "bradient"
    // decoration fills it with the palette's Window and writes the title in
    // WindowText, so Qt's light default put "finterm @ …" grey-on-white above
    // a black terminal. Every role is set, in every group, so no widget mixes a
    // themed background with a light-default text.
    {
        const QColor bg(current_.bg_base), surface(current_.bg_surface), raised(current_.bg_raised);
        const QColor text(current_.text_primary), muted(current_.text_tertiary), dim(current_.text_dim);
        const QColor accent(current_.accent), on_accent(current_.text_on_accent);
        QPalette pal;
        for (const auto group : {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
            const bool off = group == QPalette::Disabled;
            pal.setColor(group, QPalette::Window, bg);
            pal.setColor(group, QPalette::WindowText, off ? dim : text);
            pal.setColor(group, QPalette::Base, surface);
            pal.setColor(group, QPalette::AlternateBase, QColor(current_.row_alt));
            pal.setColor(group, QPalette::Text, off ? dim : text);
            pal.setColor(group, QPalette::PlaceholderText, muted);
            pal.setColor(group, QPalette::Button, raised);
            pal.setColor(group, QPalette::ButtonText, off ? dim : text);
            pal.setColor(group, QPalette::BrightText, on_accent);
            pal.setColor(group, QPalette::Highlight, off ? raised : accent);
            pal.setColor(group, QPalette::HighlightedText, off ? dim : on_accent);
            pal.setColor(group, QPalette::Link, QColor(current_.cyan));
            pal.setColor(group, QPalette::LinkVisited, QColor(current_.cyan));
            pal.setColor(group, QPalette::ToolTipBase, surface);
            pal.setColor(group, QPalette::ToolTipText, text);
            pal.setColor(group, QPalette::Light, QColor(current_.border_bright));
            pal.setColor(group, QPalette::Midlight, QColor(current_.border_med));
            pal.setColor(group, QPalette::Mid, QColor(current_.border_med));
            pal.setColor(group, QPalette::Dark, QColor(current_.border_dim));
            pal.setColor(group, QPalette::Shadow, bg);
        }
        if (pal != QGuiApplication::palette())
            QGuiApplication::setPalette(pal);
        // The "adwaita" decoration (Qt 6.8+, in the release kit; the system Qt
        // may have only bradient) ignores the palette and follows the colour
        // scheme: ask for the one the theme is.
        QGuiApplication::styleHints()->setColorScheme(bg.lightness() < 128 ? Qt::ColorScheme::Dark
                                                                           : Qt::ColorScheme::Light);
    }
    notifying_ = true;
    emit theme_changed(current_);
    notifying_ = false;
    emit appearance_settled();
    LOG_INFO("ThemeManager", "theme_changed emitted");
}

QssSlotFill ThemeManager::build_global_qss_fill() const {
    const auto& t = current_;
    const int p = density_pad_;      // padding px
    const int p2 = density_pad_ * 2; // double padding

    // SVG icons in this template are embedded as `data:` URIs whose colors are
    // URL-encoded `#hex` (i.e. `%23hex`). That `%23` token collides with the
    // slot syntax — `%23` would be read as "slot 23". We use unmistakable
    // sentinel tokens in the template (no `%` prefix → fill_qss_slots never
    // touches them) and rewrite them to the URL-encoded form afterwards. The
    // strokes are their own fixed colours (#80808080 is 50%-alpha grey), not
    // the icon_dim/icon_hover tokens.
    const QString tmpl = QString(R"(
        * {
            font-family: %15;
            font-size: %16px;
        }
        QWidget {
            background-color: %1;
            color: %2;
        }
        QScrollBar:vertical {
            background: transparent; width: 5px; margin: 0;
        }
        QScrollBar::handle:vertical { background: %3; min-height: 20px; }
        QScrollBar::handle:vertical:hover { background: %4; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
        QScrollBar:horizontal {
            background: transparent; height: 5px; margin: 0;
        }
        QScrollBar::handle:horizontal { background: %3; min-width: 20px; }
        QScrollBar::handle:horizontal:hover { background: %4; }
        QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
        QLineEdit, QTextEdit, QPlainTextEdit {
            background: %5; color: %2; border: 1px solid %6;
            padding: %7px %8px;
            selection-background-color: %9; selection-color: %1;
        }
        QLineEdit:focus, QTextEdit:focus, QPlainTextEdit:focus {
            border: 1px solid %4;
        }
        QPushButton {
            background: %23; color: %21; border: 1px solid %22; border-radius: 3px;
            padding: %7px %8px;
        }
        QPushButton:hover { background: %24; color: %2; border-color: %10; }
        QPushButton:pressed { background: %12; }
        QPushButton:disabled { background: %12; color: %13; border-color: %3; }
        QComboBox {
            background: %5; color: %2; border: 1px solid %6;
            padding: %7px %8px;
        }
        QComboBox::drop-down { border: none; width: 16px; }
        QComboBox QAbstractItemView {
            background: %5; color: %2; border: 1px solid %6;
            selection-background-color: %11;
        }
        QHeaderView::section {
            background: %5; color: %13; border: none;
            border-bottom: 1px solid %6; padding: %7px %8px;
            font-weight: 600;
        }
        QTableView, QTreeView, QListView {
            background: %1; alternate-background-color: %14;
            gridline-color: %11; border: none;
        }
        QTableView::item, QTreeView::item, QListView::item {
            padding: 1px %7px; border-bottom: 1px solid %11;
        }
        QTableView::item:selected, QTreeView::item:selected, QListView::item:selected {
            background: %12; color: %2;
        }
        QSplitter::handle { background: %6; }
        QSplitter::handle:hover { background: %4; }
        QTabBar::tab {
            background: %23; color: %21; border: 1px solid %22; border-radius: 3px;
            padding: %7px %8px; margin: 4px 6px 4px 0;
        }
        QTabBar::tab:hover { background: %24; color: %2; border-color: %10; }
        QTabBar::tab:selected { background: %25; color: %9; border-color: %9; }
        QTabBar::tab:disabled { background: %12; color: %13; border-color: %3; }
        /* QToolTip is re-asserted after the QFrame transparent rule below
           — QToolTip's internal widget (QTipLabel) inherits from
           QLabel → QFrame, so the broad `QFrame { background: transparent }`
           cascades into it and the tooltip renders see-through. We declare
           the actual QToolTip rule after that broader rule (~line 245)
           so it wins at same specificity. */
        QCheckBox { color: %21; }
        QCheckBox::indicator {
            width: 12px; height: 12px; border: 1px solid %22; background: %23;
        }
        QCheckBox::indicator:checked { background: %9; border-color: %9; }
        QProgressBar {
            background: %5; border: 1px solid %6; color: %13;
        }
        QProgressBar::chunk { background: %9; }
        QMenu { background: %5; color: %2; border: 1px solid %6; }
        QMenu::item:selected { background: %12; }
        QMenu::separator { background: %6; height: 1px; }

        QScrollArea { border: none; background: %1; }
        /* QFrame transparent background — EXCLUDE ADS classes that extend QFrame
           (CDockWidgetTab, CDockAreaTitleBar) because this app-level rule would
           override their widget-level styling from CDockManager, making tabs
           transparent and labels invisible. We use :!property selectors are not
           available, so we explicitly re-set ADS widgets after. */
        QFrame { background: transparent; border: none; }
        /* Re-assert ADS widget backgrounds AFTER the QFrame rule.
           In app-level QSS, later rules with more specific selectors win. */
        ads--CDockContainerWidget { background: %1; border: none; }
        ads--CDockAreaWidget { background: %1; border: none; }
        ads--CDockWidget { background: %1; border: none; }
        /* QToolTip re-assert — see the QFrame transparent rule above.
           Use background-color (not the shorthand) so the rule clearly
           overrides QFrame's transparent background without being mistaken
           for a background-image declaration. */
        QToolTip {
            background-color: %5; color: %2; border: 1px solid %6;
            padding: %7px %8px;
        }
        ads--CDockAreaTitleBar {
            background: %12;
            border-bottom: 1px solid %6;
            padding: 0px;
            min-height: 24px;
            max-height: 24px;
        }
        ads--CDockAreaWidget[focused="true"] ads--CDockAreaTitleBar {
            background: %12;
            border-bottom: 1px solid %9;
        }
        ads--CDockWidgetTab {
            background: %5;
            border: none;
            border-right: 1px solid %6;
            padding: 2px 8px;
            min-height: 22px;
            max-height: 22px;
        }
        ads--CDockWidgetTab[activeTab="true"] {
            background: %12;
            border-bottom: 2px solid %9;
            border-right: 1px solid %6;
        }
        ads--CDockWidgetTab[focused="true"] {
            background: %12;
            border-bottom: 2px solid %9;
            border-right: 1px solid %6;
        }
        ads--CDockWidgetTab QLabel {
            color: %21;
            font-size: 11px;
            font-weight: 600;
            background: transparent;
        }
        ads--CDockWidgetTab[activeTab="true"] QLabel { color: %2; }
        ads--CDockWidgetTab[focused="true"] QLabel { color: %2; }
        ads--CDockSplitter::handle { background-color: %6; }
        ads--CTitleBarButton {
            padding: 2px; max-width: 16px; max-height: 16px;
            min-width: 16px; min-height: 16px;
            background: transparent; border: none;
        }
        ads--CTitleBarButton:hover { background: %11; }
        ads--CAutoHideSideBar { background: %1; border: none; }
        QScrollArea#dockWidgetScrollArea { padding: 0px; border: none; }

        QTabWidget::pane { border: none; background: %1; }

        QSpinBox, QDoubleSpinBox {
            background: %5; color: %2; border: 1px solid %6;
            padding: %7px %8px;
        }
        QSpinBox:focus, QDoubleSpinBox:focus { border: 1px solid %4; }
        QSpinBox::up-button, QSpinBox::down-button,
        QDoubleSpinBox::up-button, QDoubleSpinBox::down-button {
            border: none; background: %11; width: 16px;
        }

        QTextBrowser {
            background: %1; color: %2; border: none; padding: 12px;
        }

        QToolButton {
            background: transparent; color: %21; border: none;
            padding: %7px %8px;
        }
        QToolButton:hover { background: %11; color: %2; }
        QToolButton:pressed { background: %12; }
        QToolButton:checked { background: %12; color: %9; border-bottom: 2px solid %9; }

        QRadioButton { color: %21; }
        QRadioButton::indicator {
            width: 12px; height: 12px; border: 1px solid %4;
            border-radius: 6px; background: %5;
        }
        QRadioButton::indicator:checked {
            background: %9; border-color: %9;
        }

        QGroupBox {
            border: 1px solid %6; margin-top: 12px;
            padding: %8px %7px; color: %10;
        }
        QGroupBox::title {
            subcontrol-origin: margin; left: 8px;
            padding: 0 4px; color: %2;
        }

        QSlider::groove:horizontal {
            height: 4px; background: %6; border-radius: 2px;
        }
        QSlider::handle:horizontal {
            width: 12px; height: 12px; margin: -4px 0;
            background: %9; border-radius: 6px;
        }
        QSlider::handle:horizontal:hover { background: %2; }

        QStatusBar { border: none; background: %1; padding: 0; }
        QToolBar { border: none; background: %1; spacing: 0; padding: 0; }

        /* ── ADS icon buttons ───────────────────────────────────────────── */
        #tabCloseButton {
            background: none; border: none; padding: 2px;
            width: 16px; height: 16px; min-width: 16px; min-height: 16px;
            max-width: 16px; max-height: 16px;
            image: url("data:image/svg+xml,<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'><line x1='4' y1='4' x2='12' y2='12' stroke='ZZICON_DIM_HASHZZ' stroke-width='1.5' stroke-linecap='round'/><line x1='12' y1='4' x2='4' y2='12' stroke='ZZICON_DIM_HASHZZ' stroke-width='1.5' stroke-linecap='round'/></svg>");
        }
        #tabCloseButton:hover {
            background: %11;
            image: url("data:image/svg+xml,<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'><line x1='4' y1='4' x2='12' y2='12' stroke='ZZICON_HOVER_HASHZZ' stroke-width='1.5' stroke-linecap='round'/><line x1='12' y1='4' x2='4' y2='12' stroke='ZZICON_HOVER_HASHZZ' stroke-width='1.5' stroke-linecap='round'/></svg>");
        }
        #tabCloseButton:pressed { background: %12; }
        ads--CDockWidgetTab[focused="true"] > #tabCloseButton:hover { background: %12; }
        #tabsMenuButton {
            background: none; border: none; padding: 2px;
            width: 16px; height: 16px; min-width: 16px; min-height: 16px;
            max-width: 16px; max-height: 16px;
            image: url("data:image/svg+xml,<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'><line x1='3' y1='5' x2='13' y2='5' stroke='ZZICON_DIM_HASHZZ' stroke-width='1.5' stroke-linecap='round'/><line x1='3' y1='8' x2='13' y2='8' stroke='ZZICON_DIM_HASHZZ' stroke-width='1.5' stroke-linecap='round'/><line x1='3' y1='11' x2='13' y2='11' stroke='ZZICON_DIM_HASHZZ' stroke-width='1.5' stroke-linecap='round'/></svg>");
        }
        #tabsMenuButton::menu-indicator { image: none; }
        #tabsMenuButton:hover {
            background: %11;
            image: url("data:image/svg+xml,<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'><line x1='3' y1='5' x2='13' y2='5' stroke='ZZICON_HOVER_HASHZZ' stroke-width='1.5' stroke-linecap='round'/><line x1='3' y1='8' x2='13' y2='8' stroke='ZZICON_HOVER_HASHZZ' stroke-width='1.5' stroke-linecap='round'/><line x1='3' y1='11' x2='13' y2='11' stroke='ZZICON_HOVER_HASHZZ' stroke-width='1.5' stroke-linecap='round'/></svg>");
        }
        #dockAreaCloseButton {
            background: none; border: none; padding: 2px;
            width: 16px; height: 16px; min-width: 16px; min-height: 16px;
            max-width: 16px; max-height: 16px;
            image: url("data:image/svg+xml,<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'><line x1='4' y1='4' x2='12' y2='12' stroke='ZZICON_DIM_HASHZZ' stroke-width='1.5' stroke-linecap='round'/><line x1='12' y1='4' x2='4' y2='12' stroke='ZZICON_DIM_HASHZZ' stroke-width='1.5' stroke-linecap='round'/></svg>");
        }
        #dockAreaCloseButton:hover {
            background: %11;
            image: url("data:image/svg+xml,<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'><line x1='4' y1='4' x2='12' y2='12' stroke='ZZICON_HOVER_HASHZZ' stroke-width='1.5' stroke-linecap='round'/><line x1='12' y1='4' x2='4' y2='12' stroke='ZZICON_HOVER_HASHZZ' stroke-width='1.5' stroke-linecap='round'/></svg>");
        }
        #detachGroupButton {
            background: none; border: none; padding: 2px;
            width: 16px; height: 16px; min-width: 16px; min-height: 16px;
            max-width: 16px; max-height: 16px;
            image: url("data:image/svg+xml,<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'><rect x='3' y='7' width='6' height='6' fill='none' stroke='ZZICON_DIM_HASHZZ' stroke-width='1.5' stroke-linejoin='round'/><polyline points='9,3 13,3 13,7' fill='none' stroke='ZZICON_DIM_HASHZZ' stroke-width='1.5' stroke-linecap='round' stroke-linejoin='round'/><line x1='8' y1='8' x2='13' y2='3' stroke='ZZICON_DIM_HASHZZ' stroke-width='1.5' stroke-linecap='round'/></svg>");
        }
        #detachGroupButton:hover {
            background: %11;
            image: url("data:image/svg+xml,<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'><rect x='3' y='7' width='6' height='6' fill='none' stroke='ZZICON_HOVER_HASHZZ' stroke-width='1.5' stroke-linejoin='round'/><polyline points='9,3 13,3 13,7' fill='none' stroke='ZZICON_HOVER_HASHZZ' stroke-width='1.5' stroke-linecap='round' stroke-linejoin='round'/><line x1='8' y1='8' x2='13' y2='3' stroke='ZZICON_HOVER_HASHZZ' stroke-width='1.5' stroke-linecap='round'/></svg>");
        }
        #dockAreaAutoHideButton, #dockAreaMinimizeButton {
            background: none; border: none; padding: 2px;
            width: 16px; height: 16px; min-width: 16px; min-height: 16px;
            max-width: 16px; max-height: 16px;
            image: url("data:image/svg+xml,<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'><line x1='3' y1='12' x2='13' y2='12' stroke='ZZICON_DIM_HASHZZ' stroke-width='1.5' stroke-linecap='round'/></svg>");
        }
        #dockAreaAutoHideButton:hover, #dockAreaMinimizeButton:hover {
            background: %11;
            image: url("data:image/svg+xml,<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'><line x1='3' y1='12' x2='13' y2='12' stroke='ZZICON_HOVER_HASHZZ' stroke-width='1.5' stroke-linecap='round'/></svg>");
        }
        /* ── Reusable object-name selectors ────────────────────────────── */
        #sectionTitle {
            color: %9; font-size: 13px; font-weight: 700;
            background: transparent; border: none; padding: 0;
        }
        #sectionHeader {
            color: %10; font-size: 11px; font-weight: 600;
            letter-spacing: 1px;
            background: transparent; border: none;
            border-bottom: 1px solid %6; padding-bottom: 4px;
        }
        #cardFrame {
            background: %5; border: 1px solid %6; border-radius: 6px;
            padding: %8px;
        }
        #commandBar {
            background: %5; border-bottom: 1px solid %6;
            padding: %7px %8px;
        }
        #accentButton {
            background: %9; color: %17; border: none;
            padding: %7px %8px; font-weight: 600;
        }
        #accentButton:hover { background: %4; }
        #accentButton:pressed { background: %12; }
        #mutedButton {
            background: %12; color: %10; border: 1px solid %6;
            padding: %7px %8px;
        }
        #mutedButton:hover { background: %11; color: %2; }
        #statusLabel {
            color: %10; font-size: 11px; background: transparent;
            border: none; padding: 0;
        }
        #dimLabel {
            color: %13; font-size: 11px; background: transparent;
            border: none; padding: 0;
        }
        #dataLabel {
            color: %10; font-size: 13px; background: transparent;
            border: none; padding: 0;
        }
        #dataValue {
            color: %2; font-size: 13px; font-weight: 600;
            background: transparent; border: none; padding: 0;
        }
        #positiveText { color: %18; }
        #negativeText { color: %19; }
        #warningText  { color: %20; }
    )");

    // Slot N takes value N (fill_qss_slots), never the lowest one left as an
    // .arg() chain would: an unused slot there once shifted #positiveText to
    // icon_dim and #warningText to the positive green.
    const QssSlotFill fill = fill_qss_slots(tmpl, {
                                                      QString::fromUtf8(t.bg_base),        // %1 bg_base
                                                      QString::fromUtf8(t.text_primary),   // %2 text_primary
                                                      QString::fromUtf8(t.border_med),     // %3 border_med
                                                      QString::fromUtf8(t.border_bright),  // %4 border_bright
                                                      QString::fromUtf8(t.bg_surface),     // %5 bg_surface
                                                      QString::fromUtf8(t.border_dim),     // %6 border_dim
                                                      QString::number(p),                  // %7 padding (density)
                                                      QString::number(p2),                 // %8 double padding
                                                      QString::fromUtf8(t.accent),         // %9 accent
                                                      QString::fromUtf8(t.text_secondary), // %10 text_secondary
                                                      QString::fromUtf8(t.bg_hover),       // %11 bg_hover
                                                      QString::fromUtf8(t.bg_raised),      // %12 bg_raised
                                                      QString::fromUtf8(t.text_dim),       // %13 text_dim
                                                      QString::fromUtf8(t.row_alt),        // %14 row_alt
                                                      font_family_,                        // %15 font-family
                                                      QString::number(font_size_px_),      // %16 font-size
                                                      QString::fromUtf8(t.text_on_accent), // %17 text_on_accent
                                                      QString::fromUtf8(t.positive),       // %18 positive
                                                      QString::fromUtf8(t.negative),       // %19 negative
                                                      QString::fromUtf8(t.warning),        // %20 warning
                                                      QString::fromUtf8(t.text_action),    // %21 text_action
                                                      QString::fromUtf8(t.border_action),  // %22 border_action
                                                      QString::fromUtf8(t.bg_action),      // %23 bg_action
                                                      QString::fromUtf8(t.bg_action_hover), // %24 bg_action_hover
                                                      QString::fromUtf8(t.accent_bg)       // %25 accent_bg
                                                  });
    QssSlotFill out = fill;
    QString& qss = out.text;

    // Post-fill substitution: restore the URL-encoded `#` in SVG icon strokes.
    // The sentinels (no `%` prefix) survived the slot fill untouched, so we
    // can now rewrite them to the form Qt's CSS engine expects without
    // the slot fill mis-reading them as positional placeholders.
    qss.replace("ZZICON_DIM_HASHZZ", "%2380808080"); // dim icon stroke
    qss.replace("ZZICON_HOVER_HASHZZ", "%23e5e5e5"); // hover icon stroke

    return out;
}

QString ThemeManager::build_global_qss() const {
    QssSlotFill fill = build_global_qss_fill();
    report_qss_fill("global", fill);
    return std::move(fill.text);
}

QString ThemeManager::build_ads_qss() const {
    const auto& t = current_;
    LOG_INFO("ThemeManager", QString("build_ads_qss: bg_base=%1 bg_raised=%2 bg_surface=%3 accent=%4 border_dim=%5")
                                 .arg(t.bg_base)
                                 .arg(t.bg_raised)
                                 .arg(t.bg_surface)
                                 .arg(t.accent)
                                 .arg(t.border_dim));
    // This stylesheet is applied directly to CDockManager to completely override
    // ADS's internally loaded default.css / focus_highlighting.css which use
    // palette(window)/palette(highlight) — the Windows system gray/blue colors.
    QString qss = QString(R"(
        ads--CDockContainerWidget { background: %1; }
        ads--CDockAreaWidget { background: %1; }
        ads--CDockAreaTitleBar {
            background: %2;
            border-bottom: 1px solid %3;
            padding: 0px;
            min-height: 24px;
            max-height: 24px;
        }
        ads--CDockAreaWidget[focused="true"] ads--CDockAreaTitleBar {
            background: %2;
            border-bottom: 1px solid %4;
        }
        ads--CDockWidgetTab {
            background: %5;
            border: none;
            border-right: 1px solid %3;
            padding: 2px 8px;
            min-height: 22px;
            max-height: 22px;
        }
        ads--CDockWidgetTab[activeTab="true"] {
            background: %2;
            border-bottom: 2px solid %4;
            border-right: 1px solid %3;
        }
        ads--CDockWidgetTab[focused="true"] {
            background: %2;
            border-bottom: 2px solid %4;
            border-right: 1px solid %3;
        }
        ads--CDockWidgetTab QLabel {
            color: %6;
            font-size: 11px;
            font-weight: 600;
            background: transparent;
        }
        ads--CDockWidgetTab[activeTab="true"] QLabel {
            color: %7;
        }
        ads--CDockWidgetTab[focused="true"] QLabel {
            color: %7;
        }
        ads--CDockWidget { background: %1; border: none; }
        ads--CDockSplitter::handle { background-color: %3; }
        ads--CTitleBarButton {
            padding: 2px; max-width: 16px; max-height: 16px;
            min-width: 16px; min-height: 16px;
            background: transparent; border: none;
        }
        ads--CTitleBarButton:hover { background: %8; }
        ads--CAutoHideSideBar { background: %1; border: none; }
        QScrollArea#dockWidgetScrollArea { padding: 0px; border: none; }

        /* Phase 14 — auto-dock polish. Echoes Bloomberg Launchpad's amber
           yellow snap-line when two components touch. ADS paints the drop
           preview (COverlayDropArea / COverlayCrossWidget) and the splitter
           handle hover — both styled with the accent colour so the visual
           intent across drag + resize is consistent. */
        ads--CDockOverlay { background: transparent; }
        ads--CDockOverlayCross { background: transparent; }
        ads--CDockSplitter::handle:hover { background-color: %4; }
    )")
                      .arg(t.bg_base)        // %1
                      .arg(t.bg_raised)      // %2
                      .arg(t.border_dim)     // %3
                      .arg(t.accent)         // %4
                      .arg(t.bg_surface)     // %5
                      .arg(t.text_secondary) // %6
                      .arg(t.text_primary)   // %7
                      .arg(t.bg_hover);      // %8

    LOG_INFO("ThemeManager", QString("build_ads_qss: produced %1 chars").arg(qss.length()));
    return qss;
}

} // namespace finterm::ui
