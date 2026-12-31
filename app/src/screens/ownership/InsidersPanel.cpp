#include "screens/ownership/InsidersPanel.h"

#include "screens/ownership/Form4Dialog.h"
#include "screens/ownership/InsiderActivity.h"
#include "screens/ownership/InsiderChart.h"
#include "screens/ownership/OwnershipFlags.h"
#include "screens/ownership/OwnershipUi.h"
#include "ui/components/ExternalLink.h"
#include "ui/components/TooltipText.h"
#include "ui/widgets/LoadingOverlay.h"
#include "ui/widgets/RememberedControls.h"
#include "ui/widgets/RememberedSplitter.h"

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSet>
#include <QSplitter>
#include <QStackedWidget>
#include <QTableWidget>
#include <QVBoxLayout>

#include <cmath>

namespace finterm::screens {

using namespace finterm::ownership;
using namespace finterm::screens::ownership_ui;

namespace {

QString role_short(const QStringList& roles) {
    QStringList out;
    for (const QString& r : roles) {
        if (r.compare(QLatin1String("Director"), Qt::CaseInsensitive) == 0)
            out << QStringLiteral("Dir");
        else if (r.contains(QLatin1String("Chief Executive"), Qt::CaseInsensitive) ||
                 r.startsWith(QLatin1String("CEO")))
            out << QStringLiteral("CEO");
        else if (r.contains(QLatin1String("Chief Financial"), Qt::CaseInsensitive) ||
                 r.startsWith(QLatin1String("CFO")))
            out << QStringLiteral("CFO");
        else if (r.contains(QLatin1String("General Counsel"), Qt::CaseInsensitive))
            out << QStringLiteral("GC");
        else if (r.contains(QLatin1String("10%")))
            out << QStringLiteral("10% owner");
        else
            out << r; // whole: the column is capped, and can be dragged wider
    }
    out.removeDuplicates();
    return out.join(QStringLiteral(", "));
}

QString money(double v) {
    return (v < 0 ? QStringLiteral("−$") : QStringLiteral("$")) + fmt::format_compact(std::abs(v));
}

QString plural(int n, const char* one) {
    return QStringLiteral("%1 %2%3").arg(n).arg(QLatin1String(one), n == 1 ? QString() : QStringLiteral("s"));
}

/// The two view buttons read as one control: the chosen one lit, the other dim.
QString view_button_style() {
    return QString("QPushButton{ background:%5; border:1px solid %6; border-radius:3px; color:%1;padding:3px 12px;"
                   "font-size:12px;font-weight:600;letter-spacing:1px;}"
                   "QPushButton:checked{ background:%7; color:%8; border-color:%8; }"
                   "QPushButton:hover{ background:%3; border-color:%4; color:%2;}")
        .arg(ui::colors::TEXT_ACTION(), ui::colors::TEXT_PRIMARY()).arg(finterm::ui::colors::BG_ACTION_HOVER()).arg(finterm::ui::colors::TEXT_SECONDARY())
        .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION())
        .arg(finterm::ui::colors::ACCENT_BG()).arg(finterm::ui::colors::AMBER());
}

} // namespace

