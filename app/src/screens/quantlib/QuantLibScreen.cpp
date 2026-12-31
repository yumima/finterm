#include "screens/quantlib/QuantLibScreen.h"

#include "core/logging/Logger.h"
#include "core/session/ScreenStateManager.h"
#include "services/quantlib/QuantLibClient.h"
#include "ui/charts/TimeSeriesChart.h"
#include "ui/formatting/LocaleFormat.h"
#include "ui/theme/Theme.h"
#include "ui/theme/ThemeManager.h"

#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTableWidget>
#include <QTime>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

#include <cmath>

namespace finterm::screens {

using namespace finterm::ui;

namespace {

constexpr const char* kTag = "QuantLib";
constexpr int kIdRole = Qt::UserRole + 1;

QString screen_style() {
    return QStringLiteral("#qlScreen { background: %1; }"
                          "#qlHeader { background: %2; border-bottom: 1px solid %7; }"
                          "#qlHeaderTitle { color: %4; font-weight: 700; background: transparent; }"
                          "#qlBadge { color: %5; background: transparent; }"
                          "#qlSidebar { background: %6; border-right: 1px solid %7; }"
                          "QTreeWidget { background: %1; color: %10; border: none; }"
                          "QTreeWidget::item { padding: 4px 8px; }"
                          "QTreeWidget::item:hover { color: %4; background: %8; }"
                          "QTreeWidget::item:selected { color: %3; background: %8; }"
                          "#qlTitle { color: %4; font-weight: 700; background: transparent; }"
                          "#qlSummary { color: %5; background: transparent; }"
                          "#qlFieldLabel { color: %5; background: transparent; }"
                          "#qlNote { color: %5; background: transparent; }"
                          "#qlError { color: %9; background: transparent; }"
                          "#qlSection { color: %5; font-weight: 700; background: transparent; }"
                          "QLineEdit, QComboBox { background: %1; color: %4; border: 1px solid %7; padding: 4px 6px; }"
                          "QLineEdit:focus { border-color: %3; }"
                          "QComboBox QAbstractItemView { background: %2; color: %4; selection-background-color: %8; }"
                          "#qlRun { background: %3; color: %1; border: none; padding: 6px 20px; font-weight: 700; }"
                          "#qlRun:disabled { background: %7; color: %5; }"
                          "#qlReset { background: transparent; color: %5; border: 1px solid %7; padding: 6px 14px; }"
                          "#qlReset:hover { color: %4; }"
                          "#qlResults { background: %6; border-left: 1px solid %7; }"
                          "QTableWidget { background: %1; color: %4; border: 1px solid %7; gridline-color: %7; }"
                          "QHeaderView::section { background: %2; color: %5; border: none; "
                          "  border-bottom: 1px solid %7; padding: 4px 6px; font-weight: 700; }"
                          "QSplitter::handle { background: %7; }")
        .arg(colors::BG_BASE(), colors::BG_RAISED(), colors::AMBER(), colors::TEXT_PRIMARY(),
             colors::TEXT_SECONDARY(), colors::BG_SURFACE(), colors::BORDER_DIM(), colors::BG_HOVER(),
             colors::NEGATIVE()).arg(colors::TEXT_ACTION());
}

/// A parameter's default as the text the form shows ("80, 90, 100" for a list).
QString default_text(const QJsonValue& v) {
    if (v.isArray()) {
        QStringList parts;
        for (const QJsonValue& x : v.toArray())
            parts << (x.isDouble() ? QString::number(x.toDouble(), 'g', 12) : x.toString());
        return parts.join(QStringLiteral(", "));
    }
    if (v.isDouble())
        return QString::number(v.toDouble(), 'g', 12);
    return v.toString();
}

QString cell_text(const QJsonValue& v) {
    if (v.isNull() || v.isUndefined())
        return QStringLiteral("—");
    if (v.isDouble()) {
        const double d = v.toDouble();
        if (d == std::floor(d) && std::fabs(d) < 1e15)
            return formatting::number(d, 0);
        return QString::number(d, 'g', 10);
    }
    if (v.isBool())
        return v.toBool() ? QStringLiteral("yes") : QStringLiteral("no");
    return v.toString();
}

QString value_text(const QJsonObject& v) {
    const QJsonValue x = v.value(QStringLiteral("value"));
    if (!x.isDouble())
        return cell_text(x);
    const double d = x.toDouble();
    const int decimals = v.contains(QStringLiteral("decimals")) ? v.value(QStringLiteral("decimals")).toInt()
                                                                : (d == std::floor(d) ? 0 : 6);
    QString text = formatting::number(d, decimals);
    const QString unit = v.value(QStringLiteral("unit")).toString();
    if (!unit.isEmpty())
        text += unit == QLatin1String("%") ? unit : QStringLiteral(" ") + unit;
    return text;
}

QTableWidget* make_table(QWidget* parent, const QStringList& columns) {
    auto* t = new QTableWidget(0, columns.size(), parent);
    t->setHorizontalHeaderLabels(columns);
    t->verticalHeader()->setVisible(false);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setSelectionMode(QAbstractItemView::ContiguousSelection);
    t->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    t->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    // One line per row: sized before the columns get their width, a wrapped cell would set a
    // tall row that stays tall.
    t->setWordWrap(false);
    t->verticalHeader()->setDefaultSectionSize(t->fontMetrics().height() + 10);
    return t;
}

/// Height that shows every row (the result page scrolls, not the table).
void fit_rows(QTableWidget* t) {
    int h = t->horizontalHeader()->isHidden() ? 0 : t->horizontalHeader()->sizeHint().height();
    for (int r = 0; r < t->rowCount(); ++r)
        h += t->rowHeight(r);
    t->setFixedHeight(h + 2 * t->frameWidth() + 2);
}

} // namespace

QuantLibScreen::QuantLibScreen(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("qlScreen"));
    setStyleSheet(screen_style());
    build_ui();
    connect(&ThemeManager::instance(), &ThemeManager::theme_changed, this,
            [this](const ThemeTokens&) { setStyleSheet(screen_style()); });
}

