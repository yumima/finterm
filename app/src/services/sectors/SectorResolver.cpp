#include "services/sectors/SectorResolver.h"

#include "core/logging/Logger.h"
#include "services/markets/MarketDataService.h"
#include "storage/sqlite/Database.h"

#include <QDateTime>
#include <QJsonObject>
#include <QPointer>
#include <QSet>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

namespace finterm::services {

namespace {

constexpr qint64 kRetryTransientSec = 120;               // refused / unanswered: says nothing about the symbol
constexpr qint64 kRetryErrorSec = 3600;                  // failed some other way: still not an answer
constexpr qint64 kNoSectorRecheckSec = 30LL * 24 * 3600; // a fund's "no sector": a ticker can be reused

// Yahoo quote types that never carry a sector: their "Unclassified" is the
// answer, not a lookup to repeat each launch.
bool never_has_sector(const QString& quote_type) {
    static const QSet<QString> kNoSectorTypes{"ETF",      "MUTUALFUND", "MONEYMARKET", "INDEX", "CRYPTOCURRENCY",
                                              "CURRENCY", "FUTURE"};
    return kNoSectorTypes.contains(quote_type.toUpper());
}

// The daemon's get_info writes "N/A" for a missing string field.
QString field(const QJsonObject& info, const char* key) {
    const QString v = info.value(QLatin1String(key)).toString().trimmed();
    return v == QLatin1String("N/A") ? QString() : v;
}

// Symbols that look like bare TSX tickers (letters only, 1–5 chars, no
// suffix): Canadian holdings often arrive without the exchange suffix, so one
// Yahoo has no listing for is asked again as `.TO`.
bool looks_like_canadian_bare(const QString& symbol) {
    if (symbol.contains('.') || symbol.contains('-') || symbol.contains('='))
        return false;
    if (symbol.length() < 1 || symbol.length() > 5)
        return false;
    for (auto ch : symbol) {
        if (!ch.isLetter())
            return false;
    }
    return true;
}

} // namespace

SectorResolver& SectorResolver::instance() {
    static SectorResolver s;
    return s;
}

SectorResolver::SectorResolver() {
    load_cache();
}

QString SectorResolver::normalize(const QString& symbol) {
    return symbol.trimmed().toUpper();
}

QString SectorResolver::fallback_for_unresolvable(const QString& symbol) {
    // Heuristic: symbols ending in letters with no exchange suffix and length
    // >= 5 that failed yfinance are almost always Canadian mutual fund codes
    // like TDB8150. Treat those as Cash/Fund.
    if (symbol.length() >= 6 && symbol.startsWith("TDB"))
        return "Cash";
    return "Unclassified";
}

void SectorResolver::load_cache() {
    auto& db_mgr = finterm::Database::instance();
    if (!db_mgr.is_open())
        return;

    QSqlQuery q(db_mgr.raw_db());
    if (!q.exec("SELECT symbol, sector, quote_type, resolved_at FROM sector_cache")) {
        LOG_WARN("SectorResolver", "Cache load failed: " + q.lastError().text());
        return;
    }

    QMutexLocker lock(&mutex_);
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    int loaded = 0;
    while (q.next()) {
        QString sym = q.value(0).toString();
        QString sec = q.value(1).toString();

        // A negative entry is re-confirmed once per session, not trusted:
        // until 2026-10 a refused lookup (Yahoo's 401 bursts) was stored as
        // "Unclassified" — 13 of 43 such rows here were real companies. One
        // lookup per fund/ETF per launch is the price of never serving one.
        // A sector the user set (override) stands.
        const QString quote_type = q.value(2).toString();
        const bool is_negative = sec.isEmpty() || sec == "Unclassified";
        const bool settled_fund = never_has_sector(quote_type) && now - q.value(3).toLongLong() < kNoSectorRecheckSec;
        if (is_negative && quote_type != QLatin1String("override") && !settled_fund)
            continue;

        if (!sec.isEmpty()) {
            cache_.insert(sym, sec);
            ++loaded;
        }
    }
    LOG_INFO("SectorResolver", QString("Loaded %1 sector cache entries").arg(loaded));
}

void SectorResolver::persist(const QString& symbol, const QString& sector, const QString& industry,
                             const QString& quote_type) {
    auto& db_mgr = finterm::Database::instance();
    if (!db_mgr.is_open())
        return;

    QSqlQuery q(db_mgr.raw_db());
    q.prepare("INSERT INTO sector_cache (symbol, sector, industry, quote_type, resolved_at) "
              "VALUES (?, ?, ?, ?, ?) "
              "ON CONFLICT(symbol) DO UPDATE SET "
              "sector=excluded.sector, industry=excluded.industry, "
              "quote_type=excluded.quote_type, resolved_at=excluded.resolved_at");
    q.addBindValue(symbol);
    q.addBindValue(sector);
    q.addBindValue(industry);
    q.addBindValue(quote_type);
    q.addBindValue(QDateTime::currentSecsSinceEpoch());
    if (!q.exec())
        LOG_WARN("SectorResolver", "Cache write failed: " + q.lastError().text());
}

void SectorResolver::remember(const QString& symbol, const QString& sector) {
    QString sym = normalize(symbol);
    QString sec = sector.trimmed();
    if (sym.isEmpty() || sec.isEmpty())
        return;

    {
        QMutexLocker lock(&mutex_);
        cache_.insert(sym, sec);
    }
    persist(sym, sec, {}, "override");
    emit sector_resolved(sym, sec);
}

QString SectorResolver::sector_for(const QString& symbol) {
    QString sym = normalize(symbol);
    if (sym.isEmpty())
        return {};

    QMutexLocker lock(&mutex_);
    auto it = cache_.constFind(sym);
    if (it != cache_.constEnd())
        return it.value();

    if (const auto ra = retry_after_.constFind(sym);
        ra != retry_after_.constEnd() && QDateTime::currentSecsSinceEpoch() < ra.value())
        return {};
    if (!inflight_.contains(sym)) {
        inflight_.insert(sym);
        lock.unlock();
        resolve_async(sym);
    }
    return {};
}

void SectorResolver::prefetch(const QStringList& symbols) {
    for (const auto& s : symbols)
        (void)sector_for(s);
}

void SectorResolver::defer(const QString& symbol, qint64 secs) {
    QMutexLocker lock(&mutex_);
    inflight_.remove(symbol);
    retry_after_.insert(symbol, QDateTime::currentSecsSinceEpoch() + secs);
}

void SectorResolver::finish(const QString& symbol, const QString& sector, const QString& industry,
                            const QString& quote_type) {
    const QString final_sector = sector.isEmpty() ? fallback_for_unresolvable(symbol) : sector;
    {
        QMutexLocker lock(&mutex_);
        cache_.insert(symbol, final_sector);
        inflight_.remove(symbol);
    }
    persist(symbol, final_sector, industry, quote_type);
    emit sector_resolved(symbol, final_sector);
}

void SectorResolver::resolve_async(const QString& symbol) {
    QPointer<SectorResolver> self = this;
    using InfoReply = MarketDataService::InfoReply;
    // The company profile alone: the sector needs nothing else.
    MarketDataService::instance().fetch_info_raw(symbol, [self, symbol](const InfoReply& r) {
        if (!self)
            return;
        // Only an ANSWER may become "Unclassified" — a refused or failed
        // lookup (a 401 burst) used to be stored as one for 7 days, for
        // companies Yahoo does classify.
        if (!r.ok) {
            LOG_WARN("SectorResolver", QString("No answer for %1 — not classifying it").arg(symbol));
            self->defer(symbol, r.transient ? kRetryTransientSec : kRetryErrorSec);
            return;
        }
        // Try 2: Yahoo has no listing by this name (no company name) and it
        // looks like a bare TSX ticker — ask for its .TO listing. A listing
        // without a sector (a fund, an ETF) is an answer, not a miss.
        if (field(r.info, "company_name").isEmpty() && looks_like_canadian_bare(symbol)) {
            MarketDataService::instance().fetch_info_raw(symbol + ".TO", [self, symbol, r](const InfoReply& r2) {
                if (!self)
                    return;
                // .TO is a guess: refused -> ask again later; no such
                // listing either -> the first answer stands.
                if (!r2.ok && r2.transient) {
                    self->defer(symbol, kRetryTransientSec);
                    return;
                }
                const bool listed = r2.ok && !field(r2.info, "company_name").isEmpty();
                const QJsonObject& info = listed ? r2.info : r.info;
                self->finish(symbol, field(info, "sector"), field(info, "industry"), field(info, "quote_type"));
            });
            return;
        }
        self->finish(symbol, field(r.info, "sector"), field(r.info, "industry"), field(r.info, "quote_type"));
    });
}

} // namespace finterm::services