InsidersPanel::InsidersPanel(QWidget* parent) : QWidget(parent) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(6);

    auto title = section_title(QStringLiteral("INSIDERS — FORM 4"));
    title_note_ = title.right;
    // The note has a row of its own. Beside the controls, which need about
    // 1,050px, it was left a column 45px wide on an ordinary pane and wrapped
    // to thirteen lines, pushing the chart down the page.
    title.widget->layout()->removeWidget(title_note_);
    title_note_->setParent(this);
    title_note_->setWordWrap(true);
    auto* bar = new QHBoxLayout;
    bar->setSpacing(8);
    bar->addWidget(title.widget);
    bar->addStretch(1);

    only_chip_ = new QPushButton;
    only_chip_->setCursor(Qt::PointingHandCursor);
    only_chip_->setToolTip(ui::tooltip_wrap(QStringLiteral("Show every insider again")));
    only_chip_->setStyleSheet(QString("QPushButton{color:%1;background:transparent;border:1px solid %1;"
                                      "padding:3px 10px;font-size:12px;}")
                                  .arg(ui::colors::AMBER()));
    only_chip_->hide();
    connect(only_chip_, &QPushButton::clicked, this, [this]() {
        only_insider_.clear();
        render();
    });
    bar->addWidget(only_chip_);

    show_all_ = new QCheckBox(QStringLiteral("grants and exercises"));
    show_all_->setToolTip(ui::tooltip_wrap(QStringLiteral(
        "Also list the rows that are not a decision to trade: grants, option exercises, shares withheld for tax, "
        "gifts. They are never in the totals.")));
    show_all_->setStyleSheet(QString("color:%1;font-size:12px;").arg(ui::colors::TEXT_SECONDARY()));
    connect(show_all_, &QCheckBox::toggled, this, [this](bool) { render(); });
    bar->addWidget(show_all_);

    // The list only: the totals and the chart always show both sides, since
    // a net figure with one side hidden is not a net figure.
    side_ = new QComboBox;
    side_->addItem(QStringLiteral("All"), 0);
    side_->addItem(QStringLiteral("Buys"), 1);
    side_->addItem(QStringLiteral("Sells"), 2);
    side_->setToolTip(ui::tooltip_wrap(QStringLiteral("Which rows the transaction list shows. The totals and the "
                                                      "chart keep both sides.")));
    ui::remember_choice(side_, QStringLiteral("ownership.insiders.side"));
    connect(side_, &QComboBox::activated, this, [this](int) { render(); });
    bar->addWidget(side_);

    view_tx_ = new QPushButton(QStringLiteral("TRANSACTIONS"));
    view_roster_ = new QPushButton(QStringLiteral("BY INSIDER"));
    view_proposed_ = new QPushButton(QStringLiteral("PROPOSED SALES"));
    for (auto* b : {view_tx_, view_roster_, view_proposed_}) {
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setStyleSheet(view_button_style());
        bar->addWidget(b);
    }
    view_roster_->setToolTip(ui::tooltip_wrap(
        QStringLiteral("One row per person: what they bought and sold in the period and what they still hold. "
                       "Double-click a row for that person's transactions.")));
    connect(view_tx_, &QPushButton::clicked, this, [this]() { show_view(0); });
    connect(view_roster_, &QPushButton::clicked, this, [this]() { show_view(1); });
    view_proposed_->setToolTip(ui::tooltip_wrap(
        QStringLiteral("Form 144: an insider's notice that they mean to sell. A notice, not a trade — the sale may "
                       "be smaller, later, or never made. For a foreign company, whose insiders file no Form 4, "
                       "it is the only insider selling EDGAR shows.")));
    connect(view_proposed_, &QPushButton::clicked, this, [this]() { show_view(2); });

    period_ = new QComboBox;
    period_->addItem(QStringLiteral("3 months"), 3);
    period_->addItem(QStringLiteral("6 months"), 6);
    period_->addItem(QStringLiteral("1 year"), 12);
    period_->addItem(QStringLiteral("2 years"), 24);
    period_->setCurrentIndex(2);
    period_->setToolTip(ui::tooltip_wrap(QStringLiteral("The period the totals, the chart and both tables cover.")));
    ui::remember_choice(period_, QStringLiteral("ownership.insiders.period"));
    connect(period_, &QComboBox::activated, this, [this](int) { render(); });
    bar->addWidget(period_);
    root->addLayout(bar);
    root->addWidget(title_note_);

    summary_ = new QLabel;
    summary_->setTextFormat(Qt::RichText);
    summary_->setWordWrap(true);
    summary_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    root->addWidget(summary_);

    // The chart and the tables share the height through a handle the reader
    // drags: someone studying where the trades fell wants a tall chart, and
    // someone reading forty sale lots wants the table. No ceiling on either.
    chart_ = new InsiderChart;
    chart_->setMinimumHeight(140);

    table_ =
        make_table({QStringLiteral("Traded"), QStringLiteral("Filed"), QStringLiteral("Insider"),
                    QStringLiteral("Role"), QStringLiteral("Action"), QStringLiteral("Shares"), QStringLiteral("Price"),
                    QStringLiteral("Value"), QStringLiteral("Held after"), QStringLiteral("Of holding"),
                    QStringLiteral("10b5-1"), QStringLiteral("1w"), QStringLiteral("1m"), QStringLiteral("3m")});
    table_->setMinimumHeight(80);
    table_->horizontalHeaderItem(9)->setToolTip(ui::tooltip_wrap(
        QStringLiteral("The trade against what the insider held before it. A sale of 2% of a holding and a sale "
                       "of 80% file the same form.")));
    connect(table_, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        if (auto* it = table_->item(row, 0))
            open_filing(it->data(Qt::UserRole).toString());
    });

    roster_ = make_table({QStringLiteral("Insider"), QStringLiteral("Role"), QStringLiteral("Bought"),
                          QStringLiteral("Buys"), QStringLiteral("Sold"), QStringLiteral("Sells"),
                          QStringLiteral("Net shares"), QStringLiteral("Of holding"), QStringLiteral("Holds"),
                          QStringLiteral("% of company"), QStringLiteral("Last trade"), QStringLiteral("Habit")});
    roster_->setMinimumHeight(80);
    roster_->horizontalHeaderItem(7)->setToolTip(
        ui::tooltip_wrap(QStringLiteral("Net shares over the period against what they held before its first trade.")));
    roster_->horizontalHeaderItem(8)->setToolTip(ui::tooltip_wrap(
        QStringLiteral("Shares after their newest filed line in the common stock. A holding through a trust is "
                       "reported on its own line, so read this as at least.")));
    roster_->horizontalHeaderItem(9)->setToolTip(
        ui::tooltip_wrap(QStringLiteral("Holds ÷ shares outstanding. Blank until the share count has loaded.")));
    roster_->horizontalHeaderItem(11)->setToolTip(ui::tooltip_wrap(
        QStringLiteral("From this person's open-market trades in this stock over four years. Routine: traded in "
                       "the same calendar month three years running — a schedule, not a view. Opportunistic: "
                       "traded three years running with no such month; the trades found to carry information. "
                       "Blank: too little history to say, which is most insiders.")));
    connect(roster_, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        if (auto* it = roster_->item(row, 0)) {
            only_insider_ = it->data(Qt::UserRole).toString();
            show_view(0);
        }
    });

    proposed_ =
        make_table({QStringLiteral("Filed"), QStringLiteral("Person"), QStringLiteral("Relationship"),
                    QStringLiteral("Shares"), QStringLiteral("Value"), QStringLiteral("Sale date"),
                    QStringLiteral("Shares from"), QStringLiteral("10b5-1 plan"), QStringLiteral("Sold prior 3m")});
    proposed_->setMinimumHeight(80);
    proposed_->horizontalHeaderItem(5)->setToolTip(
        ui::tooltip_wrap(QStringLiteral("The approximate date of sale the notice gives.")));
    proposed_->horizontalHeaderItem(6)->setToolTip(ui::tooltip_wrap(
        QStringLiteral("How the shares to be sold were acquired, as the notice states it. Vested stock is pay "
                       "being sold; an open-market purchase being sold is a position being closed.")));
    proposed_->horizontalHeaderItem(7)->setToolTip(ui::tooltip_wrap(
        QStringLiteral("The date the 10b5-1 plan was adopted, when the notice names one: the sale was scheduled "
                       "then, not decided now.")));
    proposed_->horizontalHeaderItem(8)->setToolTip(ui::tooltip_wrap(
        QStringLiteral("What the same person already sold in the three months before the notice, as it reports.")));
    connect(proposed_, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        if (auto* it = proposed_->item(row, 0)) {
            // The stored URL is the raw XML; EDGAR renders the same document
            // one folder down.
            QString url = it->data(Qt::UserRole).toString();
            const auto slash = url.lastIndexOf(QLatin1Char('/'));
            if (slash > 0 && url.endsWith(QLatin1String(".xml")))
                url.insert(slash + 1, QStringLiteral("xsl144X01/"));
            if (!url.isEmpty())
                ui::open_external_link(url);
        }
    });

    views_ = new QStackedWidget;
    views_->addWidget(table_);
    views_->addWidget(roster_);
    views_->addWidget(proposed_);
    busy_ = new ui::LoadingOverlay(views_); // the tables have the room
    views_->setMinimumHeight(90);
    auto* split = new QSplitter(Qt::Vertical);
    split->setChildrenCollapsible(false);
    split->setHandleWidth(7);
    // A grip the eye can find: the theme's handle is the colour of the page.
    split->setStyleSheet(QString("QSplitter::handle{background:%1;margin:2px 0;}"
                                 "QSplitter::handle:hover{background:%2;}")
                             .arg(ui::colors::BORDER_DIM(), ui::colors::AMBER()));
    split->addWidget(chart_);
    split->addWidget(views_);
    split->setStretchFactor(0, 2);
    split->setStretchFactor(1, 3);
    split->setSizes({240, 320});
    split->handle(1)->setToolTip(ui::tooltip_wrap(QStringLiteral("Drag to give the chart or the table more room")));
    ui::remember_splitter(split, QStringLiteral("ownership.insiders.chart"));
    root->addWidget(split, 1);

    foot_ = note_label();
    root->addWidget(foot_);
    view_tx_->setChecked(true);
    clear();
}