void QuantLibScreen::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (catalog_.isEmpty() && !catalog_loading_)
        load_catalog();
}

// ── Layout ───────────────────────────────────────────────────────────────────

void QuantLibScreen::build_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto* header = new QWidget(this);
    header->setObjectName(QStringLiteral("qlHeader"));
    auto* hl = new QHBoxLayout(header);
    hl->setContentsMargins(16, 8, 16, 8);
    auto* name = new QLabel(tr("QUANTLIB"), header);
    name->setObjectName(QStringLiteral("qlHeaderTitle"));
    hl->addWidget(name);
    hl->addSpacing(12);
    badge_ = new QLabel(tr("Pricing and rates on the QuantLib library, run on this computer"), header);
    badge_->setObjectName(QStringLiteral("qlBadge"));
    hl->addWidget(badge_, 1);
    root->addWidget(header);

    auto* split = new QSplitter(Qt::Horizontal, this);
    split->setHandleWidth(1);

    auto* side = new QWidget(split);
    side->setObjectName(QStringLiteral("qlSidebar"));
    auto* sl = new QVBoxLayout(side);
    sl->setContentsMargins(0, 0, 0, 0);
    tree_ = new QTreeWidget(side);
    tree_->setHeaderHidden(true);
    tree_->setIndentation(14);
    sl->addWidget(tree_);
    connect(tree_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        if (item && !item->data(0, kIdRole).toString().isEmpty())
            select_endpoint(item->data(0, kIdRole).toString());
    });

    // Centre: what it computes, and the inputs.
    auto* center_scroll = new QScrollArea(split);
    center_scroll->setWidgetResizable(true);
    center_scroll->setFrameShape(QFrame::NoFrame);
    auto* center = new QWidget(center_scroll);
    auto* cl = new QVBoxLayout(center);
    cl->setContentsMargins(16, 16, 16, 16);
    cl->setSpacing(10);
    title_ = new QLabel(center);
    title_->setObjectName(QStringLiteral("qlTitle"));
    cl->addWidget(title_);
    summary_ = new QLabel(center);
    summary_->setObjectName(QStringLiteral("qlSummary"));
    summary_->setWordWrap(true);
    cl->addWidget(summary_);
    form_host_ = new QWidget(center);
    form_ = new QFormLayout(form_host_);
    form_->setContentsMargins(0, 6, 0, 6);
    form_->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    form_->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    cl->addWidget(form_host_);
    auto* buttons = new QHBoxLayout;
    run_btn_ = new QPushButton(tr("RUN"), center);
    run_btn_->setObjectName(QStringLiteral("qlRun"));
    run_btn_->setCursor(Qt::PointingHandCursor);
    run_btn_->setToolTip(tr("Run this calculation (Enter in any field)"));
    connect(run_btn_, &QPushButton::clicked, this, &QuantLibScreen::run);
    reset_btn_ = new QPushButton(tr("DEFAULTS"), center);
    reset_btn_->setObjectName(QStringLiteral("qlReset"));
    reset_btn_->setCursor(Qt::PointingHandCursor);
    reset_btn_->setToolTip(tr("Put back the example inputs"));
    connect(reset_btn_, &QPushButton::clicked, this, &QuantLibScreen::reset_form);
    buttons->addWidget(run_btn_);
    buttons->addWidget(reset_btn_);
    buttons->addStretch(1);
    cl->addLayout(buttons);
    cl->addStretch(1);
    center_scroll->setWidget(center);

    // Right: the answer.
    auto* result_scroll = new QScrollArea(split);
    result_scroll->setObjectName(QStringLiteral("qlResults"));
    result_scroll->setWidgetResizable(true);
    result_scroll->setFrameShape(QFrame::NoFrame);
    auto* results = new QWidget(result_scroll);
    auto* rl = new QVBoxLayout(results);
    rl->setContentsMargins(16, 12, 16, 16);
    rl->setSpacing(8);
    status_ = new QLabel(results);
    status_->setObjectName(QStringLiteral("qlNote"));
    rl->addWidget(status_);
    result_host_ = new QWidget(results);
    result_layout_ = new QVBoxLayout(result_host_);
    result_layout_->setContentsMargins(0, 0, 0, 0);
    result_layout_->setSpacing(10);
    rl->addWidget(result_host_);
    rl->addStretch(1);
    result_scroll->setWidget(results);

    split->addWidget(side);
    split->addWidget(center_scroll);
    split->addWidget(result_scroll);
    split->setStretchFactor(0, 0);
    split->setStretchFactor(1, 2);
    split->setStretchFactor(2, 3);
    split->setSizes({290, 420, 600});
    root->addWidget(split, 1);

    title_->setText(tr("Loading calculations…"));
    run_btn_->setEnabled(false);
    reset_btn_->setEnabled(false);
}

