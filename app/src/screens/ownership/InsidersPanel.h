#pragma once
#include "screens/ownership/OwnershipTypes.h"

#include <QDate>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QStackedWidget;
class QTableWidget;

namespace finterm::ui {
class LoadingOverlay;
}

namespace finterm::screens {

class InsiderChart;

/// INSIDERS — Form 4, read the way a trading desk reads it.
///
/// Top to bottom: what was bought and sold in the period (the totals a
/// Bloomberg ownership summary leads with), the price with every open-market
/// trade marked on it and the money per month beneath (the chart a broker app
/// leads with), then the detail in three cuts — every transaction, one row
/// per person with what they did and what they still hold, and the Form 144
/// notices of sales that are proposed and not yet made.
///
/// Open-market rows by default: grants, option exercises and tax withholding
/// vest on a calendar and are not decisions about price, and an insider table
/// that interleaves them reads as constant activity. A toggle brings them
/// back for the reader who wants the whole filing history.
///
/// The columns the evidence asks for are here: the 10b5-1 plan flag (a trade
/// decided months before it printed), the trade against the holding it came
/// out of, and "since trade" — what the stock did after, from the close on
/// the trade date, shown once the window has elapsed and never projected.
/// Buys by 10% owners are shown dimmed and are never counted.
class InsidersPanel : public QWidget {
    Q_OBJECT
  public:
    explicit InsidersPanel(QWidget* parent = nullptr);

    void set_snapshot(const ownership::OwnershipSnapshot& snap, bool loading);
    void clear();

  private:
    void render();
    void render_summary(const QDate& from, const QDate& to);
    void render_transactions(const QDate& from, const QDate& to);
    void render_roster(const QDate& from, const QDate& to);
    void render_proposed(const QDate& from, const QDate& to);
    void show_view(int index);
    void open_filing(const QString& url);

    ownership::OwnershipSnapshot snap_;
    bool loading_ = false;
    QString only_insider_; ///< the transactions view narrowed to one person

    QLabel* title_note_ = nullptr;
    QComboBox* period_ = nullptr;
    QPushButton* view_tx_ = nullptr;
    QPushButton* view_roster_ = nullptr;
    QPushButton* view_proposed_ = nullptr;
    QString shown_; ///< what the last render showed, in short; see set_snapshot()
    QCheckBox* show_all_ = nullptr;
    QComboBox* side_ = nullptr; ///< All / Buys / Sells, for the transaction list only
    QPushButton* only_chip_ = nullptr;
    QLabel* summary_ = nullptr;
    InsiderChart* chart_ = nullptr;
    QStackedWidget* views_ = nullptr;
    QTableWidget* table_ = nullptr;
    QTableWidget* roster_ = nullptr;
    QTableWidget* proposed_ = nullptr;
    ui::LoadingOverlay* busy_ = nullptr; // the bars while the first answer is read
    QLabel* foot_ = nullptr;
};

} // namespace finterm::screens
