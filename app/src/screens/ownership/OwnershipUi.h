#pragma once
// Small shared pieces for the Ownership widgets: a section title, a data
// table with the terminal's conventions, a coloured cell, and the formatting
// rules every panel follows so the same number reads the same everywhere.

#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"

#include <QCryptographicHash>
#include <QDate>
#include <QEvent>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QLabel>
#include <QMouseEvent>
#include <QSettings>
#include <QStyle>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTimer>
#include <QVariantMap>
#include <QWidget>

#include <algorithm>
#include <functional>
#include <initializer_list>
#include <optional>

namespace finterm::screens::ownership_ui {

namespace fmt = finterm::ui::formatting;

/// The amber caps label every section starts with, with an optional right
/// side for the section's own "as of" line — the date is part of the title
/// because it is part of the number.
struct SectionTitle {
    QWidget* widget = nullptr;
    QLabel* left = nullptr;
    QLabel* right = nullptr;
};

inline SectionTitle section_title(const QString& text) {
    SectionTitle t;
    t.widget = new QWidget;
    auto* h = new QHBoxLayout(t.widget);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(10);
    t.left = new QLabel(text);
    t.left->setStyleSheet(
        QString("color:%1;font-weight:700;font-size:12px;letter-spacing:1px;%2").arg(finterm::ui::colors::TEXT_PRIMARY()).arg(finterm::ui::colors::HEADING_MARK));
    t.right = new QLabel;
    t.right->setStyleSheet(QString("color:%1;font-size:12px;").arg(ui::colors::TEXT_SECONDARY()));
    t.right->setWordWrap(true);
    h->addWidget(t.left);
    h->addWidget(t.right, 1);
    return t;
}

namespace detail {
/// Keeps the column widths the reader set by hand.
///
/// Every table here re-fits its columns whenever its data arrives, and the
/// scans' data arrives in pieces — rows, then the returns a moment later. A
/// width dragged in between was undone by the next piece, so the columns
/// could be dragged and would not stay. A column the reader has dragged is
/// pinned: any later fit is put back to the pinned width, across refreshes
/// and restarts. Double-clicking the column's edge fits it to its contents
/// and lets it go again.
///
/// What tells a drag from a re-fit is the mouse: a resize of the column
/// whose edge the left button is holding is the reader's, and any other is
/// the table's.
class ColumnKeeper : public QObject {
  public:
    ColumnKeeper(QTableWidget* t, const QString& key) : QObject(t), table_(t), setting_(key) {
        setObjectName(QStringLiteral("ownershipColumnKeeper"));
        const QVariantMap saved = QSettings().value(setting_).toMap();
        for (auto it = saved.begin(); it != saved.end(); ++it)
            if (const int w = it.value().toInt(); w > 0 && !it.key().isEmpty())
                pinned_.insert(it.key(), w);
        auto* h = t->horizontalHeader();
        h->viewport()->installEventFilter(this);
        for (int c = 0; c < h->count(); ++c)
            if (const int w = pinned_.value(name(c)); w > 0)
                h->resizeSection(c, w);
        QObject::connect(h, &QHeaderView::sectionResized, this, [this, h](int logical, int, int now) {
            if (restoring_)
                return;
            const QString col = name(logical);
            if (col.isEmpty())
                return;
            // The reader's only when it is the one column whose edge they
            // hold. Dragging one edge makes the table re-balance others, and
            // data can land mid-drag; none of those is theirs.
            if (logical == held_ && (QGuiApplication::mouseButtons() & Qt::LeftButton)) {
                pinned_.insert(col, now);
                unsaved_ = true; // written on release: a save a pixel rewrote the settings file 200 times a drag
            } else if (const auto it = pinned_.constFind(col); it != pinned_.constEnd() && *it != now) {
                restoring_ = true;
                h->resizeSection(logical, *it);
                restoring_ = false;
            }
        });
        // Qt has already fitted the column by the time this arrives (the
        // view connected first), and the fit was taken as a drag and pinned.
        QObject::connect(h, &QHeaderView::sectionHandleDoubleClicked, this, [this](int logical) {
            pinned_.remove(name(logical));
            save();
        });
    }
    bool pinned(int logical) const { return pinned_.contains(name(logical)); }
    /// An edge is being dragged: the table must not re-balance under the hand.
    bool dragging() const { return held_ >= 0 && (QGuiApplication::mouseButtons() & Qt::LeftButton); }
    std::function<void()> released; ///< called once the drag is over

