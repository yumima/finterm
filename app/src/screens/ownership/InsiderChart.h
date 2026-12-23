#pragma once
// The insider chart: the price over the period with every open-market trade
// marked on it, and under it the money bought and sold month by month.
//
// The two questions a reader brings to Form 4 are "where was the price when
// they traded" and "is the buying or the selling unusual for this company".
// The first is the markers on the line; the second is the bars, because a
// month of selling only reads as heavy next to the months beside it.
//
// Hand-painted rather than QtCharts: two stacked plots on one date axis with
// markers sized by value is less code painted than configured, and painting
// keeps every label at a size a reader can see — nothing here is under 12px.

#include "screens/ownership/InsiderActivity.h"
#include "screens/ownership/OwnershipTypes.h"

#include <QDate>
#include <QRect>
#include <QWidget>

namespace finterm::screens {

class InsiderChart : public QWidget {
    Q_OBJECT
  public:
    explicit InsiderChart(QWidget* parent = nullptr);

    /// Open-market rows inside [from, to] are drawn; clusters are shaded
    /// behind them. @p closes may be empty — the trades are then drawn on a
    /// flat line and the chart says the price is not in yet.
    void set_data(const QVector<ownership::InsiderTransaction>& tx, const QVector<ownership::BuyCluster>& clusters,
                  const QVector<ownership::DailyClose>& closes, const QDate& from, const QDate& to);
    void set_empty_text(const QString& text);
    /// The price history was asked for and did not come (as against not yet).
    void set_price_failed(bool failed) {
        if (price_failed_ != failed) {
            price_failed_ = failed;
            update();
        }
    }
    QSize minimumSizeHint() const override { return {360, 140}; }
    QSize sizeHint() const override { return {720, 240}; }

  protected:
    void paintEvent(QPaintEvent*) override;
    bool event(QEvent* e) override;

  private:
    /// Every lot one direction on one day, drawn as one marker: an insider
    /// selling in forty lots made one decision, and forty stacked triangles
    /// would say otherwise.
    struct Mark {
        QDate date;
        bool buy = true;
        bool scored = true; ///< false when every buy that day was a 10% owner's or a plan's
        bool plan = false;  ///< every lot that day was under a 10b5-1 plan
        double value = 0.0;
        double shares = 0.0;
        int lots = 0;
        QStringList who;
    };
    struct Geometry {
        QRect price;
        QRect bars;
        QRect labels;
    };
    Geometry geometry() const;
    int x_for(const QDate& d, const QRect& r) const;
    std::optional<double> close_on(const QDate& d) const;
    int y_for(double price, const QRect& r) const;
    QPoint anchor(const Mark& m, const Geometry& g) const;
    int radius(const Mark& m) const;

    QVector<Mark> marks_;
    QVector<ownership::BuyCluster> clusters_;
    QVector<ownership::DailyClose> closes_; ///< inside the period only
    bool price_failed_ = false;
    QVector<ownership::MonthActivity> months_;
    QString empty_text_;
    QDate from_, to_;
    double lo_ = 0.0, hi_ = 0.0;
    double biggest_mark_ = 0.0;
    double biggest_month_ = 0.0;
};

} // namespace finterm::screens