void InsidersPanel::show_view(int index) {
    views_->setCurrentIndex(index);
    view_tx_->setChecked(index == 0);
    view_roster_->setChecked(index == 1);
    view_proposed_->setChecked(index == 2);
    render();
}

void InsidersPanel::open_filing(const QString& url) {
    // The filing's URL is raw XML; every transaction on that accession is
    // already parsed, so the filing is rendered here with EDGAR one click away.
    QVector<InsiderTransaction> filing;
    for (const auto& t : snap_.transactions)
        if (t.source_url == url)
            filing.push_back(t);
    if (filing.isEmpty())
        return;
    Form4Dialog dlg(filing, snap_.company.isEmpty() ? snap_.symbol : snap_.company, this);
    dlg.exec();
}

void InsidersPanel::clear() {
    snap_ = {};
    shown_.clear();
    loading_ = false;
    only_insider_.clear();
    only_chip_->hide();
    busy_->hide_loading();
    table_->setRowCount(0);
    roster_->setRowCount(0);
    proposed_->setRowCount(0);
    view_proposed_->setText(QStringLiteral("PROPOSED SALES"));
    chart_->set_data({}, {}, {}, {}, {});
    chart_->set_empty_text({});
    summary_->clear();
    title_note_->clear();
    foot_->clear();
}

void InsidersPanel::set_snapshot(const OwnershipSnapshot& snap, bool loading) {
    if (snap.symbol != snap_.symbol)
        only_insider_.clear();
    // The page's snapshot is published as each of its seven sources lands,
    // and only three of them are read here. Rendering on every one built the
    // tables, the chart and the summary eight times a load to show the same
    // thing; this is what the panel shows, in short, and it renders when
    // that changes.
    double traded = 0.0;
    for (const auto& t : snap.transactions)
        traded += t.value.value_or(0.0) + t.shares.value_or(0.0);
    const QString now =
        QStringList{QString::number(traded, 'g', 15),
                    snap.symbol,
                    snap.company,
                    QString::number(snap.vendor.shares_outstanding.value_or(0.0)),
                    snap.edgar_error,
                    snap.proposed_error,
                    QString::number(snap.edgar_ok),
                    QString::number(loading),
                    QString::number(snap.returns_ok),
                    QString::number(snap.returns_failed),
                    QString::number(snap.transactions.size()),
                    QString::number(snap.closes.size()),
                    QString::number(snap.closes.isEmpty() ? 0.0 : snap.closes.last().close),
                    snap.closes.isEmpty() ? QString() : snap.closes.last().date.toString(Qt::ISODate),
                    snap.transactions.isEmpty() ? QString()
                                                : snap.transactions.first().filed_date.toString(Qt::ISODate),
                    QString::number(snap.proposed.size()),
                    QString::number(snap.proposed_truncated),
                    QString::number(snap.proposed_unparsed),
                    QString::number(snap.proposed_months),
                    QString::number(snap.insiders.size()),
                    QString::number(snap.filings_truncated),
                    snap.filings_unread_from.toString(Qt::ISODate),
                    QString::number(snap.history_filings_left),
                    QString::number(snap.insider_rows_filed_as_owner),
                    QString::number(snap.window_months)}
            .join(QChar(0x1f));
    snap_ = snap;
    loading_ = loading;
    if (now == shown_)
        return;
    shown_ = now;
    render();
}

