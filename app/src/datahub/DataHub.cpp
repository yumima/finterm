#include "datahub/DataHub.h"

#include "core/logging/Logger.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QGuiApplication>
#include <QMetaObject>
#include <QMutexLocker>
#include <QThread>

#include <algorithm>

namespace finterm::datahub {

namespace {
qint64 now_ms() {
    return QDateTime::currentMSecsSinceEpoch();
}
} // namespace

// ── Singleton ──────────────────────────────────────────────────────────────

DataHub& DataHub::instance() {
    static DataHub s;
    return s;
}

DataHub::DataHub() {
    // Hub lives on whichever thread first touched instance() — almost
    // always the GUI thread at app startup. moveToThread not needed;
    // publish() marshals cross-thread via queued invocation.
    scheduler_.setInterval(1000); // 1 s tick — policies are ms, so this
                                  // is plenty of resolution for TTLs
                                  // measured in seconds.
    connect(&scheduler_, &QTimer::timeout, this, &DataHub::scheduler_body);
    scheduler_.start();

    // Pause the scheduler when no window is visible — i.e. the user has
    // minimised the last terminal window or the OS has hidden the app.
    // The scheduler does TTL-expiry walks + producer dispatch on every
    // tick; with the window invisible that's all wasted CPU + network.
    // We resume on the next Active transition; subscribers' first peek()
    // after waking re-triggers any cold paths through the normal flow.
    //
    // Distinction: ApplicationInactive (another window has focus) keeps
    // the scheduler running — the terminal is still on screen, just not
    // foreground, and traders typically want quotes ticking in the
    // background. Only ApplicationHidden (everything minimised) pauses.
    if (qApp) {
        connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
            const bool hidden = (state == Qt::ApplicationHidden || state == Qt::ApplicationSuspended);
            if (hidden && scheduler_.isActive()) {
                scheduler_.stop();
                LOG_DEBUG("DataHub", "Scheduler paused (app hidden)");
            } else if (!hidden && !scheduler_.isActive()) {
                scheduler_.start();
                LOG_DEBUG("DataHub", "Scheduler resumed (app visible)");
            }
        });
    }

    // Coalesce timer — single-shot, armed by request(), fires once per window.
    // Default 100ms so widget burst subscriptions (dashboard + markets both
    // opening) collapse into one producer->refresh() per producer. Tunable
    // via set_coalesce_window_ms() — tests commonly use 0 for synchronous
    // dispatch.
    coalesce_timer_.setSingleShot(true);
    coalesce_timer_.setInterval(coalesce_window_ms_);
    connect(&coalesce_timer_, &QTimer::timeout, this, &DataHub::flush_coalesced_requests);

    LOG_INFO("DataHub", QString("Initialised (scheduler tick = 1s, coalesce window = %1ms)").arg(coalesce_window_ms_));
}

void DataHub::set_coalesce_window_ms(int ms) {
    if (ms < 0)
        ms = 0;
    coalesce_window_ms_ = ms;
    // Apply on the hub thread so the timer's internal state isn't touched
    // from a foreign thread.
    QMetaObject::invokeMethod(this, [this, ms]() { coalesce_timer_.setInterval(ms); }, Qt::QueuedConnection);
}

// ── Pattern match ──────────────────────────────────────────────────────────

bool DataHub::pattern_matches(const QString& pattern, const QString& topic) {
    // Only `*`-suffix wildcards are supported per DATAHUB_ARCHITECTURE.md §3.1.
    if (!pattern.endsWith(QLatin1Char('*')))
        return pattern == topic;
    const auto prefix = QStringView{pattern}.left(pattern.size() - 1);
    return topic.size() >= prefix.size() && QStringView{topic}.startsWith(prefix);
}

// ── Policy resolution ──────────────────────────────────────────────────────

TopicPolicy DataHub::resolve_policy(const QString& topic) const {
    // Caller holds mutex_.
    auto it = topics_.find(topic);
    if (it != topics_.end() && it->policy_explicit)
        return it->policy;
    // Pattern policies are searched in registration order; first match wins.
    for (const auto& pp : pattern_policies_)
        if (pattern_matches(pp.first, topic))
            return pp.second;
    return TopicPolicy{}; // defaults (30s TTL, 5s min interval, pull)
}

DataHub::TopicState& DataHub::state_for(const QString& topic) {
    // Caller holds mutex_.
    auto it = topics_.find(topic);
    if (it == topics_.end()) {
        TopicState fresh;
        fresh.policy = resolve_policy(topic);
        it = topics_.insert(topic, fresh);
    }
    return it.value();
}

Producer* DataHub::find_producer(const QString& topic) const {
    // Caller holds mutex_.
    // Pattern index is sorted by prefix length DESC so the first entry
    // whose prefix matches is also the most specific (longest-prefix win).
    for (const auto& e : pattern_index_) {
        if (e.is_wildcard) {
            if (topic.size() >= e.prefix.size() && QStringView{topic}.startsWith(e.prefix))
                return e.owner;
        } else {
            if (topic == e.prefix)
                return e.owner;
        }
    }
    return nullptr;
}

void DataHub::rebuild_pattern_index() {
    // Caller holds mutex_. Called from register_producer / unregister_producer.
    pattern_index_.clear();
    for (Producer* p : producers_) {
        for (const auto& pat : p->topic_patterns()) {
            PatternEntry e;
            e.owner = p;
            if (pat.endsWith(QLatin1Char('*'))) {
                e.prefix = pat.left(pat.size() - 1);
                e.is_wildcard = true;
            } else {
                e.prefix = pat;
                e.is_wildcard = false;
            }
            pattern_index_.append(std::move(e));
        }
    }
    // Sort longest prefix first so iteration in find_producer() returns
    // the most specific match.
    std::sort(pattern_index_.begin(), pattern_index_.end(),
              [](const PatternEntry& a, const PatternEntry& b) { return a.prefix.size() > b.prefix.size(); });
}

