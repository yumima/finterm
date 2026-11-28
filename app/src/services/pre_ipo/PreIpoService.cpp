// src/services/pre_ipo/PreIpoService.cpp
#include "services/pre_ipo/PreIpoService.h"

#include "core/config/AppPaths.h"
#include "core/logging/Logger.h"
#include "python/PythonRunner.h"
#include "screens/pre_ipo/PrivateMarketMath.h"
#include "services/pre_ipo/ClarityService.h"

#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QTimeZone>
#include <QTimer>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <limits>

namespace finterm::services {

namespace {
// The user's own valuation edits for the Pre-IPO screen: personal data, so
// it lives in the profile's user/files, not in a cache or a QStandardPaths
// folder outside the app's data root.
QString valuation_overrides_path() {
    return AppPaths::files() + "/pre_ipo/valuation_overrides.json";
}
} // namespace

using namespace finterm::pre_ipo;

namespace {

QString sector_for_industry(const QString& industry_group) {
    if (industry_group.isEmpty())
        return {};
    const QString g = industry_group.toLower();
    if (g.contains("technology") || g.contains("computer") || g.contains("software"))
        return "Technology";
    if (g.contains("biotech") || g.contains("pharma") || g.contains("health") || g.contains("life sciences"))
        return "Healthcare";
    if (g.contains("financial") || g.contains("bank") || g.contains("insurance"))
        return "Financials";
    if (g.contains("energy") || g.contains("oil") || g.contains("renewable"))
        return "Energy";
    if (g.contains("real estate"))
        return "Real Estate";
    if (g.contains("retail") || g.contains("consumer"))
        return "Consumer";
    if (g.contains("manufacturing") || g.contains("industrial") || g.contains("aerospace") || g.contains("defense"))
        return "Industrials";
    return industry_group;
}

QStringList tags_for_company(const PrivateCompany& c) {
    QStringList out;
    const QString s = (c.sector + " " + c.sub_sector + " " + c.description).toLower();
    auto maybe = [&](const QString& tag, const QStringList& kws) {
        for (const auto& k : kws)
            if (s.contains(k)) {
                out << tag;
                return;
            }
    };
    maybe("ai", {"ai", "artificial intelligence", "machine learning", "llm"});
    maybe("fintech", {"fintech", "payments", "financial", "banking"});
    maybe("biotech", {"biotech", "pharma", "therapeutics", "drug"});
    maybe("defense", {"defense", "aerospace", "military"});
    maybe("crypto", {"crypto", "blockchain", "web3"});
    maybe("saas", {"saas", "cloud", "software"});
    out.removeDuplicates();
    return out;
}

// Lowercase, punctuation→single space, trimmed. For fuzzy name matching.
QString norm_name(const QString& s) {
    QString out = s.toLower();
    static const QRegularExpression non_alnum("[^a-z0-9]+");
    out.replace(non_alnum, " ");
    return out.simplified();
}

// Slugify mirroring the Python _slug (lowercase, non-alnum→'-', trim '-').
// One implementation: company ids and marketplace slugs are matched against
// each other, so the two must never drift.
QString slugify(const QString& s) {
    return pm::slugify(s);
}

// Fold a duplicate company entry (`other`) into `primary`, keeping primary's
// non-empty fields and pulling in other's only where primary is empty. Used to
// reconcile a canonical-slug stub (e.g. "spacex" from the SPV/N-PORT layer)
// with the Form-D legal-name entry that describes the same company.
//
// Intentionally NOT merged because they're rebuilt downstream every emit and
// would be stale here: `analytics` (recompute_analytics), `spv_activity`
// (attach_spv_activity), `seed_*`/`last_valuation_usd` (seed_apply_valuation),
// `revenue_est_usd`/`s1_filed_date`/`ipo_expected_window` (recompute_analytics).
// A NEW value-bearing PrivateCompany field that is NOT in one of those rebuild
// passes must be added below, or it will be lost when `other` is removed.
void merge_company_into(PrivateCompany& primary, const PrivateCompany& other) {
    if (primary.cik.isEmpty())
        primary.cik = other.cik;
    // The EDGAR-read fields travel with the rounds they describe. Without
    // this, a merged duplicate keeps the loser's rounds (below) while the
    // coverage flags stay at their defaults, and the funding header prints a
    // partial read as though it were the company's whole history.
    if (primary.revenue_range.isEmpty()) {
        primary.revenue_range = other.revenue_range;
        primary.revenue_range_as_of = other.revenue_range_as_of;
    }
    if (primary.form_d_filings_total == 0) {
        primary.form_d_filings_total = other.form_d_filings_total;
        primary.form_d_rounds_complete = other.form_d_rounds_complete;
    }
    if (primary.name.isEmpty())
        primary.name = other.name;
    if (primary.sector.isEmpty())
        primary.sector = other.sector;
    if (primary.sub_sector.isEmpty())
        primary.sub_sector = other.sub_sector;
    if (primary.hq_city.isEmpty())
        primary.hq_city = other.hq_city;
    if (primary.hq_state.isEmpty())
        primary.hq_state = other.hq_state;
    if (primary.hq_country.isEmpty())
        primary.hq_country = other.hq_country;
    if (!primary.founded.isValid())
        primary.founded = other.founded;
    if (primary.employee_count_est == 0)
        primary.employee_count_est = other.employee_count_est;
    if (primary.key_investors.isEmpty())
        primary.key_investors = other.key_investors;
    if (primary.cumulative_raised_m < other.cumulative_raised_m)
        primary.cumulative_raised_m = other.cumulative_raised_m;
    if (primary.rounds.isEmpty())
        primary.rounds = other.rounds;
    if (primary.fund_marks.isEmpty())
        primary.fund_marks = other.fund_marks;
    if (primary.secondary.isEmpty())
        primary.secondary = other.secondary;
    if (!primary.s1.first_filed.isValid() && other.s1.first_filed.isValid())
        primary.s1 = other.s1;
    if (primary.fin.revenue_m == 0 && other.fin.revenue_m != 0)
        primary.fin = other.fin;
    if (!primary.last_round_date.isValid() && other.last_round_date.isValid()) {
        primary.last_round_date = other.last_round_date;
        primary.last_round_name = other.last_round_name;
    }
    primary.watched = primary.watched || other.watched;
    // Merge by pipeline PROGRESS, not by enum ordinal. Withdrawn was appended
    // to the enum and therefore has the largest integer value, so an ordinal
    // comparison would let a stale withdrawn registration override a Listed or
    // Acquired status. Rank explicitly so adding an enumerator can never again
    // change merge behaviour as a side effect.
    const auto progress = [](IpoStatus s) {
        switch (s) {
            case IpoStatus::Acquired:
                return 6;
            case IpoStatus::Listed:
                return 5;
            case IpoStatus::Priced:
                return 4;
            case IpoStatus::Withdrawn:
                return 3; // terminal, but behind any outcome
            case IpoStatus::Filed:
                return 2;
            case IpoStatus::Rumored:
                return 1;
            case IpoStatus::Unknown:
                break;
        }
        return 0;
    };
    if (progress(other.ipo_status) > progress(primary.ipo_status))
        primary.ipo_status = other.ipo_status;
    for (const auto& t : other.tags)
        if (!primary.tags.contains(t))
            primary.tags << t;
    for (const auto& a : other.aliases)
        if (!primary.aliases.contains(a))
            primary.aliases << a;
    if (!other.id.isEmpty() && other.id != primary.id && !primary.aliases.contains(other.id))
        primary.aliases << other.id;
}

} // namespace

// ── Singleton ────────────────────────────────────────────────────────────────

PreIpoService& PreIpoService::instance() {
    static PreIpoService inst;
    return inst;
}

PreIpoService::PreIpoService(QObject* parent) : QObject(parent) {
    // Pre-warm cadence: once the service is alive (= user has opened the
    // Pre-IPO screen at least once this app session), fire a background
    // refresh every day at 05:00 America/New_York. That's after EDGAR's
    // 22:00 ET filing window has closed and before the user typically
    // opens the terminal, so cached data is ready by morning. If the app
    // is asleep at 05:00 ET, the min-check gate in load_data() picks up the
    // slack on the next click.
    load_cursors();
    load_valuation_seed();
    schedule_next_daily_refresh();
    // Marketplace prices land on their own clock (page reads, a second
    // apart); each landing re-joins them onto the companies.
    connect(&ClarityService::instance(), &ClarityService::updated, this, [this]() { emit_summary(); });
}

// ── Public API ────────────────────────────────────────────────────────────────

namespace {
QHash<QString, QPair<QString, QDate>> parse_listings(const QJsonObject& o) {
    QHash<QString, QPair<QString, QDate>> out;
    const QJsonObject listed = o.value(QStringLiteral("listed")).toObject();
    for (auto it = listed.begin(); it != listed.end(); ++it) {
        const QJsonObject row = it.value().toObject();
        const QString ticker = row.value(QStringLiteral("ticker")).toString();
        if (!ticker.isEmpty())
            out.insert(it.key(),
                       {ticker, QDate::fromString(row.value(QStringLiteral("listed_on")).toString(), Qt::ISODate)});
    }
    return out;
}
} // namespace

void PreIpoService::load_data() {
    // The marketplace side loads independently of EDGAR (its own cache and
    // clock); it is cheap when fresh, so it is asked on every open.
    ClarityService::instance().load();
    if (loading_)
        return;
    //   1. Hydrate from disk cache (if any) and emit immediately so views
    //      populate with no network wait.
    //   2. Anti-thrash gate: if we ran a check very recently (< kMinCheckSecs),
    //      don't even probe — pre-IPO data can't meaningfully change in hours,
    //      and this stops every window-focus from hitting EDGAR.
    //   3. Otherwise refresh in the background. Refresh is now CHEAP when
    //      nothing changed: each source runs a data-based cursor probe and
    //      short-circuits unless EDGAR shows new filings (see refresh_internal).
    const bool had_cache = load_from_cache();
    if (had_cache) {
        loaded_ = true;
        emit_summary();
    }

    // kMinCheckSecs is a short anti-thrash window, NOT a data-staleness TTL:
    // it caps how often we bother to *probe*, while the actual fetch decision
    // is data-based. last_checked updates on every probe (even when nothing
    // changed), so stable data doesn't force a re-probe on every open.
    constexpr qint64 kMinCheckSecs = 6 * 60 * 60;
    const QDateTime last_checked =
        QDateTime::fromString(cursors_.value(QStringLiteral("last_checked")).toString(), Qt::ISODate);
    if (had_cache && last_checked.isValid() && last_checked.secsTo(QDateTime::currentDateTime()) < kMinCheckSecs) {
        LOG_INFO("PreIpo", QString("Checked %1 min ago — skipping probe (data-based gate).")
                               .arg(last_checked.secsTo(QDateTime::currentDateTime()) / 60));
        return;
    }

    if (had_cache) {
        emit progress(QStringLiteral("Checking SEC for new filings…"));
    }
    refresh_internal(/*force*/ false);
}

void PreIpoService::refresh() {
    // An explicit refresh forgets what we learned about XBRL availability, so
    // a company that files its first S-1 mid-session becomes re-askable. NOT
    // cleared on the daily timer — only when the user asks for fresh data.
    fin_requested_.clear();
    fin_absent_.clear();
    fin_answered_.clear();
    refresh_internal(/*force*/ true);
}

void PreIpoService::refresh_internal(bool force) {
    if (!python::PythonRunner::instance().is_available()) {
        LOG_WARN("PreIpo", "Python not available — cannot load private market data");
        emit error_occurred(QStringLiteral("Python runtime unavailable."));
        return;
    }
    if (loading_)
        return;
    loading_ = true;
    force_refresh_ = force;
    if (force) {
        // The user asked for fresh data. The cached dossiers stay — they are
        // EDGAR's own answer and still true — but the "already asked" marks go,
        // so opening a company reads its filer again.
        dossier_loaded_.clear();
        dossier_no_filer_.clear();
        dossier_failed_at_.clear();
        // The explanations go with them. A company that once resolved to
        // "nothing distinctive to search by" and has since been given its
        // legal name would keep showing that line over the answer it just
        // got, candidates and all.
        dossier_reason_.clear();
        dossier_candidates_.clear();
    }
    pending_bits_ = FB_All;
    failed_bits_ = 0;

    // Stamp the probe time up front (and persist) so a crash or rapid re-open
    // mid-fetch doesn't immediately re-probe.
    cursors_[QStringLiteral("last_checked")] = QDateTime::currentDateTime().toString(Qt::ISODate);
    save_cursors();
    // Only show the "Loading…" status if we don't already have cached
    // rows on screen. When the cache hydrated, load_data() has already
    // emitted "Loaded from cache · refreshing in background…" — letting
    // that stand keeps the user oriented (data is here, fresher is on
    // the way) instead of flipping back to a generic Loading message
    // for the 30-120s the network refresh takes.
    if (!loaded_) {
        emit progress(QStringLiteral("Loading SEC Form D, IPO pipeline, fund marks…"));
    }

    run_form_d_fetch();
    run_nport_marks_fetch();
    run_s1_pipeline_fetch();

    // Deep SPV scan runs independently of the 3-bit SEC flow: its ~2-min targeted full-text search must never block or
    // fail the core Form D load. Results land in spv_raw_ and are re-joined to
    // companies on every emit_summary().
    run_spv_fetch();
}

QVector<PrivateCompany> PreIpoService::companies() const {
    // Only those still pre-IPO (or within a week of listing): a company that
    // trades belongs to Equity Research, not to a list of private companies.
    QVector<PrivateCompany> out;
    for (const auto& c : companies_)
        if (listing_state(c.listed_ticker, c.listed_on, QDate::currentDate()) != ListingState::Listed)
            out.append(c);
    return out;
}

PrivateCompany PreIpoService::company(const QString& id) const {
    for (const auto& c : companies_)
        if (c.id == id)
            return c;
    return {};
}

QString PreIpoService::add_user_company(const QJsonObject& entry_in) {
    QJsonObject entry = entry_in;

    // Require a name; derive the slug id from it when one isn't supplied.
    const QString name = entry.value(QStringLiteral("name")).toString().trimmed();
    QString id = entry.value(QStringLiteral("id")).toString().trimmed();
    if (id.isEmpty())
        id = slugify(name);
    if (id.isEmpty() || name.isEmpty()) {
        LOG_WARN("PreIpo", "add_user_company: a company name is required");
        return {};
    }
    entry[QStringLiteral("id")] = id;
    entry[QStringLiteral("name")] = name;

    // Override file: the same path load_valuation_seed() reads the user's
    // overrides from (valuation_overrides_path(), in user/files).
    const QString path = valuation_overrides_path();
    QDir().mkpath(QFileInfo(path).absolutePath());

    // Load any existing override entries (tolerant of a missing/invalid file).
    QJsonObject root;
    QJsonArray entries;
    QFile in(path);
    if (in.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(in.readAll());
        in.close();
        if (doc.isObject()) {
            root = doc.object();
            entries = root.value(QStringLiteral("entries")).toArray();
        }
    }

    // Upsert by id (same semantics as the override merge in load_valuation_seed).
    bool replaced = false;
    for (int i = 0; i < entries.size(); ++i) {
        if (entries[i].toObject().value(QStringLiteral("id")).toString() == id) {
            entries[i] = entry;
            replaced = true;
            break;
        }
    }
    if (!replaced)
        entries.append(entry);
    if (!root.contains(QStringLiteral("version")))
        root[QStringLiteral("version")] = 1;
    root[QStringLiteral("entries")] = entries;

    QFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        LOG_WARN("PreIpo", QString("add_user_company: cannot write %1").arg(path));
        return {};
    }
    out.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    out.close();

