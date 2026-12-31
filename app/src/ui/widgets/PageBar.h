// src/ui/widgets/PageBar.h
#pragma once
// PageBar — one row of buttons that switches the pages of a screen (the MARKETS header, made
// generic): every page is one click away, nothing hides in a menu.
//
//   Header   TITLE  [BUILD] › [BACKTEST] › [SCAN]  │  [MY STRATEGIES] [LEARN]
//   Tabs     Factor Discovery   Indicator Ranking   …      (a second row, under a Header)
//
// A page added with `step` follows the one before it: a "›" is drawn between them. In a narrow pane
// the row scrolls (wheel) instead of holding the pane wide; the current page is kept in view.

#include <QString>
#include <QVector>
#include <QWidget>

class QHBoxLayout;
class QPushButton;
class QScrollArea;

namespace finterm::ui {

class PageBar : public QWidget {
    Q_OBJECT
  public:
    enum class Style { Header, Tabs };
    explicit PageBar(Style style, const QString& title = {}, QWidget* parent = nullptr);

    void add_page(const QString& id, const QString& text, const QString& tooltip, bool step = false);
    /// A thin rule: what follows is not part of what came before.
    void add_rule();
    /// Removes every page (not the title).
    void clear();

    /// Light the page `id` without emitting page_selected; an unknown id lights none.
    void set_current(const QString& id);
    QString current() const { return current_; }
    QStringList page_ids() const;

  signals:
    void page_selected(const QString& id);

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    void refresh_theme();

    Style style_;
    QScrollArea* scroll_ = nullptr;
    QWidget* row_ = nullptr;
    QHBoxLayout* layout_ = nullptr;
    int first_page_ = 0; ///< layout index after the title
    QVector<QPushButton*> buttons_;
    QString current_;
};

} // namespace finterm::ui