// ── Subscription ───────────────────────────────────────────────────────────

void DataHub::on_owner_destroyed(QObject* owner) {
    remove_owner(owner, /*by_address=*/false);
}

void DataHub::remove_owner(QObject* owner, bool by_address) {
    // Note: owner may be destroyed: do NOT dereference it as QObject*. We
    // only use the pointer value as a map key.
    //
    // by_address = false is the queued QObject::destroyed handler. By the
    // time it runs the dead owner's QPointers are null, and its address may
    // already belong to a new object that subscribed since (the allocator
    // reuses it — a widget rebuilt in place, a QObject on the stack in a
    // loop). So it removes only the dead (null) subscriptions and keeps the
    // index entries a live owner at that address still has. Matching by
    // address here removed the new owner's subscription: it never got its
    // refresh (test_datahub primed_iff_initial_value_delivered, macOS CI).
    // by_address = true is unsubscribe(owner): the owner is alive, and its
    // subscriptions are the ones with its address.
    QMutexLocker lock(&mutex_);

    // Sweeps `vec`; true when a live subscription of this address is left.
    auto sweep = [owner, by_address](auto& vec) {
        vec.erase(std::remove_if(vec.begin(), vec.end(),
                                 [owner, by_address](const auto& s) {
                                     return by_address ? dead_or_owned_by(s, owner) : s.owner.isNull();
                                 }),
                  vec.end());
        return std::any_of(vec.begin(), vec.end(), [owner](const auto& s) { return s.owner.data() == owner; });
    };
    // Keeps in an owner's index only the keys it still has a subscription
    // in; drops the index when none is left.
    auto prune_index = [owner](auto& index, const QSet<QString>& kept) {
        if (kept.isEmpty())
            index.remove(owner);
        else
            index[owner] = kept;
    };

    if (auto topics_it = owner_topics_.find(owner); topics_it != owner_topics_.end()) {
        QSet<QString> kept;
        const QSet<QString> topics = topics_it.value();
        for (const auto& topic : topics) {
            auto sub_it = subscriptions_.find(topic);
            if (sub_it == subscriptions_.end())
                continue;
            auto& vec = sub_it.value();
            if (sweep(vec))
                kept.insert(topic);
            if (vec.isEmpty()) {
                subscriptions_.erase(sub_it);
                // Topic just went idle — drop cached state if policy opted in.
                // Done under the same lock to keep state coherent.
                if (auto ts_it = topics_.find(topic); ts_it != topics_.end() && ts_it->policy.drop_on_idle) {
                    topics_.erase(ts_it);
                }
                emit topic_idle(topic);
            }
        }
        prune_index(owner_topics_, kept);
    }

    if (auto pats_it = owner_patterns_.find(owner); pats_it != owner_patterns_.end()) {
        QSet<QString> kept;
        const QSet<QString> patterns = pats_it.value();
        for (const auto& pattern : patterns) {
            auto sub_it = pattern_subscriptions_.find(pattern);
            if (sub_it == pattern_subscriptions_.end())
                continue;
            auto& vec = sub_it.value();
            if (sweep(vec))
                kept.insert(pattern);
            if (vec.isEmpty())
                pattern_subscriptions_.erase(sub_it);
        }
        prune_index(owner_patterns_, kept);
    }

    // Mirror cleanup for error subscriptions.
    if (auto err_topics_it = error_owner_topics_.find(owner); err_topics_it != error_owner_topics_.end()) {
        QSet<QString> kept;
        const QSet<QString> topics = err_topics_it.value();
        for (const auto& topic : topics) {
            auto sub_it = error_subscriptions_.find(topic);
            if (sub_it == error_subscriptions_.end())
                continue;
            auto& vec = sub_it.value();
            if (sweep(vec))
                kept.insert(topic);
            if (vec.isEmpty())
                error_subscriptions_.erase(sub_it);
        }
        prune_index(error_owner_topics_, kept);
    }
    if (auto err_pats_it = error_owner_patterns_.find(owner); err_pats_it != error_owner_patterns_.end()) {
        QSet<QString> kept;
        const QSet<QString> patterns = err_pats_it.value();
        for (const auto& pattern : patterns) {
            auto sub_it = error_pattern_subscriptions_.find(pattern);
            if (sub_it == error_pattern_subscriptions_.end())
                continue;
            auto& vec = sub_it.value();
            if (sweep(vec))
                kept.insert(pattern);
            if (vec.isEmpty())
                error_pattern_subscriptions_.erase(sub_it);
        }
        prune_index(error_owner_patterns_, kept);
    }
}

void DataHub::deliver_initial_value(QObject* owner, const std::function<void(const QVariant&)>& slot,
                                    const QVariant& snapshot) {
    // Delivered on the owner's thread via queued invocation.
    if (!snapshot.isValid())
        return;

    QPointer<QObject> safe_owner = owner;
    QMetaObject::invokeMethod(
        owner,
        [safe_owner, slot, snapshot]() {
            if (safe_owner)
                slot(snapshot);
        },
        Qt::QueuedConnection);
}