    // Reload the seed and re-emit so the new company appears without a restart.
    seed_loaded_ = false;
    load_valuation_seed();
    emit_summary();

    LOG_INFO(
        "PreIpo",
        QString("add_user_company: %1 %2").arg(replaced ? QStringLiteral("updated") : QStringLiteral("added"), id));
    return id;
}

QVector<FormDFiling> PreIpoService::recent_form_d() const {
    return form_d_;
}
QVector<S1Filing> PreIpoService::ipo_pipeline() const {
    return pipeline_;
}
QVector<Signal> PreIpoService::signal_list() const {
    return signals_;
}
QVector<FundEntry> PreIpoService::funds() const {
    return funds_;
}

// ── Fetchers ─────────────────────────────────────────────────────────────────

void PreIpoService::run_form_d_fetch() {
    // The Form D *discovery sweep* is the one source with no cheap data marker
    // — market-wide Form D activity advances every day, so a count cursor would
    // never let it skip. It's therefore the lone time-backstopped source: run
    // at most once / 24h (unless forced). This is the legitimate, narrow use of
    // a clock that we agreed remains under the data-based design.
    if (!force_refresh_) {
        const QDateTime ts = QDateTime::fromString(
            cursors_.value(QStringLiteral("form_d")).toObject().value(QStringLiteral("ts")).toString(), Qt::ISODate);
        if (ts.isValid() && ts.secsTo(QDateTime::currentDateTime()) < 24 * 60 * 60) {
            LOG_INFO("PreIpo", "Form D discovery sweep < 24h old — skipping.");
            pending_bits_ &= ~FB_FormD;
            if (pending_bits_ == 0)
                finalize_load();
            return;
        }
    }

    QPointer<PreIpoService> self = this;
    python::PythonRunner::instance().run(
        QStringLiteral("sec_form_d_data.py"),
        // parse_xml_max=30: SEC asks for ≤10 req/s shared User-Agent and
        // PreIpoService runs 3 scripts concurrently, so each XML parse
        // costs ~2 requests × 0.4s gap ≈ 0.8s. At 120 parses that's ~96s
        // of just rate-limit waits — the dominant first-load cost. 30
        // parses ≈ 24s and is enough to filter the most-recent operating-
        // company filings; the long tail of older filings retains its
        // unfiltered display name until the next refresh widens.
        {QStringLiteral("all_data"),
         QStringLiteral("{\"days_back_fd\":365,\"parse_xml_max\":30,\"include_known\":true}")},
        [self](python::PythonResult result) {
            if (!self)
                return;
            bool parsed = false;
            QJsonDocument doc;
            if (result.success && !result.output.trimmed().isEmpty()) {
                const QString js = python::extract_json(result.output);
                doc = QJsonDocument::fromJson(js.toUtf8());
                if (doc.isObject()) {
                    self->parse_form_d_response(doc.object());
                    self->save_cache(QStringLiteral("form_d.json"), doc);
                    QJsonObject fc;
                    fc[QStringLiteral("ts")] = QDateTime::currentDateTime().toString(Qt::ISODate);
                    self->cursors_[QStringLiteral("form_d")] = fc;
                    self->save_cursors();
                    parsed = true;
                }
            }
            if (!parsed) {
                LOG_WARN("PreIpo", "Form D fetch failed: " + result.error.left(200));
                self->failed_bits_ |= FB_FormD;
            }
            self->pending_bits_ &= ~FB_FormD;
            // Emit progressively so the user sees Form D companies as soon
            // as this source returns, instead of waiting for all three.
            self->emit_summary();
            if (self->pending_bits_ == 0)
                self->finalize_load();
        },
        /*stream*/ {}, /*timeout*/ 120'000);
}

void PreIpoService::run_nport_marks_fetch() {
    QPointer<PreIpoService> self = this;
    // First load: cap to 1 quarter back and 6 fund families so we don't
    // blow past the 180s timeout. Subsequent refreshes (with cache hot)
    // can afford to widen — but for now, fast first-paint matters more
    // than mark depth.
    QJsonObject base;
    base[QStringLiteral("quarters_back")] = 1;
    base[QStringLiteral("families_max")] = 6;
    python::PythonRunner::instance().run(
        QStringLiteral("sec_nport_marks.py"),
        {QStringLiteral("marks_all"), cursor_payload(base, QStringLiteral("marks"))},
        [self](python::PythonResult result) {
            if (!self)
                return;
            bool parsed = false;
            if (result.success && !result.output.trimmed().isEmpty()) {
                const QString js = python::extract_json(result.output);
                const QJsonDocument doc = QJsonDocument::fromJson(js.toUtf8());
                if (doc.isObject()) {
                    const QJsonObject o = doc.object();
                    if (o.value(QStringLiteral("unchanged")).toBool()) {
                        LOG_INFO("PreIpo", "N-PORT marks unchanged — no new fund filings.");
                        parsed = true; // success, just nothing new
                    } else {
                        self->parse_marks_response(o);
                        self->save_cache(QStringLiteral("marks.json"), doc);
                        if (o.contains(QStringLiteral("cursor"))) {
                            self->cursors_[QStringLiteral("marks")] = o.value(QStringLiteral("cursor"));
                            self->save_cursors();
                        }
                        self->emit_summary();
                        parsed = true;
                    }
                }
            }
            if (!parsed) {
                LOG_WARN("PreIpo", "N-PORT marks fetch failed: " + result.error.left(200));
                self->failed_bits_ |= FB_Marks;
            }
            self->pending_bits_ &= ~FB_Marks;
            if (self->pending_bits_ == 0)
                self->finalize_load();
        },
        /*stream*/ {}, /*timeout*/ 240'000);
}

void PreIpoService::apply_dossier(pre_ipo::PrivateCompany& c, const QJsonObject& o) {
    const QString cik = o.value(QStringLiteral("cik")).toString();
    if (cik.isEmpty())
        return;
    const auto to_date = [](const QString& s) { return QDate::fromString(s, Qt::ISODate); };

    if (c.cik.isEmpty())
        c.cik = cik;

    QVector<pre_ipo::PrimaryRound> rounds;
    for (const auto& v : o.value(QStringLiteral("rounds")).toArray()) {
        const auto r = v.toObject();
        pre_ipo::PrimaryRound pr;
        pr.accession = r.value(QStringLiteral("accession")).toString();
        pr.form = r.value(QStringLiteral("form")).toString();
        pr.superseded = r.value(QStringLiteral("superseded")).toBool();
        pr.filed_date = to_date(r.value(QStringLiteral("filed_date")).toString());
        pr.first_sale_date = to_date(r.value(QStringLiteral("first_sale_date")).toString());
        pr.amount_sold_m = r.value(QStringLiteral("amount_sold_usd")).toDouble() / 1e6;
        pr.amount_offered_m = r.value(QStringLiteral("amount_offered_usd")).toDouble() / 1e6;
        pr.offering_indefinite = r.value(QStringLiteral("offering_indefinite")).toBool();
        pr.minimum_investment_usd = r.value(QStringLiteral("minimum_investment_usd")).toDouble();
        pr.exemption = r.value(QStringLiteral("exemption")).toString();
        pr.edgar_url = r.value(QStringLiteral("edgar_url")).toString();
        for (const auto& pv : r.value(QStringLiteral("related_persons")).toArray()) {
            const auto po = pv.toObject();
            pre_ipo::RelatedPerson person;
            person.name = po.value(QStringLiteral("name")).toString();
            for (const auto& rv : po.value(QStringLiteral("roles")).toArray())
                person.roles << rv.toString();
            if (!person.name.isEmpty())
                pr.related_persons.push_back(person);
        }
        rounds.push_back(pr);
    }

    QVector<pre_ipo::SpvActivity> spvs;
    for (const auto& v : o.value(QStringLiteral("spv_activity")).toArray()) {
        const auto sv = v.toObject();
        pre_ipo::SpvActivity a;
        a.underlying_id = c.id;
        a.underlying_name = c.name;
        a.spv_name = sv.value(QStringLiteral("spv_name")).toString();
        a.cik = sv.value(QStringLiteral("cik")).toString();
        a.sponsor = sv.value(QStringLiteral("sponsor")).toString();
        a.filed_date = to_date(sv.value(QStringLiteral("filed_date")).toString());
        a.amount_sold_m = sv.value(QStringLiteral("amount_sold_m")).toDouble();
        a.amount_offered_m = sv.value(QStringLiteral("amount_offered_m")).toDouble();
        a.offering_indefinite = sv.value(QStringLiteral("offering_indefinite")).toBool();
        a.num_investors = sv.value(QStringLiteral("num_investors")).toInt();
        a.edgar_url = sv.value(QStringLiteral("edgar_url")).toString();
        if (!a.spv_name.isEmpty())
            spvs.push_back(a);
    }

    if (!rounds.isEmpty()) {
        // The complete filer history replaces whatever the window sweep
        // caught: same source, read per filer instead of per window, so it is
        // a superset rather than a competing answer.
        c.rounds = rounds;
        // Amendment-aware. Adding the filings up counts one offering as many —
        // a raise filed at $114M and amended to $199M and then $281M is
        // $281M, not $595M — so the total comes from the script, which groups
        // the filings by their date of first sale.
        c.cumulative_raised_m = o.value(QStringLiteral("cumulative_raised_usd")).toDouble() / 1e6;
        for (const auto& r : rounds) {
            if (r.filed_date.isValid() && (!c.last_round_date.isValid() || r.filed_date > c.last_round_date))
                c.last_round_date = r.filed_date;
        }
        // The label travels with the date. Left alone it kept whatever the
        // sweep had written — "Form D (Mar 2016)" — and the overview row,
        // which prints name and date side by side, read "Form D (Mar 2016)
        // (Nov 2024)".
        if (c.last_round_date.isValid()) {
            c.last_round_name = QStringLiteral("Form D (%1)").arg(c.last_round_date.toString("MMM yyyy"));
        }
    }
    // Outside the rounds guard: if the filer has thirty filings and every XML
    // fetch failed, the company keeps the sweep's one round, and a "complete"
    // default would print that single filing as its whole history.
    if (o.contains(QStringLiteral("filings_total"))) {
        c.form_d_filings_total = o.value(QStringLiteral("filings_total")).toInt();
        c.form_d_rounds_complete =
            o.value(QStringLiteral("rounds_complete")).toBool(true) && c.form_d_filings_total <= c.rounds.size();
    }
    // Into their own table, not spv_raw_ and not straight onto the company.
    // attach_spv_activity() clears and rebuilds every company's spv_activity
    // from the side tables on each emit, and the deep SPV scan REPLACES
    // spv_raw_ wholesale when it lands — so an append there is erased a couple
    // of minutes later, and a direct write to the company survives only to the
    // next repaint. Both tables are joined, so the deep scan's finds and the
    // dossier's add up instead of taking turns overwriting each other.
    const auto same_filing = [](const pre_ipo::SpvActivity& a, const pre_ipo::SpvActivity& b) {
        return a.cik == b.cik && a.filed_date == b.filed_date && a.underlying_id == b.underlying_id;
    };
    for (const auto& a : spvs) {
        bool known = false;
        for (const auto& e : dossier_spv_) {
            if (same_filing(e, a)) {
                known = true;
                break;
            }
        }
        if (!known)
            dossier_spv_.push_back(a);
    }
    // Visible immediately, without waiting for the next emit_summary().
    for (const auto& a : spvs) {
        bool shown = false;
        for (const auto& e : c.spv_activity) {
            if (same_filing(e, a)) {
                shown = true;
                break;
            }
        }
        if (!shown)
            c.spv_activity.push_back(a);
    }
    // attach_spv_activity sorts newest-first, but it does not run until the
    // next emit. Without this the rows just added sit at the bottom of a
    // date-sorted table, a 2026 feeder below a 2019 one.
    std::sort(c.spv_activity.begin(), c.spv_activity.end(),
              [](const pre_ipo::SpvActivity& x, const pre_ipo::SpvActivity& y) { return x.filed_date > y.filed_date; });
    const QString industry = o.value(QStringLiteral("industry_group")).toString();
    if (c.sector.isEmpty() && !industry.isEmpty())
        c.sector = industry;
    c.revenue_range = o.value(QStringLiteral("revenue_range")).toString();
    c.revenue_range_as_of = QDate::fromString(o.value(QStringLiteral("revenue_range_as_of")).toString(), Qt::ISODate);
    const auto hq = o.value(QStringLiteral("hq")).toObject();
    if (c.hq_city.isEmpty())
        c.hq_city = hq.value(QStringLiteral("city")).toString();
    if (c.hq_state.isEmpty())
        c.hq_state = hq.value(QStringLiteral("state")).toString();
}

void PreIpoService::reapply_dossiers() {
    if (dossier_cache_.isEmpty())
        return;
    for (auto& c : companies_) {
        auto it = dossier_cache_.constFind(c.id);
        // Also by alias. seed_ensure_companies() merges duplicates and demotes
        // the loser's id to an alias, so a dossier read under the old id would
        // otherwise be dropped on the next load and the funding pane would
        // revert to the sweep's single filing — the same reason
        // attach_spv_activity joins on ids AND aliases.
        if (it == dossier_cache_.constEnd()) {
            for (const auto& al : c.aliases) {
                it = dossier_cache_.constFind(al);
                if (it != dossier_cache_.constEnd())
                    break;
            }
        }
        if (it != dossier_cache_.constEnd())
            apply_dossier(c, *it);
    }
}

PreIpoService::DossierState PreIpoService::dossier_state(const QString& company_id) const {
    const auto f = dossier_failed_at_.constFind(company_id);
    if (f != dossier_failed_at_.constEnd() && QDateTime::currentMSecsSinceEpoch() - *f < kDossierRetryMs)
        return DossierState::Failed;
    if (dossier_no_filer_.contains(company_id))
        return DossierState::NoFiler;
    if (dossier_loaded_.contains(company_id))
        return DossierState::Loaded;
    if (dossier_requested_.contains(company_id))
        return DossierState::Fetching;
    return DossierState::NotAsked;
}

void PreIpoService::persist_resolved_cik(const QString& id, const QString& cik) {
    if (id.isEmpty() || cik.isEmpty())
        return;
    const QString path = valuation_overrides_path();
    QFile in(path);
    if (!in.open(QIODevice::ReadOnly))
        return; // no user overrides — nothing of the user's to update
    const QJsonDocument doc = QJsonDocument::fromJson(in.readAll());
    in.close();
    if (!doc.isObject())
        return;
    QJsonObject root = doc.object();
    QJsonArray entries = root.value(QStringLiteral("entries")).toArray();
    bool touched = false;
    for (int i = 0; i < entries.size(); ++i) {
        QJsonObject e = entries[i].toObject();
        if (e.value(QStringLiteral("id")).toString() != id)
            continue;
        if (e.value(QStringLiteral("cik")).toString() == cik)
            return; // already recorded
        e[QStringLiteral("cik")] = cik;
        entries[i] = e;
        touched = true;
        break;
    }
    if (!touched)
        return; // a curated entry, not the user's — leave the shipped seed alone
    root[QStringLiteral("entries")] = entries;
    QFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        LOG_WARN("PreIpo", QString("could not record resolved CIK in %1").arg(path));
        return;
    }
    out.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    out.close();
}

void PreIpoService::fetch_dossier_for(const QString& company_id) {
    if (company_id.isEmpty())
        return;
    if (dossier_requested_.contains(company_id) || dossier_loaded_.contains(company_id) ||
        dossier_no_filer_.contains(company_id))
        return;
    // A recent failure blocks the retry only briefly: long enough that the
    // repaint its own reply triggers cannot reissue the read, short enough
    // that coming back to the company tries again.
    const auto failed_at = dossier_failed_at_.constFind(company_id);
    if (failed_at != dossier_failed_at_.constEnd() &&
        QDateTime::currentMSecsSinceEpoch() - *failed_at < kDossierRetryMs)
        return;

    QString name, cik;
    QStringList aliases;
    bool found = false;
    for (const auto& c : companies_) {
        if (c.id == company_id) {
            name = c.name;
            cik = c.cik;
            // A company often files under a name nobody calls it — SpaceX
            // files as Space Exploration Technologies Corp — and the aliases
            // already on the dossier are that list.
            aliases = c.aliases;
            found = true;
            break;
        }
    }
    if (!found || (name.isEmpty() && cik.isEmpty()))
        return;

    dossier_requested_.insert(company_id);
    QJsonObject payload;
    payload[QStringLiteral("name")] = name;
    payload[QStringLiteral("cik")] = cik;
    payload[QStringLiteral("aliases")] = QJsonArray::fromStringList(aliases);
    payload[QStringLiteral("max_rounds")] = 12;
    payload[QStringLiteral("spv_parse_max")] = 12;

    QPointer<PreIpoService> self = this;
    python::PythonRunner::instance().run(
        QStringLiteral("sec_form_d_data.py"),
        {QStringLiteral("company_dossier"), QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Compact))},
        [self, company_id](python::PythonResult result) {
            if (!self)
                return;
            self->dossier_requested_.remove(company_id);
            // A failed REQUEST is not an answer about the company, so it is
            // never recorded as "no such filer". But it cannot be left as
            // "never asked" either: the pane re-requests whenever it renders
            // without data, and the reply repaints the pane, so a failure that
            // clears the request flag and repaints spends forty EDGAR requests
            // per round trip for as long as the dossier is open. It is marked
            // failed, which stops the loop and is cleared by Refresh.
            const auto fail = [self, company_id](const QString& why) {
                LOG_WARN("PreIpo", "dossier fetch failed for " + company_id + ": " + why);
                self->dossier_failed_at_[company_id] = QDateTime::currentMSecsSinceEpoch();
                emit self->company_updated(company_id);
            };
            if (!result.success || result.output.trimmed().isEmpty()) {
                fail(result.error.left(200));
                return;
            }
            const QJsonDocument doc = QJsonDocument::fromJson(python::extract_json(result.output).toUtf8());
            if (!doc.isObject()) {
                fail(QStringLiteral("no JSON in reply"));
                return;
            }
            const QJsonObject o = doc.object();
            if (o.contains(QStringLiteral("error"))) {
                const QString err = o.value(QStringLiteral("error")).toString();
                // Only EDGAR not answering is transient. "name_too_generic" is
                // a local, permanent answer — the name strips to nothing to
                // search by, EDGAR was never asked — and dressing it as a
                // failure promises a retry that cannot succeed.
                if (err == QLatin1String("search_unavailable") || err == QLatin1String("submissions_unavailable")) {
                    fail(err);
                } else {
                    self->dossier_reason_[company_id] = err;
                    self->dossier_no_filer_.insert(company_id);
                    emit self->company_updated(company_id);
                }
                return;
            }

            const QString cik = o.value(QStringLiteral("cik")).toString();
            if (cik.isEmpty()) {
                // EDGAR answered: nothing files under this name. Remember the
                // filers it DID list, which for a company people build SPVs
                // around is a list of those SPVs.
                QStringList cands;
                for (const auto& v : o.value(QStringLiteral("candidates")).toArray()) {
                    const auto c = v.toObject();
                    const QString nm = c.value(QStringLiteral("name")).toString();
                    if (!nm.isEmpty())
                        cands << nm;
                }
                self->dossier_candidates_[company_id] = cands;
                self->dossier_no_filer_.insert(company_id);
                emit self->company_updated(company_id);
                return;
            }

            self->dossier_cache_[company_id] = o;
            for (auto& c : self->companies_) {
                if (c.id == company_id) {
                    self->apply_dossier(c, o);
                    break;
                }
            }
            self->dossier_loaded_.insert(company_id);
            self->persist_resolved_cik(company_id, cik);
            emit self->company_updated(company_id);
        },
        /*stream*/ {}, /*timeout*/ 300'000);
}