void InsidersPanel::render() {
    const auto& s = snap_;
    busy_->set_loading(!s.edgar_ok && loading_ && s.edgar_error.isEmpty(),
                       QStringLiteral("READING FORM 4 FILINGS\u2026"));
    const bool tx_view = views_->currentIndex() == 0;
    show_all_->setVisible(tx_view);
    side_->setVisible(tx_view);
    only_chip_->setVisible(!only_insider_.isEmpty());
    // "&" in a button's text is a shortcut marker: "Bill & Melinda Gates
    // Foundation" lost it and gained an Alt-key that cleared the filter.
    only_chip_->setText(
        QStringLiteral("%1  ✕").arg(QString(only_insider_).replace(QLatin1Char('&'), QLatin1String("&&"))));

    if (!s.edgar_ok) {
        table_->setRowCount(0);
        roster_->setRowCount(0);
        proposed_->setRowCount(0);
        chart_->set_data({}, {}, {}, {}, {});
        const bool pending = loading_ && s.edgar_error.isEmpty();
        chart_->set_empty_text(pending                   ? QStringLiteral("Reading Form 4 filings from EDGAR — each "
                                                                                            "filing is its own document, so a busy "
                                                                                            "issuer takes a minute.")
                               : s.edgar_error.isEmpty() ? QString()
                                                         : QStringLiteral("EDGAR: ") + s.edgar_error);
        title_note_->setText(pending ? QStringLiteral("loading…") : QString());
        summary_->clear();
        foot_->clear();
        return;
    }

    // The period never reaches past what was fetched: asking for two years of
    // an issuer whose window is one would total half the period as silence.
    const int fetched = s.window_months > 0 ? s.window_months : 24;
    const int months = std::min(period_->currentData().toInt(), fetched);
    const QDate to = QDate::currentDate();
    const QDate from = to.addMonths(-months);

    const auto clusters = find_cluster_buys(s.transactions);
    // Narrowed to one person, the chart is that person's timing record: where
    // the price was each time they traded, with nobody else's trades in it.
    QVector<InsiderTransaction> theirs;
    if (!only_insider_.isEmpty())
        for (const auto& t : s.transactions)
            if (t.insider == only_insider_)
                theirs.push_back(t);
    const auto& charted = only_insider_.isEmpty() ? s.transactions : theirs;
    chart_->set_data(charted, only_insider_.isEmpty() ? clusters : QVector<BuyCluster>{}, s.closes, from, to);
    chart_->set_price_failed(s.returns_failed && s.closes.isEmpty());
    int open_market = 0, in_period_rows = 0;
    for (const auto& t : s.transactions) {
        if (!in_period(t, from, to))
            continue;
        ++in_period_rows;
        if (is_decision(t))
            ++open_market;
    }
    chart_->set_empty_text(
        s.transactions.isEmpty() ? QStringLiteral("No Form 4 filings in the last %1 months.").arg(fetched)
        : in_period_rows == 0    ? QStringLiteral("No Form 4 rows in the last %1 months. Widen the period to see "
                                                     "the older filings.")
                                    .arg(months)
                              : QStringLiteral("%1 rows in the last %2 months, none of them open-market buys or "
                                               "sells — all grants, option exercises or tax withholding.")
                                    .arg(in_period_rows)
                                    .arg(months));

    if (open_market == 0 && !s.proposed.isEmpty())
        chart_->set_empty_text(
            QStringLiteral("No open-market Form 4 trades in the last %1 months. %2 Form 144 notice%3 of proposed "
                           "sale %4 on file — see PROPOSED SALES. A foreign company's insiders file no Form 4, "
                           "so for one of those the notices are all there is.")
                .arg(months)
                .arg(s.proposed.size())
                .arg(s.proposed.size() == 1 ? QString() : QStringLiteral("s"),
                     s.proposed.size() == 1 ? QStringLiteral("is") : QStringLiteral("are")));

    // The empty chart speaks for what it was given. Narrowed to one person it
    // must not report on everyone: others may have traded, and the line above
    // says so.
    if (!only_insider_.isEmpty())
        chart_->set_empty_text(QStringLiteral("%1 made no open-market trade in the last %2 months. Widen the "
                                              "period, or click the name above to show everyone again.")
                                   .arg(only_insider_)
                                   .arg(months));

    QString note =
        QStringLiteral("last %1 months · %2 open-market of %3 rows").arg(months).arg(open_market).arg(in_period_rows);
    for (const auto& c : clusters) {
        if (c.end < from)
            continue;
        note += QStringLiteral(" · <span style='color:%1;'>cluster: %2 insiders bought %3–%4</span>")
                    .arg(ui::colors::AMBER())
                    .arg(c.insiders.size())
                    .arg(c.start.toString(QStringLiteral("d MMM")), c.end.toString(QStringLiteral("d MMM")));
        break;
    }
    title_note_->setText(note);

    render_summary(from, to);
    // The count rides on the button, so a reader on another view knows
    // whether there is anything behind it.
    const auto notices = std::count_if(s.proposed.cbegin(), s.proposed.cend(),
                                       [&](const ProposedSale& n) { return n.filed >= from && n.filed <= to; });
    view_proposed_->setText(notices == 0 ? QStringLiteral("PROPOSED SALES")
                                         : QStringLiteral("PROPOSED SALES  %1").arg(notices));
    // The table in view only; show_view() renders on a switch.
    switch (views_->currentIndex()) {
        case 1:
            render_roster(from, to);
            break;
        case 2:
            render_proposed(from, to);
            break;
        default:
            render_transactions(from, to);
    }

    QStringList notes;
    if (views_->currentIndex() == 2) {
        if (!s.proposed_error.isEmpty())
            notes << QStringLiteral("<span style='color:%1;'>Form 144: %2</span>")
                         .arg(ui::colors::AMBER(), s.proposed_error.toHtmlEscaped());
        else
            notes << QStringLiteral("Form 144 notices filed in the last %1 months — a notice of intent, not a "
                                    "completed sale; double-click to read one on EDGAR")
                         .arg(std::min(months, s.proposed_months > 0 ? s.proposed_months : months));
        if (s.proposed_truncated > 0)
            notes << QStringLiteral("%1 older notices not read yet — each reload reads more").arg(s.proposed_truncated);
        if (s.proposed_unparsed > 0)
            notes << QStringLiteral("%1 filed on paper or as a PDF, with nothing to read").arg(s.proposed_unparsed);
        foot_->setText(notes.join(QStringLiteral(" · ")));
        return;
    }
    if (views_->currentIndex() == 1 && s.history_filings_left > 0)
        notes << QStringLiteral("habit: %1 older filings still to read, so nobody is called opportunistic yet — "
                                "each reload reads more")
                     .arg(s.history_filings_left);
    if (tx_view && !show_all_->isChecked() && in_period_rows > open_market)
        notes << QStringLiteral("%1 grants, exercises and withholding rows hidden").arg(in_period_rows - open_market);
    // The choice is remembered, so it can be met on a stock it empties: left
    // on Sells, a company with only buys showed green markers over a bare
    // table and nothing to say why.
    if (const int side = side_->currentData().toInt(); tx_view && side != 0) {
        int hidden = 0;
        for (const auto& t : charted)
            if (in_period(t, from, to) && (show_all_->isChecked() || is_decision(t)) && t.acquired == (side == 2))
                ++hidden;
        if (hidden > 0)
            notes << QStringLiteral("<span style='color:%1;'>%2 %3 not listed — the list is set to %4</span>")
                         .arg(ui::colors::AMBER())
                         .arg(hidden)
                         .arg(side == 2 ? QStringLiteral("buys") : QStringLiteral("sells"),
                              side == 2 ? QStringLiteral("Sells") : QStringLiteral("Buys"));
    }
    // Only a warning when it bites, and measured by FILED date: the filings
    // are read newest-filed first, and a late filing can carry a trade far
    // older than its neighbours, so the oldest trade read says nothing about
    // how far back the reading reaches. A trade is never filed before it is
    // made, so a period that starts after the newest unread filing is whole.
    if (s.filings_truncated > 0 && (!s.filings_unread_from.isValid() || s.filings_unread_from >= from))
        notes << QStringLiteral("<span style='color:%1;'>%2 filings%3 not read yet — the totals and the chart are "
                                "short of the full %4 months; each reload reads more</span>")
                     .arg(ui::colors::AMBER())
                     .arg(s.filings_truncated)
                     .arg(s.filings_unread_from.isValid()
                              ? QStringLiteral(" from %1 and earlier")
                                    .arg(s.filings_unread_from.toString(QStringLiteral("d MMM yyyy")))
                              : QString())
                     .arg(months);
    if (s.insider_rows_filed_as_owner > 0) {
        QString where = s.insider_other_issuers.mid(0, 3).join(QStringLiteral(", "));
        if (s.insider_other_issuers.size() > 3)
            where += QStringLiteral(" and %1 more").arg(s.insider_other_issuers.size() - 3);
        notes << QStringLiteral("%1 rows this company filed about %2 — shown on those companies")
                     .arg(s.insider_rows_filed_as_owner)
                     .arg(where.isEmpty() ? QStringLiteral("other issuers") : where);
    }
    notes << QStringLiteral("1w / 1m / 3m: the stock since the trade date, shown after the fact — never a forecast");
    foot_->setText(notes.join(QStringLiteral(" · ")));
}