QMetaObject::Connection DataHub::subscribe(QObject* owner, const QString& topic,
                                           std::function<void(const QVariant&)> slot) {
    Q_ASSERT(owner && "subscribe requires a non-null owner for lifetime tracking");

    bool became_active = false;
    bool needs_cold_start_fetch = false;
    QVariant initial; // valid = handed to the subscriber below
    {
        QMutexLocker lock(&mutex_);
        // Make sure the topic state exists with correct policy.
        auto& st = state_for(topic);

        // One clock reading decides both: the subscription is primed exactly
        // when it is handed the value — never primed with nothing delivered.
        const qint64 t = now_ms();
        if (st.value.isValid() && (st.policy.push_only || (t - st.last_publish_ms) < st.policy.ttl_ms))
            initial = st.value;

        Subscription sub;
        sub.owner = owner;
        sub.slot = slot;
        sub.is_pattern = false;
        sub.primed = initial.isValid();

        auto& bucket = subscriptions_[topic];
        if (bucket.isEmpty())
            became_active = true;
        bucket.append(std::move(sub));
        owner_topics_[owner].insert(topic);

        // Cold-start fetch: if we have no cached value AND nothing is in flight,
        // request a forced refresh so the widget gets data on the first scheduler
        // tick rather than waiting for TTL/min_interval to line up. `push_only`
        // topics have no producer-side pull, so skip — they only get data via
        // explicit publish() calls.
        const bool have_fresh_value =
            st.value.isValid() && st.last_publish_ms > 0 && (t - st.last_publish_ms) < st.policy.ttl_ms;
        if (!have_fresh_value && !st.in_flight && !st.policy.push_only) {
            needs_cold_start_fetch = true;
        }
    }

    // Auto-cleanup on owner destruction. The QObject::destroyed signal
    // fires on the owner's thread — marshal to ours via QueuedConnection
    // so mutex_ is acquired from the hub thread.
    auto conn = connect(
        owner, &QObject::destroyed, this, [this, owner](QObject*) { on_owner_destroyed(owner); }, Qt::QueuedConnection);

    if (became_active) {
        emit topic_active(topic);
    }
    deliver_initial_value(owner, slot, initial);

    // Dispatch the cold-start fetch outside the mutex. force=true bypasses
    // min_interval_ms but per-producer rate limit still applies.
    if (needs_cold_start_fetch) {
        request_impl({topic}, /*force=*/true, /*waiting=*/false);
    }
    return conn;
}

QMetaObject::Connection DataHub::subscribe_pattern(QObject* owner, const QString& pattern,
                                                   std::function<void(const QString&, const QVariant&)> slot) {
    Q_ASSERT(owner && "subscribe_pattern requires a non-null owner");
    QStringList cold_start_topics;
    {
        QMutexLocker lock(&mutex_);
        Subscription sub;
        sub.owner = owner;
        sub.pattern_slot = slot;
        sub.is_pattern = true;
        pattern_subscriptions_[pattern].append(std::move(sub));
        owner_patterns_[owner].insert(pattern);

        // Cold-start parity with subscribe(): for every already-known topic
        // that matches this pattern and has no fresh cached value, queue a
        // forced refresh. Pattern-only subscribers (e.g. AgentErrorsWidget
        // listening to `agent:error:*`) otherwise have to wait for TTL
        // expiry + a scheduler tick before seeing anything.
        const qint64 t = now_ms();
        for (auto it = topics_.begin(); it != topics_.end(); ++it) {
            if (!pattern_matches(pattern, it.key()))
                continue;
            if (it->policy.push_only)
                continue;
            if (it->in_flight)
                continue;
            const bool have_fresh =
                it->value.isValid() && it->last_publish_ms > 0 && (t - it->last_publish_ms) < it->policy.ttl_ms;
            if (!have_fresh)
                cold_start_topics.append(it.key());
        }
    }
    auto conn = connect(
        owner, &QObject::destroyed, this, [this, owner](QObject*) { on_owner_destroyed(owner); }, Qt::QueuedConnection);
    if (!cold_start_topics.isEmpty())
        request_impl(cold_start_topics, /*force=*/true, /*waiting=*/false);
    return conn;
}

void DataHub::unsubscribe(QObject* owner) {
    remove_owner(owner, /*by_address=*/true);
}

void DataHub::unsubscribe(QObject* owner, const QString& topic) {
    QMutexLocker lock(&mutex_);
    auto sub_it = subscriptions_.find(topic);
    if (sub_it == subscriptions_.end())
        return;
    auto& vec = sub_it.value();
    vec.erase(
        std::remove_if(vec.begin(), vec.end(), [owner](const Subscription& s) { return dead_or_owned_by(s, owner); }),
        vec.end());
    if (vec.isEmpty()) {
        subscriptions_.erase(sub_it);
        if (auto ts_it = topics_.find(topic); ts_it != topics_.end() && ts_it->policy.drop_on_idle) {
            topics_.erase(ts_it);
        }
        emit topic_idle(topic);
    }
    if (auto it = owner_topics_.find(owner); it != owner_topics_.end()) {
        it.value().remove(topic);
        if (it.value().isEmpty())
            owner_topics_.erase(it);
    }
}

// ── Publishing ─────────────────────────────────────────────────────────────

void DataHub::emit_to_subscribers(const QString& topic, const QVariant& value, bool only_unprimed) {
    // Snapshot slots under the lock, invoke without.
    QVector<std::function<void(const QVariant&)>> direct_slots;
    QVector<std::function<void(const QString&, const QVariant&)>> pattern_slots;
    {
        QMutexLocker lock(&mutex_);
        if (auto it = subscriptions_.find(topic); it != subscriptions_.end()) {
            for (auto& s : it.value()) {
                if (!s.owner || (only_unprimed && s.primed))
                    continue;
                s.primed = true;
                direct_slots.append(s.slot);
            }
        }
        if (only_unprimed) {
            lock.unlock();
            for (const auto& s : direct_slots)
                s(value);
            return; // a value they already have: no pattern fan-out, no topic_updated
        }
        for (auto it = pattern_subscriptions_.begin(); it != pattern_subscriptions_.end(); ++it) {
            if (!pattern_matches(it.key(), topic))
                continue;
            for (const auto& s : it.value())
                if (s.owner)
                    pattern_slots.append(s.pattern_slot);
        }
    }
    for (const auto& s : direct_slots)
        s(value);
    for (const auto& s : pattern_slots)
        s(topic, value);
    emit topic_updated(topic, value);
}