  protected:
    bool eventFilter(QObject*, QEvent* e) override {
        switch (e->type()) {
            case QEvent::MouseButtonPress:
            case QEvent::MouseButtonDblClick: {
                const auto* m = static_cast<QMouseEvent*>(e);
                held_ = m->button() == Qt::LeftButton ? section_at_handle(m->position().toPoint().x()) : -1;
                break;
            }
            case QEvent::MouseButtonRelease:
            case QEvent::Leave:
            case QEvent::Hide:
            case QEvent::WindowDeactivate: {
                const bool was_held = held_ >= 0;
                held_ = -1;
                if (unsaved_)
                    save();
                // After the event, when the header has finished with it.
                if (was_held && released)
                    QTimer::singleShot(0, this, [this]() { released(); });
                break;
            }
            default:
                break;
        }
        return false;
    }

  private:
    /// A pin belongs to a heading, not a position: the Screener swaps its
    /// column set per strategy, and a width set on "Company" must not land
    /// on whatever sits fifth in the next one.
    QString name(int logical) const {
        const auto* item = table_->horizontalHeaderItem(logical);
        QString text = item ? item->text() : QString();
        // The heading without what changes on it: the Screener marks the
        // ranked column with an arrow and the scan turns "Stake +" into
        // "Stake −", and a width set on the column went with the mark.
        for (const QString& mark :
             {QStringLiteral(" ▲"), QStringLiteral(" ▼"), QStringLiteral(" +"), QStringLiteral(" −")})
            if (text.endsWith(mark))
                text.chop(mark.size());
        return text;
    }
    /// The column whose resize handle is at viewport x, or -1: the one
    /// ending just left of x, as the header itself decides it.
    int section_at_handle(int x) const {
        const auto* h = table_->horizontalHeader();
        const int grip = h->style()->pixelMetric(QStyle::PM_HeaderGripMargin, nullptr, h);
        const int at = h->logicalIndexAt(x);
        if (at < 0)
            return -1;
        const int left = h->sectionViewportPosition(at);
        if (left + h->sectionSize(at) - x <= grip)
            return at;
        if (x - left <= grip)
            for (int v = h->visualIndex(at) - 1; v >= 0; --v)
                if (const int l = h->logicalIndex(v); !h->isSectionHidden(l))
                    return l;
        return -1;
    }
    void save() {
        unsaved_ = false;
        QVariantMap m;
        for (auto it = pinned_.constBegin(); it != pinned_.constEnd(); ++it)
            m.insert(it.key(), it.value());
        QSettings().setValue(setting_, m);
    }
    QTableWidget* table_;
    QString setting_;
    QHash<QString, int> pinned_;
    bool restoring_ = false;
    int held_ = -1; // the column whose edge the mouse is holding
    bool unsaved_ = false;
};
} // namespace detail

inline QTableWidget* make_table(const QStringList& headers) {
    auto* t = new QTableWidget;
    t->setColumnCount(headers.size());
    t->setHorizontalHeaderLabels(headers);
    t->verticalHeader()->setVisible(false);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setSelectionMode(QAbstractItemView::SingleSelection);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setAlternatingRowColors(true);
    t->setSortingEnabled(false);
    // Interactive + stretch-last: the reader can size columns, and nothing
    // re-measures on every layout pass. Callers size once after filling.
    t->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    t->horizontalHeader()->setSectionsMovable(true);
    // Content-width columns with empty space to the right, rather than a
    // last column stretched across half the pane with its header adrift.
    t->horizontalHeader()->setStretchLastSection(false);
    t->setWordWrap(false);
    t->horizontalHeader()->setToolTip(
        QStringLiteral("Drag a column's edge to size it — it stays. Double-click the edge to fit it again."));
    // Keyed by the headings: a table whose columns change starts afresh
    // rather than putting old widths on new columns.
    // Hashed by a function that is the same in every Qt: qHash is not
    // promised to be, and an upgrade would have dropped every saved width.
    const auto id = QCryptographicHash::hash(headers.join(QLatin1Char('|')).toUtf8(), QCryptographicHash::Sha1);
    new detail::ColumnKeeper(t, QStringLiteral("columns/tables/%1").arg(QString::fromLatin1(id.toHex().left(12))));
    return t;
}

namespace detail {
/// Gives a table's spare width to its text columns; see fill_width().
class ColumnFiller : public QObject {
  public:
    explicit ColumnFiller(QTableWidget* t) : QObject(t), table_(t) {
        setObjectName(QStringLiteral("ownershipColumnFiller"));
        t->viewport()->installEventFilter(this);
        // The header is Interactive: a column the reader sizes by hand is
        // theirs until the next refill (fill_width() after new data), and
        // resizing any other column re-balances the rest.
        QObject::connect(t->horizontalHeader(), &QHeaderView::sectionResized, this, [this](int logical, int, int) {
            if (applying_)
                return;
            if (const auto i = columns_.indexOf(logical); i >= 0) {
                columns_.removeAt(i);
                natural_.removeAt(i);
                wanted_.removeAt(i);
            }
            // Not while an edge is held: re-balancing took from the text
            // columns to its left exactly what the drag added, so the column
            // grew leftwards and the edge under the pointer stood still.
            if (auto* k = keeper(); k && k->dragging())
                return;
            apply();
        });
        if (auto* k = keeper())
            k->released = [this]() { apply(); };
    }
    void set(QList<int> columns, QList<int> natural, QList<int> wanted) {
        columns_ = std::move(columns);
        natural_ = std::move(natural);
        wanted_ = std::move(wanted);
        apply();
    }
    void apply() {
        // A column the reader pinned is no longer one of the flexible ones.
        if (auto* k = keeper()) {
            for (int i = columns_.size() - 1; i >= 0; --i)
                if (k->pinned(columns_[i])) {
                    columns_.removeAt(i);
                    natural_.removeAt(i);
                    wanted_.removeAt(i);
                }
        }
        if (columns_.isEmpty())
            return;
        applying_ = true;
        auto* h = table_->horizontalHeader();
        int others = 0;
        for (int c = 0; c < h->count(); ++c)
            if (!columns_.contains(c) && !h->isSectionHidden(c))
                others += h->sectionSize(c);
        int natural_sum = 0;
        for (int n : natural_)
            natural_sum += n;
        // Spare width goes to the columns still short of their text, the
        // shortest shortfall first so what one does not need passes to the
        // next. None grows past its longest entry, or
        // twice its sized width: on a very wide window an
        // equal share made a company name a thousand pixels wide and pushed
        // the figures it belongs with to the far edge, while a width capped
        // short of the text cut roles off beside a third of a screen of
        // nothing. Past that the space is left empty at the right.
        int spare = std::max(0, table_->viewport()->width() - others - natural_sum);
        QList<int> order;
        for (int i = 0; i < columns_.size(); ++i)
            order << i;
        std::sort(order.begin(), order.end(),
                  [this](int a, int b) { return wanted_[a] - natural_[a] < wanted_[b] - natural_[b]; });
        for (int n = 0; n < order.size(); ++n) {
            const int i = order[n];
            if (columns_[i] < 0 || columns_[i] >= h->count())
                continue;
            const int give = std::min(std::max(0, wanted_[i] - natural_[i]), spare / int(order.size() - n));
            spare -= give;
            h->resizeSection(columns_[i], natural_[i] + give);
        }
        applying_ = false;
    }