void InsidersPanel::render_summary(const QDate& from, const QDate& to) {
    QVector<InsiderTransaction> theirs;
    if (!only_insider_.isEmpty())
        for (const auto& t : snap_.transactions)
            if (t.insider == only_insider_)
                theirs.push_back(t);
    const auto& counted = only_insider_.isEmpty() ? snap_.transactions : theirs;
    const ActivitySummary a = summarize_activity(counted, from, to);
    const QString dim = ui::colors::TEXT_SECONDARY();
    auto block = [&](const QString& label, const QString& figure, const QString& colour, const QStringList& lines) {
        return QStringLiteral("<td style='padding-right:36px;' valign='top'>"
                              "<div style='color:%1;font-size:12px;letter-spacing:1px;'>%2</div>"
                              "<div style='color:%3;font-size:18px;font-weight:700;'>%4</div>"
                              "<div style='color:%1;font-size:12px;'>%5</div></td>")
            .arg(dim, label, colour, figure, lines.join(QStringLiteral("<br/>")));
    };

    // Notices of the last 90 days: Rule 144 gives the seller three months to
    // act on one, so these are the sales that may still be coming.
    QString proposed_block;
    if (only_insider_.isEmpty()) {
        double value = 0.0;
        QSet<QString> people;
        for (const auto& n : snap_.proposed)
            if (n.filed >= to.addDays(-90) && !n.amendment) {
                value += n.value.value_or(0.0);
                people.insert(n.person);
            }
        if (!people.isEmpty())
            proposed_block = block(QStringLiteral("PROPOSED — FORM 144"), money(value), ui::colors::AMBER(),
                                   {QStringLiteral("%1 · notices of the last 90 days")
                                        .arg(people.size() == 1 ? QStringLiteral("1 person")
                                                                : QStringLiteral("%1 people").arg(people.size())),
                                    QStringLiteral("intent to sell, not yet a sale")});
    }

    if (!a.any()) {
        // No Form 4 trades — the whole of what a foreign issuer's page has —
        // still leaves the notices to show.
        if (proposed_block.isEmpty())
            summary_->clear();
        else
            summary_->setText(QStringLiteral("<table cellspacing='0' cellpadding='0'><tr>") + proposed_block +
                              QStringLiteral("</tr></table>"));
        return;
    }

    QStringList bought;
    if (a.buys > 0)
        bought << QStringLiteral("%1 · %2 · last %3")
                      .arg(plural(a.buyers, "insider"), plural(a.buys, "trade"),
                           a.last_buy.toString(QStringLiteral("d MMM yyyy")));
    else if (a.unscored_buys > 0)
        bought << QStringLiteral("no buy that counts — the open-market buying was by 10% owners or under plans");
    else
        bought << QStringLiteral("no insider bought on the open market");
    auto largest = [&](const InsiderTransaction* t, int trades) -> QString {
        // With one trade the largest is the total, already stated.
        if (!t || trades < 2)
            return {};
        return QStringLiteral("largest %1 — %2, %3")
            .arg(money(t->value.value_or(0.0)), t->insider.toHtmlEscaped(),
                 t->date.toString(QStringLiteral("d MMM yyyy")));
    };
    // Average prices and the quote are only set side by side when they are
    // in the same unit; see trades_priced_off_quote().
    const int off_quote = trades_priced_off_quote(counted, snap_.closes, from, to);
    if (const auto px = a.avg_buy_price(); px && off_quote == 0)
        bought << QStringLiteral("average price %1").arg(fmt::format_money(*px));
    if (const QString l = largest(a.largest_buy, a.buys); !l.isEmpty())
        bought << l;
    if (a.unscored_buys > 0)
        bought << QStringLiteral("plus %1 by 10% owners or under plans, not counted").arg(money(a.unscored_buy_value));

    QStringList sold;
    if (a.sells > 0) {
        sold << QStringLiteral("%1 · %2 · last %3")
                    .arg(plural(a.sellers, "insider"), plural(a.sells, "trade"),
                         a.last_sell.toString(QStringLiteral("d MMM yyyy")));
        if (const auto px = a.avg_sell_price(); px && off_quote == 0)
            sold << QStringLiteral("average price %1").arg(fmt::format_money(*px));
        if (const QString l = largest(a.largest_sell, a.sells); !l.isEmpty())
            sold << l;
        if (const auto share = a.plan_sell_share(); share && *share > 0.0)
            sold << QStringLiteral("%1 of it under 10b5-1 plans, scheduled in advance").arg(pct_or_dash(share, 0));
    } else {
        sold << QStringLiteral("no insider sold on the open market");
    }

    const double net = a.net_value();
    QStringList net_lines;
    // A share count summed across two units (ordinary shares and ADSs) is a
    // number of nothing; the dollars are the net then.
    if (off_quote == 0)
        net_lines << QStringLiteral("%1%2 shares")
                         .arg(a.net_shares() < 0 ? QStringLiteral("−") : QStringLiteral("+"),
                              fmt::format_compact(std::abs(a.net_shares())));
    // The one sentence of reading the figures need, taken from the evidence
    // rather than from the sign: selling is the normal state of a company
    // that pays in stock, and only buying has been followed by anything.
    if (off_quote > 0)
        net_lines << QStringLiteral("<span style='color:%1;'>%2 filed at prices in another unit than the quote "
                                    "(another share class, or before a split) — dollar values hold, average "
                                    "prices are not shown</span>")
                         .arg(ui::colors::AMBER(), plural(off_quote, "trade"));
    else if (!snap_.closes.isEmpty())
        net_lines << QStringLiteral("stock now %1").arg(fmt::format_money(snap_.closes.last().close));
    if (a.buys == 0 && a.sells == 0)
        net_lines << QStringLiteral("nothing here to read: no counted buy, and no sale");
    else if (a.buys == 0)
        net_lines << QStringLiteral("selling alone is not a signal — insiders are paid in stock");
    else if (a.buyers >= 2)
        net_lines << QStringLiteral("several insiders buying is the pattern worth reading");
    else
        net_lines << QStringLiteral("buys are the informative side; sells rarely are");

    summary_->setText(QStringLiteral("<table cellspacing='0' cellpadding='0'><tr>") +
                      block(QStringLiteral("BOUGHT"), money(a.buy_value),
                            a.buys > 0 ? ui::colors::GREEN() : ui::colors::TEXT_PRIMARY(), bought) +
                      block(QStringLiteral("SOLD"), money(a.sell_value),
                            a.sells > 0 ? ui::colors::RED() : ui::colors::TEXT_PRIMARY(), sold) +
                      block(QStringLiteral("NET"), money(net),
                            net > 0   ? ui::colors::GREEN()
                            : net < 0 ? ui::colors::RED()
                                      : ui::colors::TEXT_PRIMARY(),
                            net_lines) +
                      proposed_block + QStringLiteral("</tr></table>"));
}