void DataHub::do_publish(const QString& topic, const QVariant& value, std::chrono::milliseconds ttl_override,
                         bool live) {
    int coalesce_ms = 0;
    bool defer = false;
    bool unchanged = false;
    StateTransition pending_state;
    {
        QMutexLocker lock(&mutex_);
        auto& st = state_for(topic);
        // No-change dirty check: when the new value is identical to the last
        // published one, still record the publish (so freshness/state stay
        // correct — a topic that keeps re-publishing the same value is FRESH,
        // not stale) but skip the subscriber fan-out below. Re-delivering an
        // identical value only triggers identical re-renders; skipping kills
        // the per-tick rebuild storm for flat/illiquid topics. Only skips on a
        // certain-equal QVariant comparison — types without operator== compare
        // unequal, so they simply never skip (safe, just not optimized).
        unchanged = st.total_publishes > 0 && value == st.value;
        if (live && st.total_publishes == 0)
            return; // a live refinement needs a polled value to refine
        st.value = value;
        st.total_publishes += 1;
        if (!live) {
            // A live refinement (publish_live) leaves freshness and the in-flight
            // refresh alone: the scheduler's poll cadence is unchanged by ticks.
            st.last_publish_ms = now_ms();
            st.in_flight = false;
            st.last_error.clear(); // successful publish clears any stored error
            st.consecutive_errors = 0;
            st.retry_after_ms = 0;
        }
        if (ttl_override.count() > 0) {
            st.policy.ttl_ms = static_cast<int>(ttl_override.count());
        }
        if (!unchanged) {
            coalesce_ms = st.policy.coalesce_within_ms;
            if (coalesce_ms > 0) {
                st.coalesce_latest = value;
                if (!st.coalesce_pending) {
                    st.coalesce_pending = true;
                    defer = true; // we must arm the timer outside the lock
                }
                // else: a timer is already armed; it will pick up the new latest value
            }
        }
        pending_state = record_state_transition_locked(st);
    }
    if (pending_state.changed)
        emit topic_state_changed(topic, pending_state.to);
    if (unchanged) {
        // Freshness recorded above; subscribers that show this value need no
        // fan-out — one that joined while it was stale is still waiting for it.
        emit_to_subscribers(topic, value, /*only_unprimed=*/true);
        return;
    }
    if (coalesce_ms > 0) {
        if (defer) {
            // Arm a one-shot timer. Runs on hub thread (we're already there
            // inside do_publish, but be explicit for callers who invoke via
            // QueuedConnection).
            QTimer::singleShot(coalesce_ms, this, [this, topic]() { do_coalesced_flush(topic); });
        }
        // Fan-out is deferred until the timer fires.
        return;
    }
    emit_to_subscribers(topic, value);
}

void DataHub::do_coalesced_flush(const QString& topic) {
    QVariant value;
    {
        QMutexLocker lock(&mutex_);
        auto it = topics_.find(topic);
        if (it == topics_.end() || !it->coalesce_pending)
            return;
        value = it->coalesce_latest;
        it->coalesce_pending = false;
        it->coalesce_latest.clear();
    }
    emit_to_subscribers(topic, value);
}

void DataHub::publish(const QString& topic, const QVariant& value) {
    if (QThread::currentThread() != this->thread()) {
        QMetaObject::invokeMethod(
            this, [this, topic, value]() { do_publish(topic, value, std::chrono::milliseconds(0)); },
            Qt::QueuedConnection);
        return;
    }
    do_publish(topic, value, std::chrono::milliseconds(0));
}

void DataHub::publish_live(const QString& topic, const QVariant& value) {
    if (QThread::currentThread() != this->thread()) {
        QMetaObject::invokeMethod(
            this, [this, topic, value]() { do_publish(topic, value, std::chrono::milliseconds(0), true); },
            Qt::QueuedConnection);
        return;
    }
    do_publish(topic, value, std::chrono::milliseconds(0), true);
}

void DataHub::publish(const QString& topic, const QVariant& value, std::chrono::milliseconds ttl) {
    if (QThread::currentThread() != this->thread()) {
        QMetaObject::invokeMethod(
            this, [this, topic, value, ttl]() { do_publish(topic, value, ttl); }, Qt::QueuedConnection);
        return;
    }
    do_publish(topic, value, ttl);
}

QMetaObject::Connection DataHub::subscribe_errors(QObject* owner, const QString& topic,
                                                  std::function<void(const QString&)> slot) {
    Q_ASSERT(owner && "subscribe_errors requires a non-null owner");
    bool replay = false;
    {
        QMutexLocker lock(&mutex_);
        ErrorSub e;
        e.owner = owner;
        e.single_slot = std::move(slot);
        e.is_pattern = false;
        error_subscriptions_[topic].append(std::move(e));
        error_owner_topics_[owner].insert(topic);
        if (auto it = topics_.constFind(topic);
            it != topics_.constEnd() && now_ms() < it->retry_after_ms && !it->last_error.isEmpty())
            replay = true;
    }
    if (replay) {
        // Subscribing while the topic backs off: no ask answers it until the
        // backoff ends, so it is told the failure now (queued: after this call
        // returns) — if, by then, it still follows the topic and it still fails.
        QPointer<QObject> who(owner);
        QMetaObject::invokeMethod(
            this,
            [this, who, topic]() {
                if (!who)
                    return;
                std::function<void(const QString&)> slot;
                QString error;
                {
                    QMutexLocker lock(&mutex_);
                    const auto st = topics_.constFind(topic);
                    if (st == topics_.constEnd() || now_ms() >= st->retry_after_ms || st->last_error.isEmpty())
                        return;
                    error = st->last_error;
                    if (auto subs = error_subscriptions_.constFind(topic); subs != error_subscriptions_.constEnd())
                        for (const auto& e : subs.value())
                            if (e.owner == who)
                                slot = e.single_slot; // the newest, if subscribed twice
                }
                if (slot)
                    slot(error);
            },
            Qt::QueuedConnection);
    }
    return connect(owner, &QObject::destroyed, this, &DataHub::on_owner_destroyed,
                   Qt::ConnectionType(Qt::QueuedConnection | Qt::UniqueConnection));
}