void PreIpoService::fetch_financials_for(const QString& company_id) {
    if (company_id.isEmpty())
        return;
    // Already have them, already asked, or already know there are none.
    if (fin_requested_.contains(company_id) || fin_absent_.contains(company_id) || fin_answered_.contains(company_id))
        return;

    QString cik;
    for (const auto& c : companies_) {
        if (c.id == company_id) {
            if (c.fin.as_of.isValid())
                return; // already loaded
            cik = c.cik;
            break;
        }
    }
    // No CIK means no SEC filer to look up — not a miss worth retrying.
    if (cik.isEmpty()) {
        fin_absent_.insert(company_id);
        return;
    }
    fin_requested_.insert(company_id);

    QPointer<PreIpoService> self = this;
    QJsonObject payload;
    payload[QStringLiteral("cik")] = cik;
    python::PythonRunner::instance().run(
        QStringLiteral("sec_s1_pipeline.py"),
        {QStringLiteral("facts_for"), QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Compact))},
        [self, company_id](python::PythonResult result) {
            if (!self)
                return;
            self->fin_requested_.remove(company_id);
            if (!result.success || result.output.trimmed().isEmpty()) {
                LOG_WARN("PreIpo", "financials fetch failed for " + company_id);
                return; // transient — do NOT mark absent, allow a retry
            }
            const QJsonDocument doc = QJsonDocument::fromJson(python::extract_json(result.output).toUtf8());
            const QJsonObject o = doc.isObject() ? doc.object() : QJsonObject();

            // A failed REQUEST is not an answer. _get() in the script swallows
            // timeouts, 429s and connection resets, so without this a routine
            // SEC rate-limit would be cached as "this company files no
            // financials" for the rest of the session.
            if (!doc.isObject() || o.contains(QStringLiteral("error"))) {
                LOG_WARN("PreIpo", "financials fetch errored for " + company_id + " — will retry");
                return; // deliberately NOT recorded, so a retry can happen
            }

            // We now have a real answer, whatever it says. Record that BEFORE
            // any early return: the FUNDAMENTALS pane re-requests whenever it
            // renders without data, so a state that is neither "loaded" nor
            // "answered" spins one SEC round-trip per repaint.
            self->fin_answered_.insert(company_id);

            // Availability is "any value concept present", not "revenue
            // present". A pre-revenue biotech or a SPAC tags NetIncomeLoss and
            // CashAndCashEquivalents but no Revenues concept — keying on
            // revenue threw those real figures away.
            static const QStringList kValueKeys{QStringLiteral("revenue_m"), QStringLiteral("net_income_m"),
                                                QStringLiteral("cash_m"), QStringLiteral("gross_margin_pct")};
            bool any_value = false;
            for (const auto& k : kValueKeys)
                if (o.contains(k)) {
                    any_value = true;
                    break;
                }
            if (!any_value) {
                self->fin_absent_.insert(company_id);
                LOG_INFO("PreIpo", company_id + " files no XBRL financials");
                emit self->company_updated(company_id);
                return;
            }
            for (auto& c : self->companies_) {
                if (c.id != company_id)
                    continue;
                c.fin.revenue_m = o.value(QStringLiteral("revenue_m")).toDouble();
                c.fin.net_income_m = o.value(QStringLiteral("net_income_m")).toDouble();
                c.fin.cash_m = o.value(QStringLiteral("cash_m")).toDouble();
                c.fin.gross_margin_pct = o.value(QStringLiteral("gross_margin_pct")).toDouble();
                c.fin.revenue_growth_yoy_pct = o.value(QStringLiteral("revenue_growth_yoy_pct")).toDouble();
                // as_of is the availability flag every consumer keys on, so it
                // is set LAST and only when a period end was actually reported.
                c.fin.as_of = QDate::fromString(o.value(QStringLiteral("revenue_end")).toString(), Qt::ISODate);
                break;
            }
            // Order matters. recompute_analytics() zeroes last_valuation_usd
            // for every company and emit_summary() re-overlays the curated
            // valuation seed afterwards — so emitting company_updated between
            // them ran the dossier repaint (a direct connection, i.e.
            // synchronously) against the zeroed state. The Valuation row would
            // blank out while the table row beside it still showed $350B, and
            // stay blank, because the subsequent data_loaded repaints only the
            // table and never the detail rail.
            //
            // So: rebuild everything first, THEN tell the view. The standalone
            // recompute_analytics() call is gone with it — emit_summary()
            // already does that, and doing it twice is what created the window.
            self->emit_summary();
            emit self->company_updated(company_id);
        },
        /*stream*/ {}, /*timeout*/ 30'000);
}