void InsidersPanel::render_transactions(const QDate& from, const QDate& to) {
    const auto& s = snap_;
    const bool all = show_all_->isChecked();
    const int side = side_->currentData().toInt();
    QVector<const InsiderTransaction*> rows;
    for (const auto& t : s.transactions) {
        if (!in_period(t, from, to) || (!only_insider_.isEmpty() && t.insider != only_insider_))
            continue;
        if (side == 1 && !t.acquired)
            continue;
        if (side == 2 && t.acquired)
            continue;
        if (all || is_decision(t))
            rows.push_back(&t);
    }

    table_->setUpdatesEnabled(false);
    table_->setRowCount(rows.size());
    for (int i = 0; i < rows.size(); ++i) {
        const auto& t = *rows[i];
        // Only decisions carry a direction colour; a 10% owner's or a plan
        // buy is a decision the evidence says not to score, so it is dimmed.
        QString colour;
        if (t.open_market && !t.derivative)
            colour = t.acquired ? (t.scorable_buy() ? ui::colors::GREEN() : ui::colors::TEXT_SECONDARY())
                                : ui::colors::RED();
        else
            colour = ui::colors::TEXT_SECONDARY();

        auto* traded = cell(date_or_dash(t.date), colour);
        traded->setData(Qt::UserRole, t.source_url);
        traded->setToolTip(ui::tooltip_wrap(QStringLiteral("Double-click to read the filing")));
        table_->setItem(i, 0, traded);
        auto* filed = cell(date_or_dash(t.filed_date), ui::colors::TEXT_SECONDARY());
        // Form 4 is due two business days after the trade. A filing weeks
        // late was not public when the price moved, and is worth knowing.
        if (t.date.isValid() && t.filed_date.isValid() && t.date.daysTo(t.filed_date) > 5) {
            filed->setForeground(QColor(ui::colors::AMBER()));
            filed->setToolTip(ui::tooltip_wrap(QStringLiteral("Filed %1 days after the trade; Form 4 is due in two "
                                                              "business days.")
                                                   .arg(t.date.daysTo(t.filed_date))));
        }
        table_->setItem(i, 1, filed);
        auto* who = cell(t.insider);
        who->setToolTip(ui::tooltip_wrap(
            t.roles.isEmpty() ? t.insider : t.insider + QStringLiteral(" — ") + t.roles.join(QStringLiteral(", "))));
        table_->setItem(i, 2, who);
        table_->setItem(i, 3, cell(role_short(t.roles), ui::colors::TEXT_SECONDARY()));

        QString action = t.code_label.isEmpty() ? t.code : t.code_label;
        if (t.open_market && !t.derivative)
            action = t.acquired ? QStringLiteral("Buy") : QStringLiteral("Sell");
        else if (t.derivative)
            action += QStringLiteral(" (deriv)");
        auto* act = cell(action, colour);
        if (t.acquired && t.ten_percent_owner && t.open_market)
            act->setToolTip(ui::tooltip_wrap(QStringLiteral("10% owner, not a company insider — not scored")));
        table_->setItem(i, 4, act);

        table_->setItem(i, 5, num_cell(compact_or_dash(t.shares), colour));
        auto* price = num_cell(t.price ? fmt::format_money(*t.price) : fmt::placeholder());
        if (is_decision(t) && trades_priced_off_quote({t}, s.closes, {}, {}) > 0) {
            price->setForeground(QColor(ui::colors::AMBER()));
            price->setToolTip(ui::tooltip_wrap(
                QStringLiteral("Not the unit the stock is quoted in: the close that day was %1. Another share "
                               "class (ordinary shares against ADSs), or a trade before a split.")
                    .arg(fmt::format_money(close_on_or_before(s.closes, t.date).value_or(0.0)))));
        }
        table_->setItem(i, 6, price);
        table_->setItem(i, 7, num_cell(compact_or_dash(t.value), colour));
        table_->setItem(i, 8, num_cell(compact_or_dash(t.shares_held_after), ui::colors::TEXT_SECONDARY()));

        // Open-market rows only: a grant "raising a holding 40%" is pay.
        const auto change = is_decision(t) ? holding_change(t) : std::nullopt;
        auto* of_holding = num_cell(pct_or_dash(change, 1, true), change ? colour : QString());
        if (!change && is_decision(t) && t.acquired && t.shares && t.shares_held_after &&
            *t.shares_held_after <= *t.shares) {
            of_holding->setText(QStringLiteral("new"));
            of_holding->setForeground(QColor(colour));
            of_holding->setToolTip(ui::tooltip_wrap(QStringLiteral("A first holding on this line of the filing.")));
        }
        table_->setItem(i, 9, of_holding);

        auto* plan = cell(!t.plan_10b5_1   ? fmt::placeholder()
                          : *t.plan_10b5_1 ? QStringLiteral("plan")
                                           : QStringLiteral("no"),
                          ui::colors::TEXT_SECONDARY(), Qt::AlignCenter);
        plan->setToolTip(ui::tooltip_wrap(!t.plan_10b5_1   ? QStringLiteral("Filed before the 10b5-1 checkbox existed")
                                          : *t.plan_10b5_1 ? QStringLiteral("10b5-1 plan trade — not scored")
                                                           : QStringLiteral("Not a plan trade.")));
        table_->setItem(i, 10, plan);

        auto ret = [&](const std::optional<double>& v, const QDate& due) {
            auto* it = num_cell(v ? pct_or_dash(v, 1, true) : fmt::placeholder(), signed_colour(v));
            if (!v) {
                it->setToolTip(ui::tooltip_wrap(
                    !t.open_market || t.derivative ? QStringLiteral("Returns are computed for open-market trades only.")
                    : due > QDate::currentDate()
                        ? QStringLiteral("Not yet — the window ends %1.").arg(due.toString(QStringLiteral("d MMM")))
                    : s.returns_ok     ? QStringLiteral("No close on file for this window.")
                    : s.returns_failed ? QStringLiteral("Price history unavailable — reload to try again.")
                                       : QStringLiteral("Price history not loaded yet.")));
            }
            return it;
        };
        table_->setItem(i, 11, ret(t.ret_1w, t.date.addDays(7)));
        table_->setItem(i, 12, ret(t.ret_1m, t.date.addMonths(1)));
        table_->setItem(i, 13, ret(t.ret_3m, t.date.addMonths(3)));
    }
    table_->setUpdatesEnabled(true);
    table_->resizeColumnsToContents();
    table_->setColumnWidth(2, qMin(qMax(table_->columnWidth(2), 150), 220));
    table_->setColumnWidth(3, qMin(table_->columnWidth(3), 170));
    fill_width(table_, {2, 3}); // capped for a narrow pane; whole where there is room
}