QMetaObject::Connection DataHub::subscribe_pattern_errors(QObject* owner, const QString& pattern,
                                                          std::function<void(const QString&, const QString&)> slot) {
    Q_ASSERT(owner && "subscribe_pattern_errors requires a non-null owner");
    {
        QMutexLocker lock(&mutex_);
        ErrorSub e;
        e.owner = owner;
        e.pattern_slot = std::move(slot);
        e.is_pattern = true;
        error_pattern_subscriptions_[pattern].append(std::move(e));
        error_owner_patterns_[owner].insert(pattern);
    }
    return connect(owner, &QObject::destroyed, this, &DataHub::on_owner_destroyed,
                   Qt::ConnectionType(Qt::QueuedConnection | Qt::UniqueConnection));
}

void DataHub::unsubscribe_errors(QObject* owner, const QString& topic) {
    QMutexLocker lock(&mutex_);
    if (auto it = error_subscriptions_.find(topic); it != error_subscriptions_.end()) {
        auto& vec = it.value();
        vec.erase(
            std::remove_if(vec.begin(), vec.end(), [owner](const ErrorSub& e) { return dead_or_owned_by(e, owner); }),
            vec.end());
        if (vec.isEmpty())
            error_subscriptions_.erase(it);
    }
    if (auto it = error_owner_topics_.find(owner); it != error_owner_topics_.end()) {
        it.value().remove(topic);
        if (it.value().isEmpty())
            error_owner_topics_.erase(it);
    }
}

namespace {
/// The cadence a topic is asked at when healthy (min_interval, at least its
/// TTL up to 30 s, at least 1 s) — the floor of every wait after a failure.
qint64 healthy_cadence_ms(const TopicPolicy& p) {
    return std::max<qint64>({1'000, p.min_interval_ms, std::min(p.ttl_ms, 30'000)});
}
} // namespace

