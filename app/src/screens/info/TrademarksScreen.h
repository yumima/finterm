#pragma once
#include <QWidget>

namespace finterm::screens {

/// Trademarks — finterm and third-party trademark acknowledgments.
class TrademarksScreen : public QWidget {
    Q_OBJECT
  public:
    explicit TrademarksScreen(QWidget* parent = nullptr);
};

} // namespace finterm::screens
