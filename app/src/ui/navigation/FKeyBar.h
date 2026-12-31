#pragma once
#include <QHBoxLayout>
#include <QPushButton>
#include <QScrollArea>
#include <QVector>
#include <QWidget>

namespace finterm::ui {

/// Scrollable bar of the top-level tabs: each button opens its screen with one click.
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
    };

    QHBoxLayout* tab_layout_ = nullptr;
    QVector<QPushButton*> tab_buttons_;
    QString active_id_ = "dashboard";

    void add_tab(const TabDef& def);
    void refresh_theme();
    void update_styles();
};

} // namespace finterm::ui