void PreIpoService::run_s1_pipeline_fetch() {
    QPointer<PreIpoService> self = this;
    QJsonObject base;
    base[QStringLiteral("days_back")] = 180;
    python::PythonRunner::instance().run(
        QStringLiteral("sec_s1_pipeline.py"),
        {QStringLiteral("pipeline_all"), cursor_payload(base, QStringLiteral("s1"))},
        [self](python::PythonResult result) {
            if (!self)
                return;
            bool parsed = false;
            if (result.success && !result.output.trimmed().isEmpty()) {
                const QString js = python::extract_json(result.output);
                const QJsonDocument doc = QJsonDocument::fromJson(js.toUtf8());
                // pipeline_all now returns an object: {"unchanged":true} or
                // {"pipeline":[...], "cursor":{...}}.
                if (doc.isObject()) {
                    const QJsonObject o = doc.object();
                    if (o.value(QStringLiteral("unchanged")).toBool()) {
                        LOG_INFO("PreIpo", "IPO pipeline unchanged — no new S-1/F-1 filings.");
                        parsed = true;
                    } else {
                        const QJsonArray arr = o.value(QStringLiteral("pipeline")).toArray();
                        self->parse_pipeline_response(arr);
                        // Cache the bare array so load_from_cache (which expects
                        // an array) keeps working unchanged.
                        self->save_cache(QStringLiteral("pipeline.json"), QJsonDocument(arr));
                        if (o.contains(QStringLiteral("cursor"))) {
                            self->cursors_[QStringLiteral("s1")] = o.value(QStringLiteral("cursor"));
                            self->save_cursors();
                        }
                        self->emit_summary();
                        parsed = true;
                    }
                }
            }
            if (!parsed) {
                LOG_WARN("PreIpo", "S-1 pipeline fetch failed: " + result.error.left(200));
                self->failed_bits_ |= FB_S1;
            }
            self->pending_bits_ &= ~FB_S1;
            if (self->pending_bits_ == 0)
                self->finalize_load();
        },
        /*stream*/ {}, /*timeout*/ 120'000);
}

// ── Deep SPV secondary-interest scan ──────────────────────────────────────────
//
// Targeted EDGAR full-text searches (one per tracked private company) + capped
// XML enrichment, ~2 minutes. Runs as its own fetch, independent of the 3-bit
// finalize_load flow — so a slow or failed SPV scan leaves the core Form D /
// N-PORT / S-1 data untouched. Results are stored raw in spv_raw_ and re-joined
// to companies_ in attach_spv_activity() on every emit, which makes the join
// robust regardless of which fetch lands first.
void PreIpoService::run_spv_fetch() {
    QJsonObject base;
    base[QStringLiteral("spv_days_back")] = 1825;
    base[QStringLiteral("spv_hits_per_target")] = 30;
    base[QStringLiteral("spv_parse_max")] = 40;
    QPointer<PreIpoService> self = this;
    python::PythonRunner::instance().run(
        QStringLiteral("sec_form_d_data.py"), {QStringLiteral("spv_deep"), cursor_payload(base, QStringLiteral("spv"))},
        [self](python::PythonResult result) {
            if (!self)
                return;
            if (result.success && !result.output.trimmed().isEmpty()) {
                const QString js = python::extract_json(result.output);
                const QJsonDocument doc = QJsonDocument::fromJson(js.toUtf8());
                if (doc.isObject()) {
                    const QJsonObject o = doc.object();
                    if (o.value(QStringLiteral("unchanged")).toBool()) {
                        LOG_INFO("PreIpo", "SPV activity unchanged — no new SPV filings.");
                        return;
                    }
                    self->parse_spv_response(o);
                    self->save_cache(QStringLiteral("spv.json"), doc);
                    if (o.contains(QStringLiteral("cursor"))) {
                        self->cursors_[QStringLiteral("spv")] = o.value(QStringLiteral("cursor"));
                        self->save_cursors();
                    }
                    self->emit_summary();
                    return;
                }
            }
            LOG_WARN("PreIpo", "SPV deep scan failed (non-fatal): " + result.error.left(200));
        },
        /*stream*/ {}, /*timeout*/ 240'000);
}

void PreIpoService::parse_spv_response(const QJsonObject& root) {
    QVector<SpvActivity> out;
    for (const auto& v : root.value(QStringLiteral("spv_activity")).toArray()) {
        const auto o = v.toObject();
        SpvActivity s;
        s.underlying_id = o[QStringLiteral("underlying_id")].toString();
        s.underlying_name = o[QStringLiteral("underlying_name")].toString();
        s.sponsor = o[QStringLiteral("sponsor")].toString();
        s.spv_name = o[QStringLiteral("spv_name")].toString();
        s.cik = o[QStringLiteral("cik")].toString();
        s.filed_date = QDate::fromString(o[QStringLiteral("filed_date")].toString(), Qt::ISODate);
        s.amount_sold_m = o[QStringLiteral("amount_sold_m")].toDouble();
        s.amount_offered_m = o[QStringLiteral("amount_offered_m")].toDouble();
        s.offering_indefinite = o[QStringLiteral("offering_indefinite")].toBool();
        s.minimum_investment_usd = o[QStringLiteral("minimum_investment_usd")].toDouble();
        s.num_investors = o[QStringLiteral("num_investors")].toInt();
        s.edgar_url = o[QStringLiteral("edgar_url")].toString();
        if (!s.underlying_id.isEmpty())
            out.append(s);
    }
    // Don't wipe a good prior result on an empty/failed response.
    if (!out.isEmpty())
        spv_raw_ = out;
}

void PreIpoService::attach_spv_activity() {
    for (auto& c : companies_)
        c.spv_activity.clear();
    // Both tables. The deep scan owns spv_raw_ and replaces it wholesale;
    // per-company dossier reads accumulate in dossier_spv_. Joining only the
    // first would drop everything the dossiers found on the next deep scan.
    QVector<SpvActivity> all = spv_raw_;
    for (const auto& d : dossier_spv_) {
        bool known = false;
        for (const auto& e : spv_raw_) {
            if (e.cik == d.cik && e.filed_date == d.filed_date && e.underlying_id == d.underlying_id) {
                known = true;
                break;
            }
        }
        if (!known)
            all.push_back(d);
    }
    if (all.isEmpty())
        return;

    QHash<QString, int> by_any_id;
    for (int i = 0; i < companies_.size(); ++i) {
        by_any_id[companies_[i].id] = i;
        for (const auto& al : companies_[i].aliases)
            by_any_id[al] = i;
    }

    for (const auto& s : all) {
        int idx = -1;
        if (auto it = by_any_id.find(s.underlying_id); it != by_any_id.end())
            idx = *it;
        if (idx < 0) {
            // Target not in the Form D / N-PORT universe yet — stub it so the
            // SPV interest is still visible. Idempotent across emits: the stub
            // persists in companies_, so the next attach finds it here.
            PrivateCompany stub;
            stub.id = s.underlying_id;
            stub.name = s.underlying_name;
            stub.description = QStringLiteral("Tracked via secondary-market SPV filings");
            stub.ipo_status = IpoStatus::Unknown;
            stub.tags = tags_for_company(stub);
            by_any_id[stub.id] = companies_.size();
            companies_.append(stub);
            idx = companies_.size() - 1;
        }
        companies_[idx].spv_activity.append(s);
    }

    for (auto& c : companies_)
        std::sort(c.spv_activity.begin(), c.spv_activity.end(),
                  [](const SpvActivity& a, const SpvActivity& b) { return a.filed_date > b.filed_date; });
}

// ── Parsers ──────────────────────────────────────────────────────────────────

void PreIpoService::parse_form_d_response(const QJsonObject& root) {
    QHash<QString, int> by_id;
    for (int i = 0; i < companies_.size(); ++i)
        by_id[companies_[i].id] = i;

    // form_d_companies → PrivateCompany universe
    for (const auto& v : root.value(QStringLiteral("form_d_companies")).toArray()) {
        const auto o = v.toObject();
        PrivateCompany c;
        c.id = o[QStringLiteral("id")].toString();
        c.cik = o[QStringLiteral("cik")].toString();
        c.name = o[QStringLiteral("name")].toString();
        c.sector = sector_for_industry(o[QStringLiteral("industry_group")].toString());
        c.sub_sector = o[QStringLiteral("industry_group")].toString();
        c.hq_city = o[QStringLiteral("city")].toString();
        c.hq_state = o[QStringLiteral("state")].toString();
        c.hq_country = "USA";
        const QString yoi = o[QStringLiteral("year_of_incorporation")].toString();
        bool ok = false;
        const int yr = yoi.toInt(&ok);
        if (ok && yr > 1900 && yr < 2100)
            c.founded = QDate(yr, 1, 1);
        c.cumulative_raised_m = o[QStringLiteral("cumulative_raised_m")].toDouble();
        c.description = QStringLiteral("Source: SEC EDGAR Form D");
        c.ipo_status = IpoStatus::Unknown;

        for (const auto& rv : o[QStringLiteral("rounds")].toArray()) {
            const auto ro = rv.toObject();
            PrimaryRound r;
            r.accession = ro[QStringLiteral("adsh")].toString();
            r.filed_date = QDate::fromString(ro[QStringLiteral("filed_date")].toString(), Qt::ISODate);
            r.first_sale_date = QDate::fromString(ro[QStringLiteral("first_sale_date")].toString(), Qt::ISODate);
            r.amount_sold_m = ro[QStringLiteral("amount_m")].toDouble();
            r.amount_offered_m = ro[QStringLiteral("offering_m")].toDouble();
            r.offering_indefinite = ro[QStringLiteral("offering_indefinite")].toBool();
            r.exemption = ro[QStringLiteral("exemption")].toString();
            for (const auto& t : ro[QStringLiteral("securities_types")].toArray())
                r.securities_types << t.toString();
            r.minimum_investment_usd = ro[QStringLiteral("minimum_investment_usd")].toDouble();
            for (const auto& pv : ro[QStringLiteral("related_persons")].toArray()) {
                const auto po = pv.toObject();
                RelatedPerson rp;
                rp.name = po[QStringLiteral("name")].toString();
                for (const auto& rl : po[QStringLiteral("roles")].toArray())
                    rp.roles << rl.toString();
                r.related_persons << rp;
            }
            r.edgar_url = ro[QStringLiteral("edgar_url")].toString();
            c.rounds.append(r);
        }
        if (!c.rounds.isEmpty()) {
            // newest first by filed_date
            std::sort(c.rounds.begin(), c.rounds.end(),
                      [](const PrimaryRound& a, const PrimaryRound& b) { return a.filed_date > b.filed_date; });
            c.last_round_date = c.rounds.first().filed_date;
            c.last_round_name = c.rounds.first().round_name_inferred.isEmpty()
                                    ? QStringLiteral("Form D (%1)").arg(c.last_round_date.toString("MMM yyyy"))
                                    : c.rounds.first().round_name_inferred;
        }
        c.tags = tags_for_company(c);

        if (auto it = by_id.find(c.id); it != by_id.end()) {
            // Preserve fund_marks / s1 / watched that may have arrived earlier
            const auto& existing = companies_[*it];
            c.watched = existing.watched;
            c.fund_marks = existing.fund_marks;
            // spv_activity is intentionally NOT preserved here: it's a transient
            // projection of spv_raw_, rebuilt for every company by
            // attach_spv_activity() at the top of each emit_summary().
            c.secondary = existing.secondary;
            c.s1 = existing.s1;
            c.fin = existing.fin;
            companies_[*it] = c;
        } else {
            by_id[c.id] = companies_.size();
            companies_.append(c);
        }
    }

    // recent_form_d → flat ticker feed
    form_d_.clear();
    for (const auto& v : root.value(QStringLiteral("recent_form_d")).toArray()) {
        const auto o = v.toObject();
        FormDFiling f;
        f.company_name = o[QStringLiteral("company_name")].toString();
        f.cik = o[QStringLiteral("cik")].toString();
        f.filed_date = QDate::fromString(o[QStringLiteral("filed_date")].toString(), Qt::ISODate);
        f.amount_raised = o[QStringLiteral("amount_raised")].toDouble();
        f.exemption = o[QStringLiteral("exemption")].toString();
        f.offering_type = o[QStringLiteral("offering_type")].toString();
        f.state = o[QStringLiteral("state")].toString();
        f.edgar_url = o[QStringLiteral("edgar_url")].toString();
        if (!f.company_name.isEmpty())
            form_d_.append(f);
    }

    // Note: the Form D Python script also returns a lightweight `s1_filings`
    // array, but we DON'T populate pipeline_ here. The dedicated S-1 fetcher
    // (sec_s1_pipeline.py) returns richer data (form types, amendment dates,
    // days-since-first-filed) and lands in parse_pipeline_response. If
    // Form D's callback runs after the S-1 callback, we'd clobber the rich
    // pipeline_ with thin rows. Skip it entirely — S-1 is the source of
    // truth for the pipeline.
}

void PreIpoService::parse_marks_response(const QJsonObject& root) {
    // Three lookup indices into companies_, in priority order:
    //   1. CIK (most reliable — only set when both sides have a CIK)
    //   2. canonical id (e.g. "stripe") — set by Form D slug AND alias
    //   3. case-folded name match (last resort)
    QHash<QString, int> by_cik, by_id;
    for (int i = 0; i < companies_.size(); ++i) {
        if (!companies_[i].cik.isEmpty())
            by_cik[companies_[i].cik] = i;
        by_id[companies_[i].id] = i;
    }

    // Clear existing marks only if the new response actually contains marks
    // for at least one company — a degenerate response (network glitch
    // returning {marks:{}, aliases:{...}}) would otherwise silently wipe
    // every company's existing fund-mark data.
    const auto marks_root = root.value(QStringLiteral("marks")).toObject();
    if (!marks_root.isEmpty()) {
        for (auto& c : companies_)
            c.fund_marks.clear();
    }

    // Alias map (cid → {name, cik, aliases}) — lets us reverse-look up a
    // company entry by alias name or canonical CIK.
    const auto aliases_obj = root.value(QStringLiteral("aliases")).toObject();

    // Add aliases to existing Form D entries we recognize. After this pass,
    // future lookups by cid hit the Form D entry instead of creating a stub.
    for (auto it = aliases_obj.begin(); it != aliases_obj.end(); ++it) {
        const QString cid = it.key();
        const auto o = it.value().toObject();
        const QString alias_cik = o[QStringLiteral("cik")].toString();
        const QString canonical = o[QStringLiteral("name")].toString();

        int idx = -1;
        if (!alias_cik.isEmpty()) {
            if (auto fc = by_cik.find(alias_cik); fc != by_cik.end())
                idx = *fc;
        }
        if (idx < 0) {
            if (auto fi = by_id.find(cid); fi != by_id.end())
                idx = *fi;
        }
        if (idx < 0 && !canonical.isEmpty()) {
            const QString cf = canonical.toLower();
            for (int i = 0; i < companies_.size(); ++i)
                if (companies_[i].name.toLower() == cf) {
                    idx = i;
                    break;
                }
        }
        if (idx >= 0) {
            auto& c = companies_[idx];
            // Mirror the canonical id into the company's aliases so future
            // lookups by cid resolve.
            if (!c.aliases.contains(cid))
                c.aliases.append(cid);
            by_id[cid] = idx; // keep the index map consistent
        }
    }

    for (auto it = marks_root.begin(); it != marks_root.end(); ++it) {
        const QString cid = it.key();
        const auto arr = it.value().toArray();
        if (arr.isEmpty())
            continue;

        const auto first_mark = arr.first().toObject();
        const QString mark_cik = first_mark[QStringLiteral("company_cik")].toString();
        const QString canonical = first_mark[QStringLiteral("company_name")].toString();

        // Resolve to an existing company entry by CIK, then alias-cid, then
        // fall back to creating a stub.
        int idx = -1;
        if (!mark_cik.isEmpty()) {
            if (auto fc = by_cik.find(mark_cik); fc != by_cik.end())
                idx = *fc;
        }
        if (idx < 0) {
            if (auto fi = by_id.find(cid); fi != by_id.end())
                idx = *fi;
        }
        if (idx < 0) {
            PrivateCompany c;
            c.id = cid;
            c.cik = mark_cik;
            // Prefer the canonical alias name over slugified cid; fall back
            // to a humanized cid if neither is available.
            c.name = !canonical.isEmpty() ? canonical : cid.left(1).toUpper() + cid.mid(1).replace('-', ' ');
            c.aliases.append(cid);
            c.description = QStringLiteral("Tracked via mutual-fund N-PORT marks");
            c.ipo_status = IpoStatus::Unknown;
            c.tags = tags_for_company(c);
            by_id[cid] = companies_.size();
            if (!c.cik.isEmpty())
                by_cik[c.cik] = companies_.size();
            companies_.append(c);
            idx = companies_.size() - 1;
        }

        QVector<FundMark>& marks = companies_[idx].fund_marks;
        for (const auto& mv : arr) {
            const auto mo = mv.toObject();
            FundMark m;
            m.fund_name = mo[QStringLiteral("fund_name")].toString();
            m.fund_cik = mo[QStringLiteral("fund_cik")].toString();
            m.issuer_raw = mo[QStringLiteral("issuer_raw")].toString();
            m.as_of = QDate::fromString(mo[QStringLiteral("as_of")].toString(), Qt::ISODate);
            m.as_of_estimated = mo[QStringLiteral("as_of_estimated")].toBool();
            m.filed_date = QDate::fromString(mo[QStringLiteral("filed_date")].toString(), Qt::ISODate);
            m.shares_held = mo[QStringLiteral("shares_held")].toDouble();
            m.fair_value_usd = mo[QStringLiteral("fair_value_usd")].toDouble();
            m.mark_pps = mo[QStringLiteral("mark_pps")].toDouble();
            marks.append(m);
        }
        std::sort(marks.begin(), marks.end(), [](const FundMark& a, const FundMark& b) { return a.as_of > b.as_of; });
    }

    funds_.clear();
    for (const auto& v : root.value(QStringLiteral("fund_families")).toArray()) {
        const auto o = v.toObject();
        FundEntry f;
        f.label = o[QStringLiteral("label")].toString();
        f.cik = o[QStringLiteral("cik")].toString();
        funds_.append(f);
    }
}

void PreIpoService::parse_pipeline_response(const QJsonArray& arr) {
    QHash<QString, int> by_cik;
    for (int i = 0; i < companies_.size(); ++i)
        if (!companies_[i].cik.isEmpty())
            by_cik[companies_[i].cik] = i;

    pipeline_.clear();
    for (const auto& v : arr) {
        const auto o = v.toObject();
        S1Filing s;
        s.company_name = o[QStringLiteral("company_name")].toString();
        s.cik = o[QStringLiteral("cik")].toString();
        s.filed_date = QDate::fromString(o[QStringLiteral("first_filed")].toString(), Qt::ISODate);
        s.amendment_count = o[QStringLiteral("amendment_count")].toInt();
        s.is_amendment = s.amendment_count > 0;
        s.edgar_url = o[QStringLiteral("edgar_url")].toString();
        if (!s.company_name.isEmpty())
            pipeline_.append(s);

        int idx = -1;
        if (auto it = by_cik.find(s.cik); it != by_cik.end()) {
            idx = *it;
        } else if (!s.cik.isEmpty()) {
            // S-1 filers usually aren't tracked elsewhere (Form D / N-PORT)
            // so we create a stub in the universe. Without this, an S-1
            // filer has no private dossier to open.
            PrivateCompany stub;
            stub.cik = s.cik;
            stub.name = s.company_name;
            // Slugify the name for the id (the Python form-d script's _slug).
            const QString slug = slugify(s.company_name);
            stub.id = slug.isEmpty() ? s.cik : slug;
            stub.description = QStringLiteral("Tracked via SEC S-1 / F-1 filings");
            stub.ipo_status = IpoStatus::Filed;
            stub.tags = tags_for_company(stub);
            by_cik[stub.cik] = companies_.size();
            companies_.append(stub);
            idx = companies_.size() - 1;
        }

        if (idx >= 0) {
            auto& c = companies_[idx];
            c.s1.first_filed = s.filed_date;
            c.s1.amendment_count = s.amendment_count;
            c.s1.latest_amended = QDate::fromString(o[QStringLiteral("latest_amended")].toString(), Qt::ISODate);
            c.s1.days_since_first_filed = o[QStringLiteral("days_since_first")].toInt();
            c.s1.edgar_url = s.edgar_url;
            c.s1.withdrawn = o[QStringLiteral("withdrawn")].toBool();
            c.s1.withdrawn_date = QDate::fromString(o[QStringLiteral("withdrawn_date")].toString(), Qt::ISODate);
            const bool priced = o[QStringLiteral("priced")].toBool();
            c.s1.priced_date = QDate::fromString(o[QStringLiteral("priced_date")].toString(), Qt::ISODate);
            // Order matters: withdrawn beats priced beats amended. A 424B
            // followed by an RW is a pulled deal, not a priced one.
            c.s1.status_label = c.s1.withdrawn          ? QStringLiteral("Withdrawn")
                                : priced                ? QStringLiteral("Priced")
                                : s.amendment_count > 0 ? QStringLiteral("Amended")
                                                        : QStringLiteral("Filed");
            c.s1.form_types.clear();
            for (const auto& ft : o[QStringLiteral("form_types")].toArray())
                c.s1.form_types << ft.toString();
            c.ipo_status = c.s1.withdrawn ? IpoStatus::Withdrawn : priced ? IpoStatus::Priced : IpoStatus::Filed;
            c.s1_filed_date = s.filed_date;
        }
    }
}

// ── Analytics ────────────────────────────────────────────────────────────────

void PreIpoService::recompute_analytics() {
    signals_.clear();
    const QDateTime now = QDateTime::currentDateTime();

    for (auto& c : companies_) {
        Analytics a{};

        // Consensus mark + dispersion (latest as_of within ~120 days of newest).
        if (!c.fund_marks.isEmpty()) {
            const QDate newest = c.fund_marks.first().as_of;
            QVector<double> latest;
            double sum_w = 0, sum_wx = 0;
            for (const auto& m : c.fund_marks) {
                if (m.mark_pps <= 0)
                    continue;
                if (newest.isValid() && m.as_of.daysTo(newest) > 120)
                    continue;
                const double w = std::max(m.shares_held, 1.0);
                sum_w += w;
                sum_wx += w * m.mark_pps;
                latest.append(m.mark_pps);
            }
            if (sum_w > 0)
                a.consensus_mark_pps = sum_wx / sum_w;
            if (latest.size() >= 2 && a.consensus_mark_pps > 0) {
                double var = 0;
                for (double v : latest) {
                    const double d = v - a.consensus_mark_pps;
                    var += d * d;
                }
                const double sd = std::sqrt(var / latest.size());
                a.mark_dispersion_pct = (sd / a.consensus_mark_pps) * 100.0;
            }
            a.smart_money_index = static_cast<int>(latest.size());
        }

        // Mark drift: "consensus today vs consensus one quarter back". Form D
        // doesn't disclose price-per-share, so we use fund-mark history as
        // proxy. The baseline must be at least 45 days older than the newest
        // mark; otherwise comparing marks 2 weeks apart and labelling the
        // delta "vs prior quarter" is misleading. If there's no 45-day-old
        // mark, drift stays 0 and no signal fires.
        if (a.consensus_mark_pps > 0 && c.fund_marks.size() >= 2) {
            const QDate newest_as_of = c.fund_marks.first().as_of;
            double baseline = 0;
            for (const auto& m : c.fund_marks) {
                if (m.mark_pps <= 0)
                    continue;
                // newest_as_of.daysTo(m.as_of) is negative when m is older;
                // ≤ -45 means m is at least 45 days older than the newest.
                if (newest_as_of.daysTo(m.as_of) <= -45) {
                    baseline = m.mark_pps;
                    break;
                }
            }
            if (baseline > 0 && std::abs(baseline - a.consensus_mark_pps) > 1e-9) {
                a.mark_drift_vs_last_round_pct = (a.consensus_mark_pps - baseline) / baseline * 100.0;
            }
            // No 45-day-stale baseline: leave drift as 0. The picks/signals
            // engine then won't fire a MarkUp signal off a 2-week wobble.
        }

        // Hiive premium vs consensus mark.
        if (!c.secondary.isEmpty() && a.consensus_mark_pps > 0) {
            const double last = c.secondary.first().last_pps;
            if (last > 0)
                a.hiive_premium_pct = (last - a.consensus_mark_pps) / a.consensus_mark_pps * 100.0;
        }

        // IPO readiness (0-100), scored over terms whose inputs exist — and
        // WITHHELD when the only inputs are the filing record itself.
        //
        // Three attempts, so the reasoning is worth stating. The original
        // summed fixed points; because nothing populates Financials (the
        // facts_for action has no C++ caller) its 20-point revenue term could
        // never fire, so the score silently capped at 80 and no company could
        // ever be "IPO-ready". Rescaling over available terms was worse: for a
        // pipeline-only stub the ONLY evaluable terms are "has an S-1" and
        // "has an amendment", both true, so every such company scored exactly
        // 100/100 — the ReadinessJump signal fired for all of them and the
        // Picks ranking filled with data-free stubs tied at the top.
        //
        // A score computed from two terms that are true for every row is not a
        // measurement, it is a constant. So readiness is published only when at
        // least one input BEYOND the filing record is available; otherwise it
        // is marked unavailable and consumers dash it. Same rule the portfolio
        // metrics follow: a metric that cannot be computed honestly is absent.
        //
        // Availability is "was this input loaded", not "is it nonzero" — a
        // company with a disclosed $0 raise is known, and must not outrank a
        // documented peer merely by being undocumented.
        const bool have_financials = c.fin.as_of.isValid();
        const bool have_form_d = !c.rounds.isEmpty();

        int earned = 0, possible = 0;
        const auto term = [&](bool available, bool met, int weight) {
            if (!available)
                return;
            possible += weight;
            if (met)
                earned += weight;
        };
        term(true, c.s1.first_filed.isValid(), 30);
        term(true, c.s1.amendment_count >= 1, 15);
        term(have_financials, c.fin.revenue_m >= 100, 20);
        term(have_form_d, c.founded.isValid() && c.founded.daysTo(QDate::currentDate()) >= 7 * 365, 10);
        term(have_form_d, c.cumulative_raised_m >= 500, 10);

        a.ipo_readiness_available = have_financials || have_form_d;
        a.ipo_readiness_score =
            a.ipo_readiness_available && possible > 0 ? std::min(100, qRound(100.0 * earned / possible)) : 0;
        // A pulled registration is not "ready" however thick the file is.
        if (c.s1.withdrawn) {
            a.ipo_readiness_available = true;
            a.ipo_readiness_score = 0;
        }

        // Days-to-price estimate: median 90 days for tech S-1 historically.
        // A withdrawn registration is not counting down to anything, so it
        // gets no estimate rather than a decaying one that hits 0 and reads
        // as "due any day now".
        if (c.s1.first_filed.isValid() && !c.s1.withdrawn)
            a.days_to_price_est = std::max(0, 90 - c.s1.days_since_first_filed);
        else
            a.days_to_price_est = 0;

        // Composite picks score: weighted blend (rough, sign-adjusted).
        double cp = 0;
        // Only a published readiness contributes. Crediting an
        // unavailable one would rank stubs above documented companies.
        if (a.ipo_readiness_available)
            cp += 0.4 * a.ipo_readiness_score; // up to 40
        cp += 0.15 * std::min(50.0, std::abs(a.mark_drift_vs_last_round_pct));
        cp += 0.10 * std::min(50.0, a.consensus_mark_pps > 0 ? 50.0 : 0.0);
        cp += 0.10 * std::min(40, a.smart_money_index * 8);
        cp -= 0.10 * std::min(50.0, a.mark_dispersion_pct);
        a.composite_picks_score = cp;

        // Sync back-compat fields the legacy detail panel still reads.
        // Form D doesn't disclose price-per-share or shares outstanding, so we
        // can't derive a company valuation from primary rounds alone. The
        // dossier panel shows cumulative-raised (KPI band) and the consensus
        // mark ($/share) instead.
        c.last_valuation_usd = 0;
        c.revenue_est_usd = c.fin.revenue_m;
        c.s1_filed_date = c.s1.first_filed;
        if (c.s1.first_filed.isValid())
            c.ipo_expected_window = QString("S-1 filed %1").arg(c.s1.first_filed.toString("MMM yyyy"));

        c.analytics = a;

        // Generate signals. Timestamp each from the underlying event (latest
        // mark as_of, latest amendment date, latest S-1 filing) so the
        // chronological sort downstream is meaningful — every signal would
        // otherwise share the same `now` and the sort would be a no-op.
        if (a.consensus_mark_pps > 0 && a.mark_drift_vs_last_round_pct > 10) {
            Signal s;
            s.company_id = c.id;
            s.company_name = c.name;
            s.kind = SignalKind::MarkUp;
            s.description =
                QString("Consensus mark +%1% vs prior quarter").arg(a.mark_drift_vs_last_round_pct, 0, 'f', 1);
            s.at = c.fund_marks.isEmpty() ? now : QDateTime(c.fund_marks.first().as_of, QTime(16, 0));
            signals_.append(s);
        }
        // A withdrawn registration must never emit the burst signal. The
        // amendment count is at its HIGHEST as a deal dies — the S-1/A that
        // precedes an RW increments it — so without this guard withdrawal
        // and imminent pricing produce the same bullish bullet.
        if (c.s1.withdrawn) {
            Signal s;
            s.company_id = c.id;
            s.company_name = c.name;
            s.kind = SignalKind::Withdrawn;
            s.description = c.s1.withdrawn_date.isValid()
                                ? QString("Registration withdrawn %1 — deal pulled")
                                      .arg(c.s1.withdrawn_date.toString(QStringLiteral("d MMM yyyy")))
                                : QStringLiteral("Registration withdrawn — deal pulled");
            s.at = c.s1.withdrawn_date.isValid() ? QDateTime(c.s1.withdrawn_date, QTime(16, 0)) : now;
            signals_.append(s);
        } else if (c.s1.amendment_count >= 3) {
            Signal s;
            s.company_id = c.id;
            s.company_name = c.name;
            s.kind = SignalKind::AmendmentBurst;
            s.description = QString("%1 S-1 amendments — pricing imminent").arg(c.s1.amendment_count);
            s.at = c.s1.latest_amended.isValid() ? QDateTime(c.s1.latest_amended, QTime(16, 0)) : now;
            signals_.append(s);
        }
        if (a.ipo_readiness_available && a.ipo_readiness_score >= 70) {
            Signal s;
            s.company_id = c.id;
            s.company_name = c.name;
            s.kind = SignalKind::ReadinessJump;
            s.description = QString("IPO readiness %1/100").arg(a.ipo_readiness_score);
            s.at = c.s1.first_filed.isValid() ? QDateTime(c.s1.first_filed, QTime(16, 0)) : now;
            signals_.append(s);
        }
    }

    // Sort universe by composite picks score desc so left-rail prioritizes interesting names.
    std::sort(companies_.begin(), companies_.end(), [](const PrivateCompany& a, const PrivateCompany& b) {
        if (a.analytics.composite_picks_score != b.analytics.composite_picks_score)
            return a.analytics.composite_picks_score > b.analytics.composite_picks_score;
        return a.cumulative_raised_m > b.cumulative_raised_m;
    });

    std::sort(signals_.begin(), signals_.end(), [](const Signal& a, const Signal& b) { return a.at > b.at; });
}

// ── Emit ─────────────────────────────────────────────────────────────────────

// ── Curated valuation seed ─────────────────────────────────────────────────────

void PreIpoService::load_valuation_seed() {
    if (seed_loaded_)
        return;
    seed_loaded_ = true; // attempt once per session regardless of outcome

    // Parse one seed file's `entries` array into ValuationSeed objects.
    auto parse_file = [](const QString& path, const char* label) -> QVector<ValuationSeed> {
        QVector<ValuationSeed> out;
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly))
            return out;
        QJsonParseError err{};
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
        f.close();
        if (err.error != QJsonParseError::NoError || !doc.isObject()) {
            LOG_WARN("PreIpo", QString("valuation seed %1 parse failed: %2").arg(label, err.errorString()));
            return out;
        }
        for (const auto& v : doc.object().value(QStringLiteral("entries")).toArray()) {
            const auto o = v.toObject();
            ValuationSeed s;
            s.id = o[QStringLiteral("id")].toString();
            if (s.id.isEmpty())
                continue;
            s.name = o[QStringLiteral("name")].toString();
            s.cik = o[QStringLiteral("cik")].toString();
            for (const auto& a : o[QStringLiteral("aliases")].toArray())
                s.aliases << a.toString();
            s.last_valuation_usd = o[QStringLiteral("last_valuation_usd")].toDouble();
            s.as_of = QDate::fromString(o[QStringLiteral("as_of")].toString(), Qt::ISODate);
            s.source_label = o[QStringLiteral("source_label")].toString();
            s.source_url = o[QStringLiteral("source_url")].toString();
            s.round_name = o[QStringLiteral("round_name")].toString();
            s.sector = o[QStringLiteral("sector")].toString();
            s.description = o[QStringLiteral("description")].toString();
            s.hq_city = o[QStringLiteral("hq_city")].toString();
            s.hq_state = o[QStringLiteral("hq_state")].toString();
            s.hq_country = o[QStringLiteral("hq_country")].toString();
            s.founded_year = o[QStringLiteral("founded")].toInt();
            for (const auto& k : o[QStringLiteral("key_investors")].toArray())
                s.key_investors << k.toString();
            for (const auto& t : o[QStringLiteral("tags")].toArray())
                s.tags << t.toString();
            out.append(s);
        }
        return out;
    };

    // 1) Bundled seed (ships with the app, under scripts/).
    seed_ = parse_file(python::PythonRunner::instance().scripts_dir() + "/pre_ipo_valuation_seed.json", "bundled");

    // 2) User override (optional): user/files/pre_ipo/valuation_overrides.json.
    //    Lets the user refresh stale
    //    valuations or add private names WITHOUT a rebuild. Override entries
    //    upsert by id — same id replaces the bundled entry, new ids are added.
    const QVector<ValuationSeed> overrides = parse_file(valuation_overrides_path(), "user override");
    int replaced = 0, added = 0;
    for (const auto& ov : overrides) {
        int idx = -1;
        for (int i = 0; i < seed_.size(); ++i)
            if (seed_[i].id == ov.id) {
                idx = i;
                break;
            }
        if (idx >= 0) {
            seed_[idx] = ov;
            ++replaced;
        } else {
            seed_.append(ov);
            ++added;
        }
    }

    LOG_INFO("PreIpo", QString("loaded %1 curated valuation seeds (overrides: %2 replaced, %3 added)")
                           .arg(seed_.size())
                           .arg(replaced)
                           .arg(added));
}