  protected:
    bool eventFilter(QObject* o, QEvent* e) override {
        if (o == table_->viewport() && e->type() == QEvent::Resize)
            apply();
        return false;
    }

  private:
    QTableWidget* table_;
    QList<int> columns_;
    ColumnKeeper* keeper() const {
        return static_cast<ColumnKeeper*>(
            table_->findChild<QObject*>(QStringLiteral("ownershipColumnKeeper"), Qt::FindDirectChildrenOnly));
    }
    QList<int> natural_;
    QList<int> wanted_; // the width that shows each column's longest entry whole
    bool applying_ = false;
};
} // namespace detail

/// After sizing columns to content, share the table's spare width among the
/// text `columns` (Company, Roles …) and keep doing so as the panel resizes.
/// Content-width columns alone left a wide pane ~470px of empty grid on the
/// right; stretching the LAST column instead put a numeric header adrift
/// across the gap. A column never shrinks below its sized width — a narrow
/// pane scrolls rather than eliding names — and never grows past its longest
/// entry: callers cap a long text column, and the cap gives way only as far
/// as there is room to show the text.
inline void fill_width(QTableWidget* t, std::initializer_list<int> columns) {
    // No Q_OBJECT on the filler (header-only), so look it up by name and
    // static_cast — the name is only ever given to a ColumnFiller.
    auto* found = t->findChild<QObject*>(QStringLiteral("ownershipColumnFiller"), Qt::FindDirectChildrenOnly);
    auto* f = found ? static_cast<detail::ColumnFiller*>(found) : new detail::ColumnFiller(t);
    QList<int> cols(columns), natural, wanted;
    // sizeHintForColumn is public on the base view and protected on the table.
    const QAbstractItemView* view = t;
    for (int c : cols) {
        natural << t->columnWidth(c);
        // To the longest entry, within reason: one row listing nine roles
        // must not set a column half a screen wide for every other row.
        const int content = std::max(view->sizeHintForColumn(c), t->horizontalHeader()->sectionSizeHint(c));
        wanted << std::max(t->columnWidth(c), std::min(content, 2 * t->columnWidth(c)));
    }
    f->set(cols, natural, wanted);
}

inline QTableWidgetItem* cell(const QString& text, const QString& colour = {},
                              Qt::Alignment align = Qt::AlignLeft | Qt::AlignVCenter) {
    auto* it = new QTableWidgetItem(text);
    it->setTextAlignment(align);
    if (!colour.isEmpty())
        it->setForeground(QColor(colour));
    return it;
}

inline QTableWidgetItem* num_cell(const QString& text, const QString& colour = {}) {
    return cell(text, colour, Qt::AlignRight | Qt::AlignVCenter);
}

/// Compact, not exact: a position value is read for its magnitude.
inline QString compact_or_dash(const std::optional<double>& v) {
    return v ? fmt::format_compact(*v) : fmt::placeholder();
}

inline QString pct_or_dash(const std::optional<double>& fraction, int dp = 1, bool sign = false) {
    return fraction ? fmt::format_percent(*fraction * 100.0, dp, sign) : fmt::placeholder();
}

inline QString date_or_dash(const QDate& d, const char* f = "yyyy-MM-dd") {
    return d.isValid() ? d.toString(QLatin1String(f)) : fmt::placeholder();
}

/// Green up, red down, the primary text colour for nothing.
inline QString signed_colour(const std::optional<double>& v) {
    if (!v)
        return {};
    return *v >= 0 ? ui::colors::GREEN() : ui::colors::RED();
}

/// The stylesheet every ownership widget applies: the tables are the screen,
/// and Qt's default palette renders them light-on-light against the
/// terminal's dark ground.
inline QString table_stylesheet() {
    return QString("QWidget{background:%1;color:%2;}"
                   "QTableWidget{background:%1;gridline-color:%3;"
                   "alternate-background-color:%6;color:%2;border:none;}"
                   // No `color` on ::item: a stylesheet colour there overrides
                   // every per-cell foreground, and the green/red/amber cells
                   // are half of what these tables say.
                   "QTableWidget::item{padding:1px 4px;}"
                   "QHeaderView::section{background:%4;color:%5;padding:4px;border:0;}"
                   "QToolTip{color:%2;background:%4;border:1px solid %3;}")
        .arg(ui::colors::BG_BASE(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_DIM(), ui::colors::BG_RAISED(),
             ui::colors::TEXT_SECONDARY(), ui::colors::BG_SURFACE());
}

/// A dim, wrapping note under a table: coverage, exclusions, what was left out.
inline QLabel* note_label() {
    auto* l = new QLabel;
    l->setWordWrap(true);
    l->setStyleSheet(QString("color:%1;font-size:12px;").arg(ui::colors::TEXT_SECONDARY()));
    l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return l;
}

/// A thin rule between sections.
inline QFrame* rule() {
    auto* f = new QFrame;
    f->setFrameShape(QFrame::HLine);
    f->setStyleSheet(QString("color:%1;background:%1;max-height:1px;").arg(ui::colors::BORDER_DIM()));
    return f;
}

} // namespace finterm::screens::ownership_ui