// ── Catalogue ────────────────────────────────────────────────────────────────

void QuantLibScreen::load_catalog() {
    catalog_loading_ = true;
    title_->setText(tr("Loading calculations…"));
    QPointer<QuantLibScreen> self = this;
    services::QuantLibClient::instance().catalog([self](services::QuantLibReply r) {
        if (!self)
            return;
        self->catalog_loading_ = false;
        if (!r.ok) {
            self->title_->setText(tr("QuantLib is not available"));
            self->summary_->setText(r.error);
            self->clear_result();
            auto* retry = new QPushButton(tr("RETRY"), self->result_host_);
            retry->setObjectName(QStringLiteral("qlReset"));
            connect(retry, &QPushButton::clicked, self, [self]() {
                if (self)
                    self->load_catalog();
            });
            self->result_layout_->addWidget(retry, 0, Qt::AlignLeft);
            return;
        }
        self->catalog_ = r.data;
        self->badge_->setText(tr("QuantLib %1 · runs on this computer")
                                  .arg(r.data.value(QStringLiteral("quantlib_version")).toString()));
        self->build_tree();
    });
}

void QuantLibScreen::build_tree() {
    entries_.clear();
    tree_->clear();
    QHash<QString, QTreeWidgetItem*> groups;
    for (const QJsonValue& g : catalog_.value(QStringLiteral("groups")).toArray()) {
        auto* item = new QTreeWidgetItem(tree_, {g.toString().toUpper()});
        item->setFlags(Qt::ItemIsEnabled);
        item->setExpanded(true);
        groups.insert(g.toString(), item);
    }
    QString first;
    for (const QJsonValue& v : catalog_.value(QStringLiteral("endpoints")).toArray()) {
        const QJsonObject e = v.toObject();
        const QString id = e.value(QStringLiteral("id")).toString();
        auto* parent = groups.value(e.value(QStringLiteral("group")).toString());
        if (!parent || id.isEmpty())
            continue;
        entries_.insert(id, e);
        auto* item = new QTreeWidgetItem(parent, {e.value(QStringLiteral("name")).toString()});
        item->setData(0, kIdRole, id);
        item->setToolTip(0, e.value(QStringLiteral("summary")).toString());
        if (first.isEmpty())
            first = id;
    }
    const QString want = entries_.contains(pending_select_) ? pending_select_ : first;
    pending_select_.clear();
    if (!want.isEmpty())
        select_endpoint(want);
}