QSet<QString> PreIpoService::seed_fuzzy_norms(const ValuationSeed& s) const {
    QSet<QString> norms;
    const QString nm = norm_name(s.name);
    if (!nm.isEmpty())
        norms.insert(nm);
    // Only multi-word aliases participate in fuzzy matching — a bare single
    // token (e.g. "figure") is too generic and would bind to an unrelated
    // company. Single-token aliases still match exactly via the id tier.
    for (const auto& a : s.aliases) {
        if (!a.contains(' '))
            continue;
        const QString an = norm_name(a);
        if (!an.isEmpty())
            norms.insert(an);
    }
    return norms;
}

bool PreIpoService::seed_matches(const PrivateCompany& c, const ValuationSeed& s, const QSet<QString>& norms) const {
    // 1. CIK (most reliable — set only for verified operating-company filers).
    if (!s.cik.isEmpty() && c.cik == s.cik)
        return true;
    // 2. Exact id/alias: the seed id, or any seed alias (slugified) matching the
    //    company id or one of its aliases. This is how single-token aliases
    //    (e.g. "scaleai") match — they're excluded from the fuzzy tier.
    if (c.id == s.id || c.aliases.contains(s.id))
        return true;
    for (const auto& a : s.aliases) {
        const QString slug = slugify(a);
        if (c.aliases.contains(a))
            return true;
        if (!slug.isEmpty() && (c.id == slug || c.aliases.contains(slug)))
            return true;
    }
    // 3. Fuzzy normalized-name match (canonical name + multi-word aliases only).
    if (norms.contains(norm_name(c.name)))
        return true;
    for (const auto& a : c.aliases)
        if (norms.contains(norm_name(a)))
            return true;
    return false;
}