void DataHub::TopicState::note_failure(qint64 now) {
    consecutive_errors += 1;
    const qint64 base = healthy_cadence_ms(policy);
    const qint64 cap = std::max<qint64>(base, 5 * 60'000);
    retry_after_ms = now + std::min(cap, base << std::clamp(consecutive_errors - 1, 0, 10));
}

void DataHub::publish_error(const QString& topic, const QString& error) {
    if (QThread::currentThread() != this->thread()) {
        QMetaObject::invokeMethod(this, [this, topic, error]() { publish_error(topic, error); }, Qt::QueuedConnection);
        return;
    }
    StateTransition pending_state;
    // Snapshot per-topic and pattern error subscribers under the lock so we
    // invoke their slots outside it (same pattern as emit_to_subscribers).
    struct PendingErr {
        QPointer<QObject> owner;
        std::function<void(const QString&)> single_slot;
        std::function<void(const QString&, const QString&)> pattern_slot;
        bool is_pattern = false;
    };
    QVector<PendingErr> error_targets;
    {
        QMutexLocker lock(&mutex_);
        auto& st = state_for(topic);
        const bool answers_a_refresh = st.in_flight;
        st.in_flight = false;
        st.last_error = error;
        st.last_error_ms = now_ms();
        st.total_errors += 1;
        // One failure per refresh: a late error after the refresh already
        // timed out (counted then) does not double the wait again.
        if (answers_a_refresh || st.last_error_ms >= st.retry_after_ms)
            st.note_failure(st.last_error_ms);
        pending_state = record_state_transition_locked(st);

        if (auto it = error_subscriptions_.find(topic); it != error_subscriptions_.end()) {
            for (const auto& e : it.value())
                if (e.owner)
                    error_targets.append({e.owner, e.single_slot, {}, false});
        }
        for (auto it = error_pattern_subscriptions_.begin(); it != error_pattern_subscriptions_.end(); ++it) {
            if (!pattern_matches(it.key(), topic))
                continue;
            for (const auto& e : it.value())
                if (e.owner)
                    error_targets.append({e.owner, {}, e.pattern_slot, true});
        }
    }
    for (const auto& t : error_targets) {
        if (!t.owner)
            continue;
        if (t.is_pattern)
            t.pattern_slot(topic, error);
        else
            t.single_slot(error);
    }

    LOG_WARN("DataHub", QString("publish_error topic='%1' error='%2'").arg(topic).arg(error.left(200)));
    emit topic_error(topic, error);
    if (pending_state.changed)
        emit topic_state_changed(topic, pending_state.to);
}

// ── Producer registration ──────────────────────────────────────────────────

void DataHub::register_producer(Producer* producer) {
    Q_ASSERT(producer);
    QMutexLocker lock(&mutex_);
    if (!producers_.contains(producer)) {
        producers_.append(producer);
        rebuild_pattern_index();
    }
}

void DataHub::unregister_producer(Producer* producer) {
    QMutexLocker lock(&mutex_);
    producers_.removeAll(producer);
    producer_last_refresh_ms_.remove(producer);
    rebuild_pattern_index();
    // Drop any pending coalesced refresh requests targeting this producer —
    // dispatching them after unregister would call refresh() on a dangling
    // pointer. The topics involved have their `in_flight` flag cleared so
    // the next find_producer() on the scheduler pass routes them to a new
    // owner (if one registers) or leaves them alone.
    if (auto it = coalesce_pending_.find(producer); it != coalesce_pending_.end()) {
        for (const QString& topic : it.value()) {
            if (auto ts_it = topics_.find(topic); ts_it != topics_.end())
                ts_it->in_flight = false;
        }
        coalesce_pending_.erase(it);
    }
}

void DataHub::set_policy(const QString& topic, const TopicPolicy& policy) {
    QMutexLocker lock(&mutex_);
    auto& st = state_for(topic);
    st.policy = policy;
    st.policy_explicit = true;
}

void DataHub::set_policy_pattern(const QString& pattern, const TopicPolicy& policy) {
    QMutexLocker lock(&mutex_);
    pattern_policies_.append({pattern, policy});
    // Apply retroactively to any already-known topics whose state has no
    // explicit policy yet.
    for (auto it = topics_.begin(); it != topics_.end(); ++it) {
        if (!it->policy_explicit && pattern_matches(pattern, it.key()))
            it->policy = policy;
    }
}

int DataHub::clear_policy_pattern(const QString& pattern) {
    QMutexLocker lock(&mutex_);
    int removed = 0;
    for (auto it = pattern_policies_.begin(); it != pattern_policies_.end();) {
        if (it->first == pattern) {
            it = pattern_policies_.erase(it);
            ++removed;
        } else {
            ++it;
        }
    }
    return removed;
}

// ── Pull-through ───────────────────────────────────────────────────────────

QVariant DataHub::peek(const QString& topic) const {
    QMutexLocker lock(&mutex_);
    auto it = topics_.find(topic);
    if (it == topics_.end() || !it->value.isValid())
        return {};
    // Push-only topics don't age — always return last published value.
    if (it->policy.push_only)
        return it->value;
    if (it->last_publish_ms <= 0)
        return {};
    if ((now_ms() - it->last_publish_ms) >= it->policy.ttl_ms)
        return {}; // stale
    return it->value;
}

QVariant DataHub::peek_raw(const QString& topic) const {
    QMutexLocker lock(&mutex_);
    auto it = topics_.find(topic);
    return it == topics_.end() ? QVariant{} : it->value;
}

void DataHub::request(const QString& topic, bool force) {
    request_impl(QStringList{topic}, force, force);
}

void DataHub::request(const QStringList& topics, bool force) {
    request_impl(topics, force, force);
}

void DataHub::request_impl(const QStringList& topics, bool force, bool waiting) {
    // Apply gates under the lock, then buffer into coalesce_pending_. The
    // coalesce timer (kCoalesceWindowMs) merges bursts of request() calls —
    // e.g., dashboard + markets subscribing simultaneously — into one
    // producer->refresh() per producer.
    //
    // Gates applied here (same as before — gating is at buffer time, not
    // flush time, because in_flight/min_interval reflect intent to fetch):
    //   - in_flight: always skip; the producer is already working.
    //   - min_interval_ms: skipped when `force=true` (user-driven refresh).
    //   - max_requests_per_sec: always honoured — force doesn't open the
    //     rate-limit floodgate.
    int accepted = 0;
    bool need_arm = false;
    QStringList orphan_topics;
    // Collected under the lock, emitted after release. Each pair is a topic
    // whose computed SubscriptionState actually changed in this call.
    QVector<QPair<QString, SubscriptionState>> state_emits;
    {
        QMutexLocker lock(&mutex_);
        const qint64 t = now_ms();
        // The rate limit is one gate per call and producer: the first topic
        // that passes it opens it for the rest of this list (one refresh),
        // instead of the first topic closing it on all the others.
        QHash<Producer*, bool> gate;
        for (const auto& topic : topics) {
            if (waiting) {
                // The caller waits for this refresh: its answer reaches every
                // current subscriber, even repeating the value they hold.
                if (auto it = subscriptions_.find(topic); it != subscriptions_.end())
                    for (auto& s : it.value())
                        s.primed = false;
            }
            auto& st = state_for(topic);
            if (st.in_flight)
                continue;
            if (!force && st.policy.min_interval_ms > 0 && st.last_refresh_request_ms > 0 &&
                (t - st.last_refresh_request_ms) < st.policy.min_interval_ms) {
                continue;
            }
            // Failing: wait out the backoff — a screen shown again or a cold
            // start must not re-ask a refusal. Only the user's own retry goes
            // now. A forced ask is owed: sent when the backoff ends.
            if (t < st.retry_after_ms && !UserRetry::active()) {
                if (force)
                    st.force_pending = true;
                continue;
            }
            Producer* p = find_producer(topic);
            if (!p) {
                orphan_topics.append(topic);
                continue;
            }
            auto g = gate.find(p);
            if (g == gate.end()) {
                bool open = true;
                const int rps = p->max_requests_per_sec();
                if (rps > 0) {
                    const qint64 last = producer_last_refresh_ms_.value(p, 0);
                    const qint64 min_gap = 1000 / std::max(1, rps);
                    open = !(last > 0 && (t - last) < min_gap);
                }
                g = gate.insert(p, open);
            }
            if (!g.value()) {
                // Turned away by the rate limit: a forced ask is still owed its
                // refresh — the next scheduler pass sends it, TTL or not.
                if (force)
                    st.force_pending = true;
                continue;
            }
            st.in_flight = true;
            st.force_pending = false;
            st.last_refresh_request_ms = t;
            producer_last_refresh_ms_[p] = t;
            // Buffer instead of dispatching — duplicate topics within the
            // window are naturally prevented by the in_flight gate above.
            coalesce_pending_[p].append(topic);
            ++accepted;
            // Transition: depending on whether we had a prior value the
            // topic moves to Loading (no value yet) or Refreshing
            // (stale-while-revalidate).
            auto tr = record_state_transition_locked(st);
            if (tr.changed)
                state_emits.append({topic, tr.to});
        }
        need_arm = accepted > 0;
    }

    for (const auto& [topic, state] : state_emits)
        emit topic_state_changed(topic, state);

    if (!orphan_topics.isEmpty()) {
        // Topic requested by a consumer but no producer claims a matching
        // pattern. This is almost always a typo in the topic string or a
        // missing ensure_registered_with_hub() call — log once per request
        // so the miss surfaces during development.
        LOG_WARN("DataHub", QString("request(): %1 topic(s) have no producer — likely unregistered "
                                    "service or typo. First few: %2")
                                .arg(orphan_topics.size())
                                .arg(orphan_topics.mid(0, 3).join(QStringLiteral(", "))));
    }
    if (need_arm) {
        // The coalesce timer lives on the hub thread; arming from another
        // thread requires a queued call. isSingleShot + not-active means
        // restart resets the window, which is the behaviour we want: a
        // second request() inside the window extends coalescing, it
        // doesn't flush early.
        QMetaObject::invokeMethod(
            this,
            [this]() {
                if (!coalesce_timer_.isActive())
                    coalesce_timer_.start();
            },
            Qt::QueuedConnection);
    }
}

void DataHub::flush_coalesced_requests() {
    QHash<Producer*, QStringList> work;
    {
        QMutexLocker lock(&mutex_);
        work.swap(coalesce_pending_);
    }
    if (work.isEmpty())
        return;

    int total = 0;
    for (auto it = work.begin(); it != work.end(); ++it) {
        total += it.value().size();
        LOG_DEBUG("DataHub", QString("coalesce flush: producer=%1 topics=%2")
                                 .arg(reinterpret_cast<quintptr>(it.key()), 0, 16)
                                 .arg(it.value().size()));
        it.key()->refresh(it.value());
    }
    if (total > 0) {
        LOG_DEBUG("DataHub", QString("coalesce flushed %1 topics across %2 producers").arg(total).arg(work.size()));
    }
}

// ── Scheduler ──────────────────────────────────────────────────────────────

void DataHub::scheduler_body() {
    // One pass: collect refresh work per producer, respecting TTL, min
    // interval, in-flight, and per-producer rate limits.
    QHash<Producer*, QStringList> work;
    QStringList timed_out_topics;
    {
        QMutexLocker lock(&mutex_);
        const qint64 t = now_ms();

        // Periodically evict stale, unsubscribed topics so dynamic-name
        // producers (agent runs, per-request topics) can't grow topics_
        // unboundedly across a long session. Cheap: runs once a minute.
        if (last_sweep_ms_ == 0 || (t - last_sweep_ms_) >= kSweepIntervalMs) {
            last_sweep_ms_ = t;
            sweep_stale_topics_locked();
        }

        // Pre-pass: clear `in_flight` on topics whose producer missed the
        // refresh_timeout_ms window. Without this a crashed / hung producer
        // pins the topic forever and subscribers never see fresh data.
        for (auto it = topics_.begin(); it != topics_.end(); ++it) {
            if (!it->in_flight)
                continue;
            if (it->policy.refresh_timeout_ms <= 0)
                continue;
            if (it->last_refresh_request_ms <= 0)
                continue;
            if ((t - it->last_refresh_request_ms) >= it->policy.refresh_timeout_ms) {
                it->in_flight = false;
                it->note_failure(t); // no answer is a failure too: back off, don't re-ask every timeout
                timed_out_topics.append(it.key());
            }
        }

        // Drop empty subscription buckets left behind by unsubscribe churn.
        // The scheduler would otherwise skip them forever while still paying
        // the hash iteration cost on every tick.
        for (auto it = subscriptions_.begin(); it != subscriptions_.end();) {
            if (it.value().isEmpty())
                it = subscriptions_.erase(it);
            else
                ++it;
        }

        // Two-pass scheduling: collect ALL due topics per producer first, then
        // apply the per-producer rate limit once per producer. The old per-topic
        // check updated producer_last_refresh_ms_ on the first matching topic
        // (e.g. a sparkline), causing the rate limit to immediately gate every
        // subsequent topic for the same producer (e.g. all quote subscriptions).
        // This meant PerformanceWidget indices were starved as long as sparklines
        // fired on every tick.
        // Two-pass scheduling: collect ALL due topics per producer first, then
        // apply the per-producer rate limit once per producer. The old per-topic
        // check updated producer_last_refresh_ms_ on the first matching topic
        // (e.g. a sparkline), causing the rate limit to immediately gate every
        // subsequent topic for the same producer (e.g. all quote subscriptions).
        // This meant PerformanceWidget indices were starved as long as sparklines
        // fired on every tick.
        //
        // Store TopicState pointers alongside each topic so the second pass can
        // mark in_flight/last_refresh_request_ms without a second state_for()
        // lookup (which would be redundant and could re-insert into topics_).
        struct Candidate {
            QString topic;
            TopicState* st;
        };
        QHash<Producer*, QVector<Candidate>> candidates;
        for (auto it = subscriptions_.begin(); it != subscriptions_.end(); ++it) {
            const QString& topic = it.key();
            if (it.value().isEmpty())
                continue;

            TopicState& st = state_for(topic);
            if (st.policy.push_only)
                continue;
            if (st.in_flight)
                continue;

            const bool have_value = st.value.isValid() && st.last_publish_ms > 0;
            const bool ttl_expired = !have_value || (t - st.last_publish_ms) >= st.policy.ttl_ms;
            const bool min_interval_ok = (t - st.last_refresh_request_ms) >= st.policy.min_interval_ms;
            if (!st.force_pending && (!ttl_expired || !min_interval_ok)) // a turned-away forced ask goes now
                continue;
            if (t < st.retry_after_ms) // failing: the backoff decides, owed asks included
                continue;

            Producer* p = find_producer(topic);
            if (!p)
                continue;

            candidates[p].append({topic, &st});
        }

        // Second pass: rate-check once per producer, then mark all its topics.
        // Reuse the TopicState pointers gathered above — no second hash lookup.
        for (auto cit = candidates.begin(); cit != candidates.end(); ++cit) {
            Producer* p = cit.key();
            const int rps = p->max_requests_per_sec();
            if (rps > 0) {
                const qint64 last = producer_last_refresh_ms_.value(p, 0);
                const qint64 min_gap = 1000 / std::max(1, rps);
                if (last > 0 && (t - last) < min_gap)
                    continue;
            }
            producer_last_refresh_ms_[p] = t;
            for (auto& c : cit.value()) {
                c.st->in_flight = true;
                c.st->force_pending = false;
                c.st->last_refresh_request_ms = t;
                work[p].append(c.topic);
            }
        }
    }

    for (const QString& topic : timed_out_topics) {
        LOG_WARN("DataHub", QString("Producer refresh timed out for topic '%1' — clearing in_flight. "
                                    "The producer failed to publish() or publish_error() within "
                                    "refresh_timeout_ms; hub will retry on the next scheduler pass.")
                                .arg(topic));
        emit topic_error(topic, QStringLiteral("refresh_timeout"));
    }

    for (auto it = work.begin(); it != work.end(); ++it) {
        LOG_DEBUG("DataHub", QString("refresh(): producer=%1 topics=%2")
                                 .arg(reinterpret_cast<quintptr>(it.key()), 0, 16)
                                 .arg(it.value().join(QLatin1Char(','))));
        it.key()->refresh(it.value());
    }
}

void DataHub::tick_scheduler() {
    scheduler_body();
}

void DataHub::retire_topic(const QString& topic) {
    QMutexLocker lock(&mutex_);
    topics_.remove(topic);
}

SubscriptionState DataHub::compute_state(const TopicState& st) {
    // Error wins over everything else — if there's an outstanding error
    // we want widgets to render an error chip even while a retry is in
    // flight. Errors are cleared on successful publish (see do_publish),
    // so the Error state naturally clears once data flows again.
    if (!st.last_error.isEmpty())
        return SubscriptionState::Error;
    const bool has_value = st.total_publishes > 0;
    if (st.in_flight)
        return has_value ? SubscriptionState::Refreshing : SubscriptionState::Loading;
    return has_value ? SubscriptionState::Fresh : SubscriptionState::Empty;
}

DataHub::StateTransition DataHub::record_state_transition_locked(TopicState& st) {
    const SubscriptionState now_state = compute_state(st);
    if (now_state == st.last_emitted_state)
        return {};
    st.last_emitted_state = now_state;
    return {true, now_state};
}

SubscriptionState DataHub::subscription_state(const QString& topic) const {
    QMutexLocker lock(const_cast<QMutex*>(&mutex_));
    auto it = topics_.constFind(topic);
    if (it == topics_.constEnd())
        return SubscriptionState::Empty;
    return compute_state(*it);
}

void DataHub::sweep_stale_topics_locked() {
    // Caller (scheduler_body) holds mutex_. Walk the topic map once and
    // collect entries that are:
    //   * not in_flight (don't pull a topic out from under a pending fetch)
    //   * not coalesce_pending (likewise — a deferred publish is queued)
    //   * not push_only (push producers may publish at unpredictable
    //     intervals; we can't reason about staleness from the last publish)
    //   * idle past kStaleTopicTtlMs since last publish
    //   * have no current subscribers (concrete or matching pattern)
    //
    // Pattern matching is O(N_patterns) per topic; N_patterns is small in
    // practice (single digits) so the sweep is bounded even with hundreds
    // of topics.
    const qint64 t = now_ms();
    QStringList evict;
    for (auto it = topics_.cbegin(); it != topics_.cend(); ++it) {
        const TopicState& st = it.value();
        if (st.in_flight)
            continue;
        if (st.coalesce_pending)
            continue;
        if (st.policy.push_only)
            continue;
        if (st.last_publish_ms == 0)
            continue; // never published — leave alone
        if ((t - st.last_publish_ms) < kStaleTopicTtlMs)
            continue;
        if (t < st.retry_after_ms)
            continue; // still backing off: evicting would forget the failures

        // Concrete subscribers?
        if (auto sub_it = subscriptions_.constFind(it.key());
            sub_it != subscriptions_.cend() && !sub_it.value().isEmpty())
            continue;

        // Pattern subscribers whose pattern matches?
        bool pattern_hit = false;
        for (auto pit = pattern_subscriptions_.cbegin(); pit != pattern_subscriptions_.cend(); ++pit) {
            if (pit.value().isEmpty())
                continue;
            if (pattern_matches(pit.key(), it.key())) {
                pattern_hit = true;
                break;
            }
        }
        if (pattern_hit)
            continue;

        evict.append(it.key());
    }
    if (!evict.isEmpty()) {
        for (const auto& k : evict)
            topics_.remove(k);
        LOG_DEBUG("DataHub", QString("Swept %1 stale topic(s)").arg(evict.size()));
    }
}

// ── Stats ──────────────────────────────────────────────────────────────────

QVector<TopicStats> DataHub::stats() const {
    QMutexLocker lock(&mutex_);
    QVector<TopicStats> out;
    out.reserve(topics_.size());
    for (auto it = topics_.begin(); it != topics_.end(); ++it) {
        TopicStats s;
        s.topic = it.key();
        s.last_publish_ms = it->last_publish_ms;
        s.last_refresh_request_ms = it->last_refresh_request_ms;
        s.last_error_ms = it->last_error_ms;
        s.total_publishes = it->total_publishes;
        s.total_errors = it->total_errors;
        s.in_flight = it->in_flight;
        s.push_only = it->policy.push_only;
        s.last_error = it->last_error;
        // Count live owners only. on_owner_destroyed() is queued, so between
        // a widget's destruction and that call landing the bucket still holds
        // its entry — reporting it would overstate who is actually listening.
        // subscribers() already filters the same way.
        if (auto sub_it = subscriptions_.find(it.key()); sub_it != subscriptions_.end()) {
            s.subscriber_count =
                static_cast<int>(std::count_if(sub_it.value().begin(), sub_it.value().end(),
                                               [](const Subscription& sub) { return !sub.owner.isNull(); }));
        }
        out.append(std::move(s));
    }
    std::sort(out.begin(), out.end(), [](const TopicStats& a, const TopicStats& b) { return a.topic < b.topic; });
    return out;
}

QList<QObject*> DataHub::subscribers(const QString& topic) const {
    QMutexLocker lock(&mutex_);
    QList<QObject*> out;
    auto it = subscriptions_.find(topic);
    if (it == subscriptions_.end())
        return out;
    out.reserve(it.value().size());
    for (const auto& s : it.value()) {
        if (s.owner)
            out.append(s.owner.data());
    }
    return out;
}

} // namespace finterm::datahub