void QuantLibScreen::select_endpoint(const QString& id) {
    if (!entries_.contains(id))
        return;
    if (id == current_)
        return;
    remember_inputs();
    current_ = id;
    ++run_seq_; // an answer still on its way belongs to the calculation left behind
    set_running(false);
    // Keep the tree on the same item (a restore or a programmatic select).
    for (QTreeWidgetItemIterator it(tree_); *it; ++it) {
        if ((*it)->data(0, kIdRole).toString() == id) {
            if (tree_->currentItem() != *it) {
                QSignalBlocker block(tree_);
                tree_->setCurrentItem(*it);
            }
            break;
        }
    }
    const QJsonObject e = entries_.value(id);
    title_->setText(e.value(QStringLiteral("name")).toString().toUpper());
    summary_->setText(e.value(QStringLiteral("summary")).toString());
    build_form(e);
    clear_result();
    status_->setText(tr("Edit the inputs and press RUN."));
    ScreenStateManager::instance().notify_changed(this);
}

// ── Form ─────────────────────────────────────────────────────────────────────

void QuantLibScreen::build_form(const QJsonObject& entry) {
    while (form_->rowCount() > 0)
        form_->removeRow(0);
    fields_.clear();
    const QJsonObject typed = inputs_.value(entry.value(QStringLiteral("id")).toString());
    const QJsonArray params = entry.value(QStringLiteral("params")).toArray();
    for (const QJsonValue& pv : params) {
        const QJsonObject p = pv.toObject();
        const QString name = p.value(QStringLiteral("name")).toString();
        const QString type = p.value(QStringLiteral("type")).toString();
        const QString help = p.value(QStringLiteral("help")).toString();
        const QString shown = typed.contains(name) ? default_text(typed.value(name))
                                                   : default_text(p.value(QStringLiteral("default")));
        QWidget* field = nullptr;
        if (type == QLatin1String("choice")) {
            auto* combo = new QComboBox(form_host_);
            for (const QJsonValue& c : p.value(QStringLiteral("choices")).toArray())
                combo->addItem(c.toString());
            const int idx = combo->findText(shown);
            combo->setCurrentIndex(idx >= 0 ? idx : 0);
            field = combo;
        } else {
            auto* edit = new QLineEdit(shown, form_host_);
            if (type == QLatin1String("date"))
                edit->setPlaceholderText(tr("YYYY-MM-DD (blank = today)"));
            else if (type == QLatin1String("numbers") || type == QLatin1String("texts"))
                edit->setPlaceholderText(tr("Comma-separated"));
            connect(edit, &QLineEdit::returnPressed, this, &QuantLibScreen::run);
            field = edit;
        }
        field->setProperty("qlType", type);
        field->setProperty("qlDefault", default_text(p.value(QStringLiteral("default"))));
        field->setToolTip(help);
        field->setAccessibleName(p.value(QStringLiteral("label")).toString());
        auto* label = new QLabel(p.value(QStringLiteral("label")).toString(), form_host_);
        label->setObjectName(QStringLiteral("qlFieldLabel"));
        label->setToolTip(help);
        form_->addRow(label, field);
        fields_.insert(name, field);
    }
    const bool any = !params.isEmpty();
    reset_btn_->setEnabled(any);
    run_btn_->setEnabled(true);
}

QJsonObject QuantLibScreen::form_params() const {
    QJsonObject out;
    for (auto it = fields_.cbegin(); it != fields_.cend(); ++it) {
        if (auto* combo = qobject_cast<QComboBox*>(it.value())) {
            out.insert(it.key(), combo->currentText());
            continue;
        }
        auto* edit = qobject_cast<QLineEdit*>(it.value());
        const QString text = edit ? edit->text().trimmed() : QString();
        if (text.isEmpty())
            continue;
        const QString type = it.value()->property("qlType").toString();
        bool ok = false;
        const double d = text.toDouble(&ok);
        // A number that does not parse is sent as typed: the engine names the field in its error.
        if ((type == QLatin1String("number") || type == QLatin1String("int")) && ok)
            out.insert(it.key(), d);
        else
            out.insert(it.key(), text);
    }
    return out;
}