int PreIpoService::find_company_for_seed(const ValuationSeed& s) const {
    const QSet<QString> norms = seed_fuzzy_norms(s);
    // Prefer a CIK match (most reliable) before any other tier, then fall back
    // to the shared predicate. seed_ensure_companies has normally already
    // merged fragments into one row by the time this runs, so there's a single
    // match — but the CIK-first pass keeps the choice deterministic regardless.
    if (!s.cik.isEmpty())
        for (int i = 0; i < companies_.size(); ++i)
            if (companies_[i].cik == s.cik)
                return i;
    for (int i = 0; i < companies_.size(); ++i)
        if (seed_matches(companies_[i], s, norms))
            return i;
    return -1;
}

void PreIpoService::seed_ensure_companies() {
    if (seed_.isEmpty())
        return;
    for (const auto& s : seed_) {
        // Fuzzy norm-set (canonical name + multi-word aliases) — shared with
        // find_company_for_seed so the two passes can't disagree on matching.
        const QSet<QString> norms = seed_fuzzy_norms(s);

        // Gather ALL matching rows so fragmented duplicates (canonical-slug
        // stub vs Form-D legal-name entry) get merged, not left side by side.
        // Uses the same predicate as find_company_for_seed so the two passes
        // can't disagree about what a seed maps to.
        QVector<int> matches;
        for (int i = 0; i < companies_.size(); ++i)
            if (seed_matches(companies_[i], s, norms))
                matches.append(i);

        if (matches.isEmpty()) {
            // Seeded name with no SEC footprint (OpenAI, Anthropic, …): stub it
            // so marquee names always appear. Stubs are rebuilt from seed_ each
            // emit, so they survive cache hydration without being persisted.
            PrivateCompany stub;
            stub.id = s.id;
            stub.cik = s.cik;
            stub.name = s.name;
            stub.aliases = s.aliases;
            stub.sector = s.sector;
            stub.hq_city = s.hq_city;
            stub.hq_state = s.hq_state;
            stub.hq_country = s.hq_country;
            if (s.founded_year > 1900 && s.founded_year < 2100)
                stub.founded = QDate(s.founded_year, 1, 1);
            stub.key_investors = s.key_investors;
            stub.description =
                s.description.isEmpty() ? QStringLiteral("Tracked via curated valuation seed") : s.description;
            stub.ipo_status = IpoStatus::Rumored;
            stub.tags = s.tags.isEmpty() ? tags_for_company(stub) : s.tags;
            companies_.append(stub);
            continue;
        }

        // Pick the richest match as primary: prefer one with a CIK, then the one
        // with the most Form D rounds.
        int primary = matches.front();
        for (int idx : matches) {
            const auto& c = companies_[idx];
            const auto& p = companies_[primary];
            const bool better = (!c.cik.isEmpty() && p.cik.isEmpty()) ||
                                (c.cik.isEmpty() == p.cik.isEmpty() && c.rounds.size() > p.rounds.size());
            if (better)
                primary = idx;
        }
        QVector<int> remove;
        for (int idx : matches)
            if (idx != primary) {
                merge_company_into(companies_[primary], companies_[idx]);
                remove.append(idx);
            }

        auto& p = companies_[primary];
        auto add_alias = [&](const QString& a) {
            if (!a.isEmpty() && a != p.id && !p.aliases.contains(a))
                p.aliases << a;
        };
        // Prefer the friendlier seed display name (e.g. "SpaceX" over the Form D
        // legal name); keep the legal name searchable as an alias.
        if (!s.name.isEmpty() && p.name != s.name) {
            add_alias(p.name);
            p.name = s.name;
        }
        add_alias(s.id);
        add_alias(slugify(s.name));
        for (const auto& a : s.aliases)
            add_alias(a);
        // Fill descriptive fields only where SEC data is absent.
        if (p.sector.isEmpty())
            p.sector = s.sector;
        if (!p.founded.isValid() && s.founded_year > 1900 && s.founded_year < 2100)
            p.founded = QDate(s.founded_year, 1, 1);
        if (p.hq_city.isEmpty())
            p.hq_city = s.hq_city;
        if (p.hq_state.isEmpty())
            p.hq_state = s.hq_state;
        if (p.hq_country.isEmpty())
            p.hq_country = s.hq_country;
        if (p.key_investors.isEmpty())
            p.key_investors = s.key_investors;
        if (!s.description.isEmpty() && (p.description.isEmpty() || p.description.startsWith("Tracked via") ||
                                         p.description.startsWith("Source: SEC")))
            p.description = s.description;

        std::sort(remove.begin(), remove.end(), std::greater<int>());
        for (int idx : remove)
            companies_.removeAt(idx);
    }
}

