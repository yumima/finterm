// src/screens/algo_trading/AlgoStyle.h
#pragma once
// Style sheets shared by the ALGO panels (builder, strategies, scanner, rule editor): one copy of the
// terminal look — mono data font, surface inputs, amber section titles — sized from the user's base font.

#include "ui/theme/Theme.h"

#include <QString>

namespace finterm::screens::algo_style {

inline QString mono() {
    return QStringLiteral("font-family: %1;").arg(ui::fonts::DATA_FAMILY());
}

/// Field caption: dim, small capitals.
inline QString label() {
    return QStringLiteral("color: %1; font-size: %2px; font-weight: 700; letter-spacing: 0.5px; %3"
                          " background: transparent; border: none;")
        .arg(ui::colors::TEXT_SECONDARY())
        .arg(ui::fonts::font_px(-2))
        .arg(mono());
}

/// Section title: white with the amber mark.
inline QString section() {
    return QStringLiteral("color: %1; font-size: %2px; font-weight: 700; letter-spacing: 0.5px; %3"
                          " background: transparent; border: none;%4")
        .arg(finterm::ui::colors::TEXT_PRIMARY())
        .arg(ui::fonts::font_px(-2))
        .arg(mono()).arg(finterm::ui::colors::HEADING_MARK);
}

/// Body text: "dim" | "pos" | "neg" | "warn" | "" (primary).
inline QString text(const QString& tone = QString()) {
    const QString c = tone == QLatin1String("dim")    ? ui::colors::TEXT_SECONDARY()
                      : tone == QLatin1String("pos")  ? ui::colors::POSITIVE()
                      : tone == QLatin1String("neg")  ? ui::colors::NEGATIVE()
                      : tone == QLatin1String("warn") ? ui::colors::AMBER()
                                                      : ui::colors::TEXT_PRIMARY();
    return QStringLiteral("color: %1; font-size: %2px; %3 background: transparent; border: none;")
        .arg(c)
        .arg(ui::fonts::font_px(-1))
        .arg(mono());
}

/// QLineEdit, QTextEdit, QComboBox, QSpinBox, QDoubleSpinBox in one sheet (set it on a container).
inline QString inputs() {
    return QStringLiteral(
               "QLineEdit, QTextEdit, QComboBox, QSpinBox, QDoubleSpinBox { background: %1; color: %2;"
               " border: 1px solid %3; padding: 3px 6px; font-size: %4px; %5 }"
               "QLineEdit:focus, QTextEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus"
               " { border-color: %6; }"
               "QComboBox::drop-down { border: none; }"
               "QComboBox QAbstractItemView { background: %1; color: %2; border: 1px solid %3;"
               " selection-background-color: %7; }"
               "QSpinBox::up-button, QSpinBox::down-button, QDoubleSpinBox::up-button,"
               " QDoubleSpinBox::down-button { width: 14px; }"
               "QComboBox:disabled, QSpinBox:disabled, QDoubleSpinBox:disabled { color: %8; }")
        .arg(ui::colors::BG_SURFACE(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_DIM())
        .arg(ui::fonts::font_px(-1))
        .arg(mono())
        .arg(ui::colors::BORDER_BRIGHT(), ui::colors::BG_HOVER(), ui::colors::TEXT_DIM());
}

/// A filled action button in `accent` (hex colour).
inline QString primary_button(const QString& accent) {
    return QStringLiteral("QPushButton { background: %1; color: %4; border: 1px solid %1;"
                          " font-size: %2px; font-weight: 700; %3 padding: 5px 16px; }"
                          "QPushButton:hover { background: %6; border-color: %6; }"
                          "QPushButton:disabled { background: transparent; color: %5; border-color: %7; }")
        .arg(accent)
        .arg(ui::fonts::font_px(-1))
        .arg(mono())
        .arg(ui::colors::TEXT_ON_ACCENT(), ui::colors::TEXT_DIM(), QColor(accent).lighter(112).name(),
             ui::colors::BORDER_BRIGHT());
}

/// A quiet button (add / remove / secondary actions); `dashed` for "+ add" rows.
inline QString ghost_button(bool dashed = false) {
    return QStringLiteral("QPushButton { background:%8; border:1px %12 %9; border-radius:3px; color: %1; "
                          " font-size: %2px; font-weight: 700; %3 padding: 3px 10px; }"
                          "QPushButton:hover { background:%6; border-color:%7; color: %4; }"
                          "QPushButton:disabled { background:%10; border-color:%11; color: %5; }")
        .arg(ui::colors::TEXT_ACTION())
        .arg(ui::fonts::font_px(-2))
        .arg(mono())
        .arg(ui::colors::TEXT_PRIMARY(), ui::colors::TEXT_DIM()).arg(finterm::ui::colors::BG_ACTION_HOVER()).arg(finterm::ui::colors::TEXT_SECONDARY())
        .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION())
        .arg(finterm::ui::colors::BG_RAISED()).arg(finterm::ui::colors::BORDER_MED())
        .arg(dashed ? QStringLiteral("dashed") : QStringLiteral("solid"));
}

inline QString table() {
    return QStringLiteral("QTableWidget { background: %1; border: 1px solid %2; gridline-color: %2;"
                          " font-size: %3px; %4 color: %5; alternate-background-color: %6; }"
                          "QTableWidget::item { padding: 3px 8px; border: none; }"
                          "QHeaderView::section { background: %7; color: %8; font-size: %9px;"
                          " font-weight: 700; %4 padding: 4px 8px; border: none; border-bottom: 1px solid %2; }"
                          "QTableWidget::item:selected { background: %10; color: %5; }")
        .arg(ui::colors::BG_BASE(), ui::colors::BORDER_DIM())
        .arg(ui::fonts::font_px(-1))
        .arg(mono())
        .arg(ui::colors::TEXT_PRIMARY(), ui::colors::BG_SURFACE(), ui::colors::BG_RAISED(),
             ui::colors::TEXT_SECONDARY())
        .arg(ui::fonts::font_px(-2))
        .arg(ui::colors::BG_HOVER());
}

inline QString scroll_area() {
    return QStringLiteral("QScrollArea { background: %1; border: none; }"
                          "QScrollBar:vertical { background: %1; width: 6px; }"
                          "QScrollBar::handle:vertical { background: %2; }"
                          "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }")
        .arg(ui::colors::BG_BASE(), ui::colors::BORDER_MED());
}

} // namespace finterm::screens::algo_style