void QuantLibScreen::remember_inputs() {
    if (current_.isEmpty() || fields_.isEmpty())
        return;
    // Only what differs from the example is kept: a later default change still reaches the user.
    QJsonObject changed;
    for (auto it = fields_.cbegin(); it != fields_.cend(); ++it) {
        QString now;
        if (auto* combo = qobject_cast<QComboBox*>(it.value()))
            now = combo->currentText();
        else if (auto* edit = qobject_cast<QLineEdit*>(it.value()))
            now = edit->text().trimmed();
        if (now != it.value()->property("qlDefault").toString())
            changed.insert(it.key(), now);
    }
    if (changed.isEmpty())
        inputs_.remove(current_);
    else
        inputs_.insert(current_, changed);
}

void QuantLibScreen::reset_form() {
    inputs_.remove(current_);
    if (entries_.contains(current_))
        build_form(entries_.value(current_));
    ScreenStateManager::instance().notify_changed(this);
}

// ── Run ──────────────────────────────────────────────────────────────────────

void QuantLibScreen::set_running(bool running) {
    running_ = running;
    run_btn_->setEnabled(!running && !current_.isEmpty());
    run_btn_->setText(running ? tr("RUNNING…") : tr("RUN"));
}

void QuantLibScreen::run() {
    if (running_ || current_.isEmpty())
        return;
    remember_inputs();
    ScreenStateManager::instance().notify_changed(this);
    const QString endpoint = current_;
    const int seq = ++run_seq_;
    set_running(true);
    status_->setText(tr("Calculating…"));
    QPointer<QuantLibScreen> self = this;
    services::QuantLibClient::instance().call(endpoint, form_params(), [self, endpoint, seq](services::QuantLibReply r) {
        if (!self || seq != self->run_seq_ || endpoint != self->current_)
            return; // the user moved on
        self->set_running(false);
        if (!r.ok) {
            self->clear_result();
            self->status_->clear();
            self->show_message(r.error, true);
            return;
        }
        self->show_result(r.data);
    });
}

// ── Result ───────────────────────────────────────────────────────────────────

void QuantLibScreen::clear_result() {
    while (result_layout_->count() > 0) {
        QLayoutItem* item = result_layout_->takeAt(0);
        if (item->widget())
            item->widget()->deleteLater();
        delete item;
    }
}

void QuantLibScreen::show_message(const QString& text, bool error) {
    auto* label = new QLabel(text, result_host_);
    label->setObjectName(error ? QStringLiteral("qlError") : QStringLiteral("qlNote"));
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    result_layout_->addWidget(label);
}