void PreIpoService::seed_apply_valuation() {
    for (const auto& s : seed_) {
        const int idx = find_company_for_seed(s);
        if (idx < 0)
            continue;
        auto& c = companies_[idx];
        c.last_valuation_usd = s.last_valuation_usd; // overwrites the 0 set by recompute
        c.seed_source = s.source_label;
        c.seed_source_url = s.source_url;
        c.seed_as_of = s.as_of;
        c.seed_round = s.round_name;
    }
}

void PreIpoService::emit_summary() {
    // Order matters: reconcile/stub seeded names BEFORE attach_spv_activity (so
    // SPVs join to the canonical entry via aliases instead of spawning a dup
    // stub), and apply valuations AFTER recompute_analytics (which zeroes
    // last_valuation_usd on every pass).
    seed_ensure_companies();
    market_ensure_companies();
    // Before the join and before the emit. A load rebuilds companies_ from the
    // sweep, whose view of a company is a subset of what its own filer history
    // says; folding the EDGAR reads back in AFTER the emit left the screen
    // showing the sweep's single filing and its naive total until some
    // unrelated event repainted it.
    reapply_dossiers();
    attach_spv_activity(); // re-join the SPV side table to the latest companies_
    recompute_analytics();
    seed_apply_valuation();
    apply_listings();
    market_apply();
    run_listings_fetch(); // no-op unless the set of companies has changed
    PreIpoSummary summary;
    summary.companies = companies();
    summary.recent_form_d = form_d_;
    summary.ipo_pipeline = pipeline_;
    // A signal about a company that has left the list would open nothing.
    QSet<QString> shown;
    for (const auto& c : std::as_const(summary.companies))
        shown.insert(c.id);
    for (const auto& s : std::as_const(signals_))
        if (s.company_id.isEmpty() || shown.contains(s.company_id))
            summary.signal_list.append(s);
    summary.funds = funds_;
    summary.last_updated = QDateTime::currentDateTime();
    summary.loaded = (pending_bits_ == 0 && failed_bits_ == 0);
    emit data_loaded(summary);
}

// ── Secondary market ─────────────────────────────────────────────────────────

void PreIpoService::market_ensure_companies() {
    auto& cl = ClarityService::instance();
    const QSet<QString>& universe = cl.universe();
    if (universe.isEmpty())
        return;

    // Bind. Two rows claiming one page: a marketplace stub (added below on
    // an earlier pass, before the SEC row for the same company arrived) is
    // folded into the other row and removed — it carries nothing the other
    // lacks but its id, which stays as an alias so a star on it still finds
    // the company. Otherwise the page goes to the row with an SEC filer,
    // else the first; the other keeps no price rather than a copy.
    auto is_market_stub = [](const PrivateCompany& c, const QString& slug) {
        return (c.id == slug || c.id == QStringLiteral("clarity-") + slug) && c.cik.isEmpty() && c.rounds.isEmpty() &&
               c.fund_marks.isEmpty() && c.spv_activity.isEmpty() && !c.s1.first_filed.isValid() &&
               c.last_valuation_usd <= 0;
    };
    QHash<QString, int> bound;
    QVector<int> fold_away;
    for (int i = 0; i < companies_.size(); ++i) {
        auto& c = companies_[i];
        const QString slug = pm::match_slug(c.market.slug, c.id, c.name, c.aliases, universe);
        c.market.slug.clear();
        if (slug.isEmpty())
            continue;
        const auto it = bound.constFind(slug);
        if (it != bound.constEnd()) {
            const int j = *it;
            if (is_market_stub(companies_[j], slug) && !is_market_stub(c, slug)) {
                merge_company_into(c, companies_[j]);
                companies_[j].market.slug.clear();
                fold_away.append(j);
            } else if (is_market_stub(c, slug) && !is_market_stub(companies_[j], slug)) {
                merge_company_into(companies_[j], c);
                fold_away.append(i);
                continue;
            } else if (!companies_[j].cik.isEmpty() || c.cik.isEmpty()) {
                continue;
            } else {
                companies_[j].market.slug.clear();
            }
        }
        bound.insert(slug, i);
        c.market.slug = slug;
    }
    if (!fold_away.isEmpty()) {
        std::sort(fold_away.begin(), fold_away.end(), std::greater<int>());
        fold_away.erase(std::unique(fold_away.begin(), fold_away.end()), fold_away.end());
        for (int idx : fold_away)
            companies_.removeAt(idx);
        // Indices moved: rebuild the slug → row map.
        bound.clear();
        for (int i = 0; i < companies_.size(); ++i)
            if (!companies_[i].market.slug.isEmpty())
                bound.insert(companies_[i].market.slug, i);
    }

    // The marketplace's own names that nothing else carries: its listed rows
    // and any page read on demand (a search hit the user opened). A name the
    // list already has under a different slug ("Perplexity" vs the page
    // "perplexity-ai") binds that row instead of adding a second one —
    // exact name equality after the legal form, and only to a row that has
    // no page yet.
    QSet<QString> ids;
    QHash<QString, int> unbound_by_name;
    for (int i = 0; i < companies_.size(); ++i) {
        const auto& c = companies_.at(i);
        ids.insert(c.id);
        if (!c.market.slug.isEmpty())
            continue;
        QStringList names{c.name};
        names += c.aliases;
        for (const auto& n : names) {
            const QString k = pm::slugify(pm::strip_legal_form(n));
            if (!k.isEmpty() && !unbound_by_name.contains(k))
                unbound_by_name.insert(k, i);
        }
    }
    auto add_stub = [&](const QString& slug, const QString& name, const QString& desc) {
        if (slug.isEmpty() || bound.contains(slug))
            return;
        if (!name.isEmpty()) {
            // "Perplexity AI" on the marketplace is "Perplexity" in the list:
            // a trailing "AI" is the one word dropped in both directions.
            const QString k = pm::slugify(pm::strip_legal_form(name));
            auto it = unbound_by_name.constFind(k);
            if (it == unbound_by_name.constEnd() && k.endsWith(QLatin1String("-ai")))
                it = unbound_by_name.constFind(k.left(k.size() - 3));
            if (it == unbound_by_name.constEnd())
                it = unbound_by_name.constFind(k + QStringLiteral("-ai"));
            if (it != unbound_by_name.constEnd() && companies_[*it].market.slug.isEmpty()) {
                auto& c = companies_[*it];
                c.market.slug = slug;
                // Remembered as an alias so the next pass binds it by slug.
                if (!c.aliases.contains(slug))
                    c.aliases << slug;
                bound.insert(slug, *it);
                return;
            }
        }
        PrivateCompany stub;
        // The id IS the slug, which is what makes this idempotent: the next
        // pass's match_slug binds it by id. A clash with an unrelated id
        // (which, by construction, did not match this slug) gets a prefix.
        stub.id = ids.contains(slug) ? QStringLiteral("clarity-") + slug : slug;
        stub.name = name.isEmpty() ? pm::display_from_slug(slug) : name;
        stub.description = desc;
        stub.market.slug = slug;
        stub.ipo_status = IpoStatus::Unknown;
        bound.insert(slug, companies_.size());
        ids.insert(stub.id);
        companies_.append(stub);
    };
    for (const auto& m : cl.listed())
        add_stub(m.slug, m.name, m.description);
    for (auto it = cl.companies().cbegin(); it != cl.companies().cend(); ++it)
        add_stub(it.key(), it->name, it->description);

    // Keep every bound page current in the background (C50/browse names are
    // already queued by the service itself).
    QStringList wanted;
    for (auto it = bound.cbegin(); it != bound.cend(); ++it)
        wanted << it.key();
    wanted.sort();
    cl.want(wanted);
}