void InsidersPanel::render_roster(const QDate& from, const QDate& to) {
    const auto rows = insider_roster(snap_.transactions, from, to);
    roster_->setUpdatesEnabled(false);
    roster_->setRowCount(rows.size());
    for (int i = 0; i < rows.size(); ++i) {
        const auto& r = rows[i];
        auto* who = cell(r.insider);
        who->setData(Qt::UserRole, r.insider);
        who->setToolTip(ui::tooltip_wrap(QStringLiteral("Double-click for this person's transactions")));
        roster_->setItem(i, 0, who);
        roster_->setItem(i, 1, cell(role_short(r.roles), ui::colors::TEXT_SECONDARY()));
        // Buying the totals do not count — a 10% owner's, or under a plan —
        // is shown and not coloured, as in the list and on the chart.
        const QString buy_colour = r.buys == 0          ? QString()
                                   : r.scored_buys == 0 ? ui::colors::TEXT_SECONDARY()
                                                        : ui::colors::GREEN();
        roster_->setItem(i, 2, num_cell(r.buys ? money(r.buy_value) : fmt::placeholder(), buy_colour));
        roster_->setItem(i, 3, num_cell(r.buys ? QString::number(r.buys) : fmt::placeholder(), buy_colour));
        const QString sell_colour = r.sells ? ui::colors::RED() : QString();
        roster_->setItem(i, 4, num_cell(r.sells ? money(r.sell_value) : fmt::placeholder(), sell_colour));
        roster_->setItem(i, 5, num_cell(r.sells ? QString::number(r.sells) : fmt::placeholder(), sell_colour));
        const QString net_colour = r.net_shares > 0 ? buy_colour : r.net_shares < 0 ? ui::colors::RED() : QString();
        roster_->setItem(i, 6,
                         num_cell((r.net_shares < 0 ? QStringLiteral("−") : QStringLiteral("+")) +
                                      fmt::format_compact(std::abs(r.net_shares)),
                                  net_colour));
        roster_->setItem(i, 7, num_cell(pct_or_dash(r.change, 1, true), r.change ? net_colour : QString()));
        auto* holds = num_cell(compact_or_dash(r.held), ui::colors::TEXT_SECONDARY());
        if (r.held_as_of.isValid())
            holds->setToolTip(ui::tooltip_wrap(
                QStringLiteral("As filed %1").arg(r.held_as_of.toString(QStringLiteral("d MMM yyyy")))));
        roster_->setItem(i, 8, holds);
        const auto& out = snap_.vendor.shares_outstanding;
        const std::optional<double> of_company =
            r.held && out && *out > 0.0 && *r.held <= *out ? std::optional<double>(*r.held / *out) : std::nullopt;
        roster_->setItem(i, 9, num_cell(pct_or_dash(of_company, 2), ui::colors::TEXT_SECONDARY()));
        roster_->setItem(i, 10, cell(date_or_dash(r.last_trade), ui::colors::TEXT_SECONDARY()));
        const InsiderProfile* profile = nullptr;
        for (const auto& p : snap_.insiders)
            if (p.insider == r.insider)
                profile = &p;
        QString habit = fmt::placeholder(), why;
        if (profile && profile->pattern == Pattern::Routine) {
            static const char* const kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                                  "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
            const int m = profile->routine_month;
            habit = m >= 1 && m <= 12 ? QStringLiteral("routine — every %1").arg(QLatin1String(kMonths[m - 1]))
                                      : QStringLiteral("routine");
            why = QStringLiteral("Traded this stock in the same month three years running. A schedule; routine "
                                 "trades have carried no information.");
        } else if (profile && profile->pattern == Pattern::Opportunistic) {
            habit = QStringLiteral("opportunistic");
            why = QStringLiteral("Traded this stock three years running in no fixed month. The kind of trade found "
                                 "to carry information — for buys; opportunistic sells have not.");
        } else if (profile && !profile->reason.isEmpty()) {
            why = QStringLiteral("Not classified: %1.").arg(profile->reason);
        }
        auto* habit_cell =
            cell(habit, profile && profile->pattern == Pattern::Opportunistic ? ui::colors::AMBER()
                                                                              : ui::colors::TEXT_SECONDARY());
        if (!why.isEmpty())
            habit_cell->setToolTip(ui::tooltip_wrap(why));
        roster_->setItem(i, 11, habit_cell);
    }
    roster_->setUpdatesEnabled(true);
    roster_->resizeColumnsToContents();
    roster_->setColumnWidth(0, qMin(qMax(roster_->columnWidth(0), 150), 240));
    roster_->setColumnWidth(1, qMin(roster_->columnWidth(1), 170));
    fill_width(roster_, {0, 1});
}