void QuantLibScreen::show_result(const QJsonObject& data) {
    clear_result();
    status_->setText(tr("Calculated %1").arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss"))));

    const QJsonArray values = data.value(QStringLiteral("values")).toArray();
    if (!values.isEmpty()) {
        auto* t = make_table(result_host_, {tr("Result"), tr("Value")});
        t->horizontalHeader()->setVisible(false);
        t->setRowCount(values.size());
        for (int i = 0; i < values.size(); ++i) {
            const QJsonObject v = values.at(i).toObject();
            t->setItem(i, 0, new QTableWidgetItem(v.value(QStringLiteral("label")).toString()));
            auto* cell = new QTableWidgetItem(value_text(v));
            cell->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            t->setItem(i, 1, cell);
        }
        fit_rows(t);
        result_layout_->addWidget(t);
    }

    for (const QJsonValue& n : data.value(QStringLiteral("notes")).toArray()) {
        if (!n.toString().isEmpty())
            show_message(n.toString(), false);
    }

    const QJsonObject c = data.value(QStringLiteral("chart")).toObject();
    if (!c.isEmpty()) {
        auto* chart = new TimeSeriesChart(result_host_);
        chart->set_x_is_time(false);
        chart->set_show_mode_buttons(false);
        chart->set_zoom_enabled(false);
        chart->set_title(c.value(QStringLiteral("title")).toString());
        chart->set_export_name(c.value(QStringLiteral("title")).toString());
        const QString x_label = c.value(QStringLiteral("x_label")).toString();
        chart->set_time_formatter([x_label](double x) { return x_label + QStringLiteral(" ") + QString::number(x, 'g', 6); });
        chart->set_tick_time_formatter([](double x) { return QString::number(x, 'g', 6); });
        const bool percent = c.value(QStringLiteral("y_unit")).toString() == QLatin1String("%");
        chart->set_value_formatter(TimeSeriesChart::Axis::Left, [percent](double y) {
            if (y == 0.0)
                return percent ? QStringLiteral("0%") : QStringLiteral("0");
            return formatting::number(y, std::fabs(y) >= 100 ? 1 : (std::fabs(y) >= 1 ? 2 : 4)) +
                   (percent ? QStringLiteral("%") : QString());
        });
        int shown = 0;
        for (const QJsonValue& sv : c.value(QStringLiteral("series")).toArray()) {
            const QJsonObject s = sv.toObject();
            const QJsonArray xs = s.value(QStringLiteral("x")).toArray(), ys = s.value(QStringLiteral("y")).toArray();
            TimeSeriesChart::SeriesSpec spec;
            spec.name = s.value(QStringLiteral("name")).toString();
            for (qsizetype i = 0; i < std::min(xs.size(), ys.size()); ++i) {
                spec.xs.append(xs.at(i).toDouble());
                spec.ys.append(ys.at(i).isDouble() ? ys.at(i).toDouble() : std::nan(""));
            }
            if (spec.xs.size() > 1) {
                chart->add_series(spec);
                ++shown;
            }
        }
        chart->set_show_legend(shown > 1);
        chart->setFixedHeight(300);
        if (shown > 0)
            result_layout_->addWidget(chart);
        else
            chart->deleteLater();
    }

    const QJsonObject tbl = data.value(QStringLiteral("table")).toObject();
    if (!tbl.isEmpty()) {
        if (!tbl.value(QStringLiteral("title")).toString().isEmpty()) {
            auto* cap = new QLabel(tbl.value(QStringLiteral("title")).toString().toUpper(), result_host_);
            cap->setObjectName(QStringLiteral("qlSection"));
            result_layout_->addWidget(cap);
        }
        QStringList cols;
        for (const QJsonValue& col : tbl.value(QStringLiteral("columns")).toArray())
            cols << col.toString();
        auto* t = make_table(result_host_, cols);
        const QJsonArray rows = tbl.value(QStringLiteral("rows")).toArray();
        t->setRowCount(rows.size());
        for (int r = 0; r < rows.size(); ++r) {
            const QJsonArray row = rows.at(r).toArray();
            for (int k = 0; k < cols.size() && k < row.size(); ++k) {
                auto* cell = new QTableWidgetItem(cell_text(row.at(k)));
                if (row.at(k).isDouble())
                    cell->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                t->setItem(r, k, cell);
            }
        }
        fit_rows(t);
        result_layout_->addWidget(t);
    }
}

// ── State ────────────────────────────────────────────────────────────────────

QVariantMap QuantLibScreen::save_state() const {
    const_cast<QuantLibScreen*>(this)->remember_inputs();
    QVariantMap typed;
    for (auto it = inputs_.cbegin(); it != inputs_.cend(); ++it)
        typed.insert(it.key(), it.value().toVariantMap());
    return {{QStringLiteral("endpoint"), current_.isEmpty() ? pending_select_ : current_},
            {QStringLiteral("inputs"), typed}};
}

void QuantLibScreen::restore_state(const QVariantMap& state) {
    const QVariantMap typed = state.value(QStringLiteral("inputs")).toMap();
    inputs_.clear();
    for (auto it = typed.cbegin(); it != typed.cend(); ++it)
        inputs_.insert(it.key(), QJsonObject::fromVariantMap(it.value().toMap()));
    const QString id = state.value(QStringLiteral("endpoint")).toString();
    if (entries_.isEmpty()) {
        pending_select_ = id;
        return;
    }
    if (entries_.contains(id)) {
        current_.clear(); // rebuild the form from the restored inputs
        select_endpoint(id);
    }
}

} // namespace finterm::screens