void PreIpoService::market_apply() {
    const auto& cl = ClarityService::instance();
    QHash<QString, const ClarityMember*> listed;
    for (const auto& m : cl.listed())
        listed.insert(m.slug, &m);
    QSet<QString> c50;
    for (const auto& m : cl.index().members)
        c50.insert(m.slug);

    for (auto& c : companies_) {
        const QString slug = c.market.slug;
        c.financing.clear();
        if (slug.isEmpty()) {
            c.market = MarketQuote{};
            continue;
        }
        const auto rec = cl.companies().constFind(slug);
        if (rec != cl.companies().constEnd()) {
            c.market = rec->quote;
            c.financing = rec->rounds;
            if (c.description.isEmpty() || c.description.startsWith("Tracked via") ||
                c.description.startsWith("Source: SEC"))
                c.description = rec->description;
            if (c.key_investors.isEmpty())
                c.key_investors = rec->key_investors;
            if (!c.founded.isValid()) {
                const int y = rec->founded.toInt();
                if (y > 1800 && y < 2100)
                    c.founded = QDate(y, 1, 1);
            }
            if (c.hq_city.isEmpty() && !rec->hq.isEmpty()) {
                const QStringList parts = rec->hq.split(',');
                c.hq_city = parts.value(0).trimmed();
                c.hq_state = parts.value(1).trimmed();
            }
            if (c.sector.isEmpty() && !rec->tags.isEmpty())
                c.sector = rec->tags.first();
            if (c.sub_sector.isEmpty() && rec->tags.size() > 1)
                c.sub_sector = rec->tags.at(1);
            c.website = rec->website;
            c.employees_band = rec->employees;
            // A marketplace that reports the company public fills in where
            // SEC has not confirmed a listing (no CIK to check by, or the
            // listing check has not answered — it needs a configured SEC
            // contact). SEC's own answer, when there is one, stands.
            if (c.listed_ticker.isEmpty() && !rec->public_ticker.isEmpty()) {
                c.listed_ticker = rec->public_ticker;
                c.listed_on = rec->ipo_date;
                if (listing_state(c.listed_ticker, c.listed_on, QDate::currentDate()) == ListingState::JustListed)
                    c.ipo_status = IpoStatus::Listed;
            }
            if (rec->acquired && c.ipo_status == IpoStatus::Unknown)
                c.ipo_status = IpoStatus::Acquired;
        } else {
            c.market = MarketQuote{};
            c.market.slug = slug;
            c.market.source = QStringLiteral("Clarity");
            if (const auto it = listed.constFind(slug); it != listed.constEnd()) {
                c.market.price = (*it)->price;
                c.market.chg_6m_pct = (*it)->chg_6m_pct;
                c.market.list_last_round_valuation = (*it)->last_round_valuation;
                if (c.description.isEmpty())
                    c.description = (*it)->description;
            }
        }
        c.market.c50 = c50.contains(slug);
    }
}

// ── Listings ─────────────────────────────────────────────────────────────────

void PreIpoService::apply_listings() {
    const QDate today = QDate::currentDate();
    for (auto& c : companies_) {
        const auto it = listings_.constFind(c.cik);
        if (c.cik.isEmpty() || it == listings_.constEnd()) {
            c.listed_ticker.clear();
            c.listed_on = {};
            continue;
        }
        c.listed_ticker = it->first;
        c.listed_on = it->second;
        if (listing_state(c.listed_ticker, c.listed_on, today) == ListingState::JustListed) {
            // Its last week on the list: say plainly what it now is.
            c.ipo_status = IpoStatus::Listed;
            c.ipo_expected_window = QStringLiteral("Listed %1 as %2")
                                        .arg(c.listed_on.toString(QStringLiteral("d MMM yyyy")), c.listed_ticker);
        }
    }
}

void PreIpoService::run_listings_fetch() {
    QStringList ciks;
    for (const auto& c : std::as_const(companies_))
        if (!c.cik.isEmpty())
            ciks << c.cik;
    ciks.removeDuplicates();
    ciks.sort();
    // Asked once per set of companies and once a day: a listing is news at
    // most daily, and emit_summary() runs many times per load.
    const QString key = QDate::currentDate().toString(Qt::ISODate) + QLatin1Char('|') + ciks.join(QLatin1Char(','));
    if (ciks.isEmpty() || key == listings_asked_for_)
        return;
    listings_asked_for_ = key;
    QPointer<PreIpoService> self = this;
    const QString payload = QString::fromUtf8(
        QJsonDocument(QJsonObject{{"ciks", QJsonArray::fromStringList(ciks)}}).toJson(QJsonDocument::Compact));
    python::PythonRunner::instance().run(
        QStringLiteral("pre_ipo_listings.py"), {QStringLiteral("listings"), payload},
        [self](python::PythonResult result) {
            if (!self)
                return;
            const QJsonObject o = QJsonDocument::fromJson(python::extract_json(result.output).toUtf8()).object();
            if (!result.success || o.isEmpty() || o.contains(QStringLiteral("error"))) {
                // Not an answer: the last known listings stand, and the
                // question is asked again on the next load.
                LOG_WARN("PreIpo", "listing check failed (non-fatal): " +
                                       o.value(QStringLiteral("error")).toString(result.error).left(200));
                self->listings_asked_for_.clear();
                return;
            }
            const auto fresh = parse_listings(o);
            self->save_cache(QStringLiteral("listings.json"), QJsonDocument(o));
            if (fresh == self->listings_)
                return;
            self->listings_ = fresh;
            LOG_INFO("PreIpo", QString("%1 followed companies have listed").arg(fresh.size()));
            self->emit_summary();
        },
        /*stream*/ {}, /*timeout*/ 60'000);
}

void PreIpoService::finalize_load() {
    loading_ = false;
    force_refresh_ = false;
    const bool any_failed = failed_bits_ != 0;
    loaded_ = !any_failed;
    LOG_INFO("PreIpo", QString("Load finished: %1 companies, %2 S-1 filers, %3 signals, "
                               "%4 funds (failed_bits=%5)")
                           .arg(companies_.size())
                           .arg(pipeline_.size())
                           .arg(signals_.size())
                           .arg(funds_.size())
                           .arg(failed_bits_));
    if (any_failed) {
        // The probe was stamped up front, which held a failed load off for
        // six hours, across restarts, while saying "will retry". Unstamp it
        // and try again in half an hour.
        // the six-hour gate then opens in 30 minutes (opens of the screen
        // meanwhile do not re-probe), and one timer asks then
        cursors_[QStringLiteral("last_checked")] =
            QDateTime::currentDateTime().addSecs(-(6 * 60 * 60 - 30 * 60)).toString(Qt::ISODate);
        save_cursors();
        if (!retry_timer_) {
            retry_timer_ = new QTimer(this);
            retry_timer_->setSingleShot(true);
            connect(retry_timer_, &QTimer::timeout, this, [this]() {
                if (!loading_)
                    load_data();
            });
        }
        retry_timer_->start(30 * 60 * 1000 + 5000);
        emit error_occurred(QStringLiteral("One or more SEC sources failed; partial data shown. "
                                           "Trying again in 30 minutes."));
    }
}

// ── Daily auto-refresh ───────────────────────────────────────────────────────

void PreIpoService::schedule_next_daily_refresh() {
    const QTimeZone et("America/New_York");
    if (!et.isValid()) {
        LOG_WARN("PreIpo", "America/New_York timezone unavailable; daily auto-refresh disabled");
        return;
    }
    const QDateTime now_et = QDateTime::currentDateTime().toTimeZone(et);
    QDateTime target(now_et.date(), QTime(5, 0), et);
    if (target <= now_et)
        target = target.addDays(1);
    const qint64 ms = now_et.msecsTo(target);

    LOG_INFO("PreIpo", QString("Next daily auto-refresh at %1 ET (%2 min away)")
                           .arg(target.toString("yyyy-MM-dd hh:mm"))
                           .arg(ms / 60'000));

    QPointer<PreIpoService> self = this;
    QTimer::singleShot(static_cast<int>(std::min<qint64>(ms, INT_MAX)), this, [self]() {
        if (!self)
            return;
        if (self->loading_) {
            LOG_INFO("PreIpo", "Daily auto-refresh fired while a load is in flight — skipping this tick");
        } else {
            LOG_INFO("PreIpo", "Daily auto-refresh firing (05:00 ET pre-warm)");
            self->refresh_internal(/*force*/ false); // data-based: cheap if nothing filed
        }
        self->schedule_next_daily_refresh();
    });
}

// ── Persistent cache ─────────────────────────────────────────────────────────

QString PreIpoService::cache_dir() const {
    const QString dir = AppPaths::cache() + "/pre_ipo";
    QDir().mkpath(dir);
    return dir;
}

bool PreIpoService::load_from_cache() {
    bool loaded_any = false;
    auto read = [&](const QString& filename) -> QJsonDocument {
        const QString path = cache_dir() + "/" + filename;
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly))
            return {};
        const QByteArray bytes = f.readAll();
        f.close();
        return QJsonDocument::fromJson(bytes);
    };

    // Self-heal cursor/cache desync: a source's change cursor is only
    // trustworthy if that source's cache actually loaded. If the cache file is
    // missing or corrupt while its cursor persisted (e.g. a prior save_cache()
    // failed on a full disk, or the file was truncated), the data-based gate
    // would return "unchanged" against the live cursor forever and the data
    // would never reload. Drop the cursor for any source that didn't hydrate so
    // the next refresh fetches it in full (which rewrites both cache + cursor).
    bool cursors_changed = false;
    auto load_source = [&](const QString& file, const QString& cursor_key, auto&& parse_if_ok) {
        const QJsonDocument doc = read(file);
        if (parse_if_ok(doc)) {
            loaded_any = true;
        } else if (cursors_.contains(cursor_key)) {
            cursors_.remove(cursor_key);
            cursors_changed = true;
        }
    };

    load_source(QStringLiteral("form_d.json"), QStringLiteral("form_d"), [&](const QJsonDocument& d) {
        if (!d.isObject())
            return false;
        parse_form_d_response(d.object());
        return true;
    });
    load_source(QStringLiteral("marks.json"), QStringLiteral("marks"), [&](const QJsonDocument& d) {
        if (!d.isObject())
            return false;
        parse_marks_response(d.object());
        return true;
    });
    load_source(QStringLiteral("pipeline.json"), QStringLiteral("s1"), [&](const QJsonDocument& d) {
        if (!d.isArray())
            return false;
        parse_pipeline_response(d.array());
        return true;
    });
    load_source(QStringLiteral("spv.json"), QStringLiteral("spv"), [&](const QJsonDocument& d) {
        if (!d.isObject())
            return false;
        parse_spv_response(d.object()); // attached on the next emit_summary()
        return true;
    });

    // What was last known about who has listed, so a company that trades is
    // not shown as private for the seconds until SEC is asked again.
    if (const QJsonDocument d = read(QStringLiteral("listings.json")); d.isObject())
        listings_ = parse_listings(d.object());

    if (cursors_changed)
        save_cursors();

    if (loaded_any) {
        LOG_INFO("PreIpo", QString("Hydrated %1 companies from cache (%2 S-1 filers, %3 funds)")
                               .arg(companies_.size())
                               .arg(pipeline_.size())
                               .arg(funds_.size()));
    }
    return loaded_any;
}

void PreIpoService::save_cache(const QString& filename, const QJsonDocument& doc) {
    const QString path = cache_dir() + "/" + filename;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        LOG_WARN("PreIpo", "Failed to open cache file for writing: " + path);
        return;
    }
    f.write(doc.toJson(QJsonDocument::Compact));
    f.close();
}

// ── Data-based change cursors ─────────────────────────────────────────────────

void PreIpoService::load_cursors() {
    QFile f(cache_dir() + "/cursors.json");
    if (!f.open(QIODevice::ReadOnly))
        return;
    cursors_ = QJsonDocument::fromJson(f.readAll()).object();
    f.close();
}

void PreIpoService::save_cursors() {
    QFile f(cache_dir() + "/cursors.json");
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        LOG_WARN("PreIpo", "Failed to write cursors.json");
        return;
    }
    f.write(QJsonDocument(cursors_).toJson(QJsonDocument::Compact));
    f.close();
}

QString PreIpoService::cursor_payload(QJsonObject base, const QString& src) const {
    // A forced refresh deliberately omits the prior cursor so Python treats it
    // as a first run and re-fetches in full.
    if (!force_refresh_ && cursors_.contains(src))
        base[QStringLiteral("prev_cursor")] = cursors_.value(src);
    return QString::fromUtf8(QJsonDocument(base).toJson(QJsonDocument::Compact));
}

} // namespace finterm::services
