#pragma once
#include <QHBoxLayout>
#include <QPushButton>
#include <QScrollArea>
#include <QVector>
#include <QWidget>

namespace finterm::ui {

/// Scrollable tab bar.
/// Tabs: Dashboard, Markets, Portfolio, News, Report Builder,
///       Settings, Profile, About, Support
class TabBar : public QWidget {
    Q_OBJECT
  public:
    explicit TabBar(QWidget* parent = nullptr);

    void set_active(const QString& tab_id);

  signals:
    void tab_changed(const QString& tab_id);

  private:
    struct TabDef {
        QString id;
        QString label;
        QVector<TabDef> pages = {}; // not empty: the button opens a menu of these screens
    };

    QHBoxLayout* tab_layout_ = nullptr;
    QVector<QPushButton*> tab_buttons_;
    QString active_id_ = "dashboard";

    void add_tab(const TabDef& def);
    void refresh_theme();
    void update_styles();
};

} // namespace finterm::ui
