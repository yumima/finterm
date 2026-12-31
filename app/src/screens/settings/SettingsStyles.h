#pragma once
// SettingsStyles.h — the Settings screen's token-based style builders,
// shared by SettingsScreen and the section widgets it hosts. Their own
// namespace: many screens define file-local helpers with these names, and a
// unity build compiles several of those .cpp files together. They read live
// ThemeManager tokens, so a theme switch restyles on the next call.

#include "ui/theme/Theme.h"

#include <QString>

namespace finterm::screens::settings_style {

// ── Token-based style builders (live — reflect active theme) ─────────────────

// All helpers read live ThemeManager tokens — no font-size overrides (global QSS handles font)
inline QString section_title_ss() {
    return QString("color:%1;font-weight:bold;letter-spacing:0.5px;background:transparent;%2").arg(finterm::ui::colors::TEXT_PRIMARY()).arg(finterm::ui::colors::HEADING_MARK);
}
inline QString sub_title_ss() {
    return QString("color:%1;font-weight:700;letter-spacing:0.5px;background:transparent;")
        .arg(ui::colors::TEXT_SECONDARY());
}
inline QString label_ss() {
    return QString("color:%1;background:transparent;").arg(ui::colors::TEXT_SECONDARY());
}
inline QString nav_btn_ss() {
    return QString("QPushButton{ background:%5; border:1px solid %6; border-radius:3px; color:%1;text-align:left;padding:0 12px;}"
                   "QPushButton:hover{ background:%3; border-color:%4; color:%2;}"
                   "QPushButton:checked{ background:%7; color:%8; border-color:%8; }")
        .arg(ui::colors::TEXT_ACTION(), ui::colors::TEXT_PRIMARY()).arg(finterm::ui::colors::BG_ACTION_HOVER()).arg(finterm::ui::colors::TEXT_SECONDARY())
        .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION())
        .arg(finterm::ui::colors::ACCENT_BG()).arg(finterm::ui::colors::AMBER());
}
inline QString input_ss() {
    return QString("QLineEdit{background:%1;color:%2;border:1px solid %3;padding:6px;}"
                   "QLineEdit:focus{border:1px solid %4;}")
        .arg(ui::colors::BG_RAISED(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_MED(), ui::colors::AMBER());
}
inline QString btn_primary_ss() {
    return QString("QPushButton{background:%1;color:%2;border:none;font-weight:700;padding:0 16px;height:32px;}"
                   "QPushButton:hover{background:%3;}")
        .arg(ui::colors::AMBER(), ui::colors::BG_BASE()).arg(finterm::ui::colors::AMBER_HOVER());
}
inline QString btn_secondary_ss() {
    return QString("QPushButton{ background:%4; border:1px solid %5; border-radius:3px; color:%1;padding:0 12px;height:32px;}"
                   "QPushButton:hover{ background:%2; border-color:%3; }")
        .arg(ui::colors::TEXT_PRIMARY()).arg(finterm::ui::colors::BG_ACTION_HOVER()).arg(finterm::ui::colors::TEXT_SECONDARY())
        .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION());
}
inline QString btn_danger_ss() {
    return QString("QPushButton{background:%1;color:%2;border:1px solid %3;padding:4px 12px;}"
                   "QPushButton:hover{background:%4;}")
        .arg(ui::colors::BG_RAISED(), ui::colors::NEGATIVE(), ui::colors::BORDER_ACTION(), ui::colors::BG_HOVER());
}
inline QString combo_ss() {
    return QString(
               "QComboBox{background:%1;color:%2;border:1px solid %3;padding:5px 8px;min-width:160px;}"
               "QComboBox:focus{border:1px solid %4;}"
               "QComboBox::drop-down{border:none;width:20px;}"
               "QComboBox QAbstractItemView{background:%1;color:%2;selection-background-color:%5;border:1px solid %3;}")
        .arg(ui::colors::BG_RAISED(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_MED(), ui::colors::AMBER(),
             ui::colors::BG_HOVER());
}
inline QString check_ss() {
    return QString("QCheckBox{color:%1;background:transparent;}"
                   "QCheckBox::indicator{width:14px;height:14px;}"
                   "QCheckBox::indicator:unchecked{border:1px solid %2;background:%3;}"
                   "QCheckBox::indicator:checked{border:1px solid %4;background:%4;}")
        .arg(ui::colors::TEXT_SECONDARY(), ui::colors::BORDER_BRIGHT(), ui::colors::BG_RAISED(), ui::colors::AMBER());
}

} // namespace finterm::screens::settings_style
