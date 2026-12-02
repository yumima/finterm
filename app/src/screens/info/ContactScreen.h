#pragma once
#include <QWidget>

namespace finterm::screens {

/// Contact Us — email, phone, office address, quick actions.
class ContactScreen : public QWidget {
    Q_OBJECT
  public:
    explicit ContactScreen(QWidget* parent = nullptr);
};

} // namespace finterm::screens