void InsidersPanel::render_proposed(const QDate& from, const QDate& to) {
    QVector<const ProposedSale*> rows;
    for (const auto& n : snap_.proposed)
        if (n.filed >= from && n.filed <= to)
            rows.push_back(&n);
    proposed_->setUpdatesEnabled(false);
    proposed_->setRowCount(rows.size());
    for (int i = 0; i < rows.size(); ++i) {
        const auto& n = *rows[i];
        auto* filed = cell(date_or_dash(n.filed));
        filed->setData(Qt::UserRole, n.source_url);
        filed->setToolTip(ui::tooltip_wrap(QStringLiteral("Double-click to read the notice on EDGAR")));
        proposed_->setItem(i, 0, filed);
        proposed_->setItem(i, 1, cell(n.amendment ? n.person + QStringLiteral(" (amended)") : n.person));
        proposed_->setItem(i, 2, cell(n.relationships.join(QStringLiteral(", ")), ui::colors::TEXT_SECONDARY()));
        proposed_->setItem(i, 3, num_cell(compact_or_dash(n.shares)));
        // Amber, not red: red is a sale that happened.
        proposed_->setItem(i, 4, num_cell(n.value ? money(*n.value) : fmt::placeholder(), ui::colors::AMBER()));
        proposed_->setItem(i, 5, cell(date_or_dash(n.approx_sale), ui::colors::TEXT_SECONDARY()));
        auto* from_cell = cell(n.acquired_as.join(QStringLiteral(", ")), ui::colors::TEXT_SECONDARY());
        from_cell->setToolTip(ui::tooltip_wrap(n.acquired_as.join(QStringLiteral("\n"))));
        proposed_->setItem(i, 6, from_cell);
        proposed_->setItem(i, 7,
                           cell(n.plan_adopted.isValid() ? QStringLiteral("adopted ") + date_or_dash(n.plan_adopted)
                                                         : fmt::placeholder(),
                                ui::colors::TEXT_SECONDARY()));
        proposed_->setItem(i, 8,
                           num_cell(n.sold_past_3m_value ? money(*n.sold_past_3m_value) : fmt::placeholder(),
                                    ui::colors::TEXT_SECONDARY()));
    }
    proposed_->setUpdatesEnabled(true);
    proposed_->resizeColumnsToContents();
    proposed_->setColumnWidth(1, qMin(qMax(proposed_->columnWidth(1), 150), 240));
    proposed_->setColumnWidth(6, qMin(proposed_->columnWidth(6), 260));
    fill_width(proposed_, {1, 6});
}

} // namespace finterm::screens
