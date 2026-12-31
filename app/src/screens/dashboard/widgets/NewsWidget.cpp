#include "screens/dashboard/widgets/NewsWidget.h"

#include "core/logging/Logger.h"
#include "services/markets/MarketDataService.h"
#include "ui/VisibleRefresh.h"
#include "ui/components/ExternalLink.h"
#include "ui/theme/Theme.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLocale>
#include <QSet>

namespace finterm::screens::widgets {

namespace {
constexpr int kRefreshTimeoutMs = 25'000; // PythonWorker network timeout is similar; we want slightly larger
} // namespace

NewsWidget::NewsWidget(QWidget* parent) : BaseWidget("MARKET NEWS", parent, ui::colors::CYAN) {
    // Status line above the scrollable feed — small, single-line, always
    // present so the user has visible proof the refresh actually completed
    // (matters when yfinance returns the same headlines after a long idle).
    status_label_ = new QLabel(QStringLiteral("Loading…"));
    // sized from the font: a fixed 14 px was shorter than the text and the
    // line overlapped the first headline
    status_label_->setFixedHeight(status_label_->fontMetrics().height() + 4);
    content_layout()->addWidget(status_label_);

    scroll_area_ = new QScrollArea;
    scroll_area_->setWidgetResizable(true);

    auto* container = new QWidget(this);
    news_layout_ = new QVBoxLayout(container);
    news_layout_->setContentsMargins(4, 4, 4, 4);
    news_layout_->setSpacing(0);
    news_layout_->addStretch();

    scroll_area_->setWidget(container);
    content_layout()->addWidget(scroll_area_);

    watchdog_ = new QTimer(this);
    watchdog_->setSingleShot(true);
    connect(watchdog_, &QTimer::timeout, this, [this]() {
        // Daemon never returned — treat as failure so the spinner doesn't
        // hang. The original request's callback may still fire later; the
        // token check (below) silently discards it.
        ++refresh_token_;
        set_loading(false);
        finalize_refresh(QStringLiteral("timeout"));
        if (news_layout_->count() <= 1) // nothing on screen: say it on the page, not a hidden line
            set_load_error(QStringLiteral("market news"), QStringLiteral("data service: timeout — no answer"),
                           QStringLiteral("finterm's data service"));
        LOG_WARN("NewsWidget", "fetch_news watchdog fired — daemon did not respond");
    });

    connect(this, &BaseWidget::refresh_requested, this, &NewsWidget::refresh_data);
    ui::refresh_while_visible(this, 5 * 60, [this] { refresh_data(); }); // was: constructor only

    apply_styles();
    set_loading(true);
    refresh_data();
}

void NewsWidget::apply_styles() {
    scroll_area_->setStyleSheet(QString("QScrollArea { border: none; background: transparent; }"
                                        "QScrollBar:vertical { width: 6px; background: transparent; }"
                                        "QScrollBar::handle:vertical { background: %1; border-radius: 3px; }"
                                        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }")
                                    .arg(ui::colors::BORDER_MED()));
    if (status_label_)
        status_label_->setStyleSheet(
            QString("color:%1;background:transparent;padding:0 6px;").arg(ui::colors::TEXT_SECONDARY()));
}

void NewsWidget::on_theme_changed() {
    apply_styles();
    if (!last_articles_.isEmpty())
        populate(last_articles_);
}

void NewsWidget::refresh_data() {
    ui::mark_refreshed(this);
    set_loading(true);
    status_label_->setText(QStringLiteral("Refreshing…"));
    clear_error(); // a retry is not an error: show the status line ("Refreshing…") again

    // Token guards against the watchdog firing and a late real callback
    // racing — the late callback will see a mismatched token and bail.
    const qint64 token = ++refresh_token_;
    watchdog_->start(kRefreshTimeoutMs);

    services::MarketDataService::instance().fetch_news(
        "SPY", 10, [this, token](bool ok, QJsonArray articles, QString why) {
            if (token != refresh_token_)
                return; // superseded by watchdog or a newer click
            watchdog_->stop();
            set_loading(false);
            if (ok)
                clear_error(); // any answer retires the previous failure's message

            if (!ok) {
                // say what happened — a refused request is not "no news"
                const bool have_prior = news_layout_->count() > 1; // rows actually drawn (the stretch is 1)
                if (have_prior)
                    populate(last_articles_); // re-judge "HH:mm" vs date — the day may have turned
                finalize_refresh(why + (have_prior ? QStringLiteral(" · showing the previous headlines") : QString()));
                if (!have_prior)
                    set_load_error(QStringLiteral("market news"), why, QStringLiteral("the news feeds"));
                LOG_WARN("NewsWidget", "fetch_news failed: " + why);
                return;
            }
            if (articles.isEmpty()) {
                // A successful answer with no articles (Yahoo had none for SPY just
                // now). Keep prior articles, just acknowledge the click.
                if (!last_articles_.isEmpty())
                    populate(last_articles_); // re-judge "HH:mm" vs date — the day may have turned
                finalize_refresh(news_layout_->count() > 1 ? QStringLiteral("no articles returned · prior kept")
                                                           : QStringLiteral("no articles returned"));
                LOG_INFO("NewsWidget", "fetch_news returned empty array — keeping prior articles");
                return;
            }

            // Diff against the prior populate batch so the user can tell "click
            // did a network round-trip but Yahoo had no new items" (the common
            // case for SPY between refreshes minutes apart — Yahoo's news feed
            // updates roughly every 10–30 min, not on every click) from "actually
            // fresh headlines arrived". Compute before populate() since populate
            // overwrites last_articles_.
            QSet<QString> prior_titles;
            for (const auto& v : last_articles_) {
                const auto t = v.toObject().value("title").toString();
                if (!t.isEmpty())
                    prior_titles.insert(t);
            }
            int new_count = 0;
            for (const auto& v : articles) {
                const auto t = v.toObject().value("title").toString();
                if (!t.isEmpty() && !prior_titles.contains(t))
                    ++new_count;
            }

            populate(articles);

            QString outcome;
            if (prior_titles.isEmpty()) {
                // First populate of the session — reporting "10 new" would be
                // noise (everything is new on a blank widget). Plain count.
                outcome = QString::number(articles.size()) + " items";
            } else if (new_count == 0) {
                outcome = QString("%1 items · no changes").arg(articles.size());
            } else {
                outcome = QString("%1 items · %2 new").arg(articles.size()).arg(new_count);
            }
            finalize_refresh(outcome);
        });
}

void NewsWidget::finalize_refresh(const QString& outcome) {
    const QString time = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss"));
    status_label_->setText(QStringLiteral("Last updated %1 · %2").arg(time, outcome));
}

void NewsWidget::populate(const QJsonArray& articles) {
    last_articles_ = articles;

    // Clear old items (keep the stretch)
    while (news_layout_->count() > 1) {
        auto* item = news_layout_->takeAt(0);
        if (item->widget())
            item->widget()->deleteLater();
        delete item;
    }

    for (const auto& val : articles) {
        auto obj = val.toObject();
        QString title = obj["title"].toString();
        QString publisher = obj["publisher"].toString();
        QString pub_date = obj["published_date"].toString();

        if (title.isEmpty())
            continue;

        // published_date is an EVENT instant in UTC ("…Z" or "+00:00"), so it is
        // parsed and shown in local time — slicing "HH:MM" out of the string
        // showed UTC as if it were local. Not today → the date instead.
        QString time_str;
        const QDateTime when = QDateTime::fromString(pub_date, Qt::ISODate);
        if (when.isValid()) {
            const QDateTime local = when.toLocalTime();
            time_str = local.date() == QDate::currentDate() ? local.toString(QStringLiteral("HH:mm"))
                                                            : QLocale::c().toString(local, QStringLiteral("MMM d"));
        }

        auto* row = new QWidget(this);
        // Named, so the hairline is the row's alone and not drawn again round every label in it.
        row->setObjectName("newsRow");
        row->setAttribute(Qt::WA_StyledBackground, true);
        row->setStyleSheet(QString("#newsRow { border-bottom:1px solid %1; } #newsRow:hover { background:%2; }")
                               .arg(ui::colors::BORDER_DIM(), ui::colors::BG_HOVER()));
        auto* rl = new QHBoxLayout(row);
        rl->setContentsMargins(4, 4, 4, 4);
        rl->setSpacing(8);

        // Explicit font-size on every row label — without it the labels inherit
        // from the qApp font, which renders visibly smaller than DataTable rows
        // in adjacent widgets (Indices, Commodities). Pinning to font_px(0) keeps
        // News in the same visual tier as the data tables on the dashboard.
        const QString fs = QString("font-size:%1px;").arg(ui::fonts::font_px(0));
        if (!time_str.isEmpty()) {
            auto* time_lbl = new QLabel(time_str);
            time_lbl->setStyleSheet(QString("color: %1; background: transparent; %2").arg(ui::colors::CYAN(), fs));
            // Sized from the font the stylesheet just set (a fixed 36px clipped
            // "15:35" to "15:3"); the widest form is "MMM dd", so rows line up.
            time_lbl->ensurePolished();
            time_lbl->setFixedWidth(time_lbl->fontMetrics().horizontalAdvance(QStringLiteral("Mmm 00")) + 2);
            rl->addWidget(time_lbl);
        }

        // Clickable headline. The URL comes from the feed, so an article
        // without one renders as plain text rather than a dead link — an
        // affordance that does nothing is worse than no affordance.
        //
        // Rich text means the title must be escaped: headlines routinely
        // contain & and quotes, and one containing a < would otherwise be
        // parsed as markup and swallow the rest of the line.
        const QString url = obj["url"].toString().trimmed();
        auto* headline = new QLabel;
        headline->setWordWrap(true);
        headline->setTextInteractionFlags(Qt::TextBrowserInteraction);
        if (url.isEmpty()) {
            headline->setText(title);
        } else {
            // text-decoration:none on the anchor itself — a QLabel link is
            // underlined by default, and a feed of underlined headlines reads
            // as a wall of links rather than as news. The pointing-hand cursor
            // and the hover tooltip carry the affordance instead.
            headline->setText(QStringLiteral("<a href=\"%1\" style=\"text-decoration:none;color:%2;\">%3</a>")
                                  .arg(url.toHtmlEscaped(), ui::colors::TEXT_PRIMARY(), title.toHtmlEscaped()));
            headline->setToolTip(url);
            headline->setCursor(Qt::PointingHandCursor);
            // openExternalLinks would bypass the scheme check — route it
            // through open_external_link instead. Matches NewsDetailPanel.
            connect(headline, &QLabel::linkActivated, this, [](const QString& href) { ui::open_external_link(href); });
        }
        // Anchors otherwise render in the palette's link colour, which is not
        // a terminal colour and reads as a blue misprint against the feed.
        {
            QPalette pal = headline->palette();
            pal.setColor(QPalette::Link, QColor(ui::colors::TEXT_PRIMARY()));
            pal.setColor(QPalette::LinkVisited, QColor(ui::colors::TEXT_SECONDARY()));
            headline->setPalette(pal);
        }
        headline->setStyleSheet(QString("color: %1; background: transparent; %2").arg(ui::colors::TEXT_PRIMARY(), fs));
        rl->addWidget(headline, 1);

        if (!publisher.isEmpty()) {
            auto* src = new QLabel(publisher);
            src->setStyleSheet(QString("color: %1; background: transparent; %2").arg(ui::colors::TEXT_SECONDARY(), fs));
            rl->addWidget(src);
        }

        // Insert before the stretch
        news_layout_->insertWidget(news_layout_->count() - 1, row);
    }
}

} // namespace finterm::screens::widgets
