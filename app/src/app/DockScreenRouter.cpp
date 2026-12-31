#include "app/DockScreenRouter.h"

#include "auth/InactivityGuard.h"
#include "core/components/PopularityTracker.h"
#include "core/logging/Logger.h"
#include "core/session/ScreenStateManager.h"
#include "core/session/SessionManager.h"
#include "core/symbol/IGroupLinked.h"
#include "core/symbol/SymbolContext.h"
#include "core/symbol/SymbolGroupRegistry.h"
#include "core/symbol/SymbolRef.h"
#include "screens/IStatefulScreen.h"
#include "screens/ai_quant_lab/AIQuantLabScreen.h"
#include "screens/algo_trading/AlgoTradingScreen.h"
#include "screens/markets/MarketsScreen.h"
#include "screens/news/NewsScreen.h"
#include "ui/widgets/GroupBadge.h"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QEvent>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QSplitter>
#include <QTimer>
#include <QVBoxLayout>

#include <DockAreaWidget.h>
#include <DockManager.h>
#include <DockWidget.h>
#include <DockWidgetTab.h>
#include <algorithm>
#include <cstdlib>
#include <functional>

namespace finterm {

QString DockScreenRouter::title_for_id(const QString& id) {
    static const QHash<QString, QString> titles = {
        {"dashboard", "Dashboard"},
        {"markets", "Markets"},
        {"crypto_trading", "Crypto Trading"},
        {"equity_trading", "Equity Trading"},
        {"algo_trading", "Strategy"},
        {"portfolio", "Portfolio"},
        {"watchlist", "Watchlist"},
        {"news", "News"},
        {"equity_research", "Equity Research"},
        // Legacy ids from saved layouts: the factories redirect them to live
        // screens (MainWindow), so the tab must carry the live screen's name —
        // a raw "ai_chat" caption over an Agent Studio reads as a bug.
        {"ai_chat", "Agent Studio"},
        {"fingpt", "Equity Research"},
        {"economics", "Economics"},
        {"dbnomics", "DBnomics"},
        {"akshare", "AkShare Data"},
        {"asia_markets", "Asia Markets"},
        {"geopolitics", "Geopolitics"},
        {"gov_data", "Gov Data"},
        {"maritime", "Maritime"},
        {"polymarket", "Prediction Markets"},
        {"relationship_map", "Relationship Map"},
        {"derivatives", "Derivatives"},
        {"alt_investments", "Alt Investments"},
        {"pre_ipo", "PRIVATE MARKET"},
        {"ownership", "Insider"},
        {"screener", "Screener"},
        {"ma_analytics", "M&A Analytics"},
        {"surface_analytics", "Surface Analytics"},
        {"ai_quant_lab", "Quant Lab"},
        {"alpha_arena", "Alpha Arena"},
        {"agent_config", "Agent Config"},
        {"mcp_servers", "MCP Servers"},
        {"node_editor", "Node Editor"},
        {"code_editor", "Code Editor"},
        {"excel", "Excel"},
        {"report_builder", "Report Builder"},
        {"trade_viz", "Trade Viz"},
        {"data_sources", "Data Sources"},
        {"data_mapping", "Data Mapping"},
        {"file_manager", "File Manager"},
        {"notes", "Notes"},
        {"docs", "Docs"},
        {"knowledge", "Knowledge"},
        {"about", "About"},
        {"profile", "Profile"},
        {"settings", "Settings"},
        {"contact", "Contact"},
        {"terms", "Terms"},
        {"privacy", "Privacy"},
        {"trademarks", "Trademarks"},
        {"help", "Help"},
    };
    return titles.value(id, id);
}

DockScreenRouter::DockScreenRouter(ads::CDockManager* manager, QObject* parent) : QObject(parent), manager_(manager) {
    // Route SymbolContext broadcasts to the matching IGroupLinked screens.
    // One central listener per router — cheaper and easier to reason about
    // than per-screen connections, and it gives us a single filter point
    // for source-suppression (skip re-delivery to the publisher).
    connect(&SymbolContext::instance(), &SymbolContext::group_symbol_changed, this,
            &DockScreenRouter::on_group_symbol_changed_external);

    // Clicking a panel or a dock tab changes the screen in front without any
    // navigate(); follow it so the nav highlight and current_id_ stay true.
    // Deferred: during navigate()/split the focus passes through intermediate
    // widgets — read it once the operation has settled.
    connect(manager_, &ads::CDockManager::focusedDockWidgetChanged, this, [this](ads::CDockWidget*, ads::CDockWidget*) {
        QTimer::singleShot(0, this, [this]() { sync_current_from_view(); });
    });
}

void DockScreenRouter::sync_current_from_view() {
    if (!manager_)
        return;
    // The focused panel's AREA is where the user is; within it, the current
    // tab is what is shown. ADS keeps the last-focused widget as "focused"
    // after navigate() makes another tab of the same area current (it raises
    // without moving focus), so the focused widget alone can be a hidden tab.
    ads::CDockWidget* dw = manager_->focusedDockWidget();
    ads::CDockAreaWidget* area = (dw && !dw->isClosed()) ? dw->dockAreaWidget() : nullptr;
    if (!area) {
        const auto areas = manager_->openedDockAreas();
        if (!areas.isEmpty())
            area = areas.first();
    }
    dw = area ? area->currentDockWidget() : nullptr;
    if (!dw || dw->isClosed())
        return;
    const QString id = dw->objectName();
    if (id.isEmpty() || find_dock_widget(id) != dw)
        return;
    reassign_primary_if_closed();
    if (id == current_id_)
        return;
    current_id_ = id;
    SessionManager::instance().set_last_screen(id);
    emit screen_changed(id);
}

void DockScreenRouter::on_group_symbol_changed_external(SymbolGroup g, const SymbolRef& ref, QObject* source) {
    for (auto it = group_linked_.begin(); it != group_linked_.end(); ++it) {
        IGroupLinked* linked = it.value();
        if (!linked || linked->group() != g)
            continue;
        auto* as_obj = dynamic_cast<QObject*>(linked);
        if (as_obj && as_obj == source)
            continue; // skip feedback to the publisher
        linked->on_group_symbol_changed(ref);
    }
}

QWidget* DockScreenRouter::wrap_with_group_badge(const QString& id, QWidget* screen) {
    // The badge now lives inside the ADS tab title (next to close/float),
    // not inside the screen content area. Wrapping happens in
    // attach_group_badge_to_tab() after the CDockWidget is constructed —
    // this function is now a pass-through that just records the linked
    // pointer if the screen opts in. Existing call sites are unchanged.
    if (!screen)
        return screen;
    if (auto* linked = dynamic_cast<IGroupLinked*>(screen))
        group_linked_[id] = linked;
    attach_group_badge_to_tab(id, screen);
    return screen;
}

void DockScreenRouter::attach_group_badge_to_tab(const QString& id, QWidget* screen) {
    auto* dw = dock_widgets_.value(id, nullptr);
    if (!dw)
        return;
    auto* tab = dw->tabWidget();
    if (!tab)
        return;
    auto* layout = qobject_cast<QBoxLayout*>(tab->layout());
    if (!layout)
        return; // ADS layout not built yet — caller will retry on materialise

    // If a badge already exists (placeholder phase, or duplicate call), tear
    // it down so we can re-wire with the real screen's linked pointer. The
    // re-create is cheaper than juggling state in the existing widget.
    if (auto* existing = tab->findChild<ui::GroupBadge*>("dockTabBadge")) {
        layout->removeWidget(existing);
        existing->deleteLater();
    }

    auto* linked = dynamic_cast<IGroupLinked*>(screen);

    auto* badge = new ui::GroupBadge(tab);
    badge->setObjectName("dockTabBadge");
    badge->set_group_silent(linked ? linked->group() : SymbolGroup::None);
    if (!linked) {
        // Non-linked panel: still show the badge so the control is uniform,
        // but disable interaction — there is no IGroupLinked target.
        badge->setEnabled(false);
        badge->setToolTip(QStringLiteral("This panel doesn't support symbol groups"));
    }
    // Insert at index 0 — before the icon/title label.
    layout->insertWidget(0, badge);
    layout->insertSpacing(1, 6);

    if (!linked) {
        // No further wiring; the tab badge is decorative for this panel.
        group_badges_[id] = badge;
        return;
    }

    connect(badge, &ui::GroupBadge::group_change_requested, this, [linked, badge](SymbolGroup g) {
        linked->set_group(g);
        badge->set_group_silent(g);
        // If the new group already has an active symbol, push it
        // into the newly-linked screen immediately. Otherwise seed
        // the group from the screen's current symbol.
        const SymbolRef group_sym = SymbolContext::instance().group_symbol(g);
        if (group_sym.is_valid()) {
            linked->on_group_symbol_changed(group_sym);
        } else if (g != SymbolGroup::None) {
            const SymbolRef own = linked->current_symbol();
            if (own.is_valid())
                SymbolContext::instance().set_group_symbol(g, own, dynamic_cast<QObject*>(linked));
        }
    });

    group_badges_[id] = badge;
}

void DockScreenRouter::register_screen(const QString& id, QWidget* screen) {
    // Store the screen widget — the CDockWidget is only created on first navigate().
    // This prevents all eagerly registered screens from appearing at startup.
    screens_[id] = screen;
    factories_.remove(id);
}

void DockScreenRouter::register_factory(const QString& id, ScreenFactory factory) {
    // Within-session state preservation contract:
    //
    // The factory is invoked AT MOST ONCE per process lifetime — see
    // materialize_screen(), which calls it lazily on first navigate() then
    // erases the factory entry and stores the resulting widget in screens_[id].
    // Subsequent navigate(id) calls reuse the same widget instance.
    //
    // Consequence: any state held in screen member variables (selected ticker,
    // active tab, scroll position, table selection, etc.) persists across
    // click-away-and-back navigation automatically — no IStatefulScreen
    // implementation needed for that case. IStatefulScreen exists only for
    // cross-session persistence (i.e., across app restarts), via
    // ScreenStateManager save/restore in materialize_screen()'s tail.
    //
    // Screens that want refreshed real-time data on return should refresh in
    // showEvent() (preferred: refresh only what's time-sensitive — e.g. quotes
    // — not full re-fetch — info / financials / historical change slowly enough
    // that re-fetching them on every navigate is wasted bandwidth).
    factories_[id] = std::move(factory);
}

void DockScreenRouter::open_tab(const QString& id) {
    if (auth::InactivityGuard::instance().is_terminal_locked())
        return;
    // The tab the user is already on: its view stays as it is — panes beside
    // it (ER beside Portfolio) are part of it, and a click on its own tab is
    // "take me back to it", never "close what is beside it". Any other tab:
    // its own view, as it was left (navigate's snapshots).
    if (id == current_primary_id_ && is_open(id)) {
        PopularityTracker::instance().increment(id);
        raise(id);
        emit primary_changed(id);
        return;
    }
    navigate(id, true, /*with_view=*/true);
}

QString DockScreenRouter::host_of(const QString& id) {
    if (id == QLatin1String("futures"))
        return QStringLiteral("markets");
    if (id == QLatin1String("social"))
        return QStringLiteral("news");
    if (id == QLatin1String("backtesting"))
        return QStringLiteral("algo_trading");
    if (id == QLatin1String("quantlib"))
        return QStringLiteral("ai_quant_lab");
    return id;
}

void DockScreenRouter::show_page(const QString& id) {
    if (id == QLatin1String("futures"))
        screens::MarketsScreen::prepare_futures(); // MARKETS ▸ FUTURES
    else if (id == QLatin1String("social"))
        if (auto* news = qobject_cast<screens::NewsScreen*>(screens_.value(QStringLiteral("news"))))
            news->show_weekly_brief(); // NEWS ▸ What's On ▸ WEEKLY BRIEF
    if (id == QLatin1String("backtesting")) {
        materialize_screen(host_of(id));
        if (auto* strategy = qobject_cast<screens::AlgoTradingScreen*>(screens_.value(host_of(id))))
            strategy->show_page(QStringLiteral("backtest")); // STRATEGY ▸ BACKTEST
    } else if (id == QLatin1String("quantlib")) {
        materialize_screen(host_of(id));
        if (auto* lab = qobject_cast<screens::AIQuantLabScreen*>(screens_.value(host_of(id))))
            lab->show_pricing(); // QUANT LAB ▸ PRICING
    }
}

void DockScreenRouter::go_to(const QString& id) {
    if (auth::InactivityGuard::instance().is_terminal_locked())
        return;
    const QString host = host_of(id);
    if (is_open(host))
        raise(host);
    else
        open_tab(host);
    show_page(id);
}

void DockScreenRouter::reassign_primary_if_closed() {
    if (!manager_ || (!current_primary_id_.isEmpty() && is_open(current_primary_id_)))
        return;
    // The tab's own screen is gone (its ✕, a remove): the screen in front of
    // what is left is the tab now.
    ads::CDockWidget* front = nullptr;
    if (auto* f = manager_->focusedDockWidget(); f && !f->isClosed() && f->dockAreaWidget())
        front = f->dockAreaWidget()->currentDockWidget();
    if (!front)
        if (const auto areas = manager_->openedDockAreas(); !areas.isEmpty())
            front = areas.first()->currentDockWidget();
    if (front && !front->isClosed() && !front->objectName().isEmpty()) {
        // The old tab's view is what the user just took apart: not brought back.
        if (!current_primary_id_.isEmpty()) {
            layout_snapshots_.remove(current_primary_id_);
            store_tab_layout(current_primary_id_, {});
        }
        set_primary(front->objectName());
    }
}

void DockScreenRouter::navigate(const QString& id, bool exclusive, bool with_view) {
    // Hard refuse while the lock screen is showing — signals/timers/keyboard
    // shortcuts that would otherwise mutate panel state behind the PIN gate
    // must be no-ops. MainWindow also disables the dock_manager_ widget tree
    // for keyboard/focus safety; this check catches programmatic callers.
    if (auth::InactivityGuard::instance().is_terminal_locked()) {
        LOG_DEBUG("DockRouter", QString("navigate('%1') suppressed — terminal locked").arg(id));
        return;
    }

    // Pages that moved into another screen's tab (FUTURES → MARKETS, SOCIAL →
    // NEWS, BACKTESTING → STRATEGY, QUANTLIB → QUANT LAB): every route to the
    // old tab opens the host, then the page.
    if (const QString host = host_of(id); host != id) {
        if (with_view)
            open_tab(host); // the host's own view (kept as is when it is the tab)
        else
            navigate(host, exclusive);
        show_page(id);
        return;
    }

    LOG_INFO("DockRouter",
             QString(">>> navigate('%1', exclusive=%2) panel_count=%3").arg(id).arg(exclusive).arg(panel_count_));

    // Bump popularity so the Component Browser surfaces frequently-used
    // panels at the top. Safe for unknown ids — PopularityTracker no-ops
    // on failure and we still fall into the unknown-screen branch below.
    PopularityTracker::instance().increment(id);

    // If we're about to navigate exclusively *away* from a different primary,
    // snapshot the current ADS layout under that primary's id — but ONLY
    // when there's a multi-pane arrangement worth preserving. Solo primary
    // (one open dock area) is identical to what the default exclusive
    // navigate-back would produce, so saving + restoring it is pure waste
    // and the ADS saveState/restoreState calls visibly stall the main
    // thread (which is where QMediaPlayer's video sink delivery runs — a
    // ~1 s navigate causes an audible audio glitch and video freeze).
    //
    // With this gate, only navigations that left a real split behind pay
    // the cost, and only when coming back to that split.
    // The tab being left is saved as it looks now — whatever route led to it:
    // a tab's view is what it was when it was left.
    if (exclusive && !current_primary_id_.isEmpty() && current_primary_id_ != id) {
        const auto opened = manager_->openedDockAreas();
        if (opened.size() > 1) {
            PrimaryLayout snap;
            snap.state = manager_->saveState();
            for (auto* area : opened) {
                for (auto* w : area->openedDockWidgets())
                    snap.panes.append({w, area});
                snap.current_tabs.append(area->currentDockWidget());
            }
            snap.tree = open_tree();
            store_tab_layout(current_primary_id_, snap.tree);
            layout_snapshots_[current_primary_id_] = snap;
        } else {
            // Outgoing primary now solo — invalidate any stale multi-pane
            // snapshot the user has since dismissed.
            layout_snapshots_.remove(current_primary_id_);
            store_tab_layout(current_primary_id_, {});
        }
    }

    auto* dw = find_dock_widget(id);

    bool needs_add = false;
    if (!dw) {
        // Screen not yet in dock manager — check if we know how to create it
        if (!factories_.contains(id) && !screens_.contains(id)) {
            LOG_WARN("DockRouter", "Unknown screen: " + id);
            return;
        }
        dw = create_dock_widget(id);
        needs_add = true;
    } else if (!dw->dockManager()) {
        // Widget exists but was never added to the dock manager (pre-created
        // by ensure_all_registered for state restore, but restoreState was
        // skipped or didn't place this widget).
        needs_add = true;
    }

    if (screens_.contains(id) && dw->widget() != screens_[id]) {
        QWidget* old = dw->widget();
        dw->setWidget(screens_[id]);
        if (old) {
            old->setParent(nullptr);
            old->deleteLater();
        }
    }

    materialize_screen(id);

    // Coming back to a split this primary was left in: re-open its panes in
    // place (see PrimaryLayout). Decided before anything is moved.
    const PrimaryLayout* reopen = exclusive && with_view && !needs_add ? reopenable_layout(id, dw) : nullptr;

    if (exclusive) {
        for (auto* area : manager_->openedDockAreas()) {
            for (auto* other : area->openedDockWidgets()) {
                if (other != dw)
                    other->toggleView(false);
            }
        }
        for (auto* other : manager_->dockWidgetsMap()) {
            if (other != dw && other->isAutoHide())
                other->toggleView(false);
        }
        grid_top_left_ = grid_top_right_ = grid_bottom_left_ = grid_bottom_right_ = nullptr;
        panel_count_ = 0;
    }

    // Determine whether this widget needs to be physically placed into a new
    // split area, or whether it already has its own dedicated area.
    //
    // ensure_all_registered() pre-creates every dock widget and groups them all
    // into a SINGLE shared dock area (all hidden). We detect this by checking
    // whether dw's area contains other dock widgets (shared) vs being solo.
    // We check dockWidgets() (all, not just open) because ensure_all_registered
    // hides them all — openedDockWidgets() would be empty and miss the poisoning.
    auto* existing_area = dw->dockAreaWidget();
    const bool area_is_poisoned = existing_area && existing_area->dockWidgets().size() > 1;
    // An area outside the window — a floating window the pane was once
    // dragged into, an auto-hide strip — is not where a screen opens: a
    // closed MARKETS whose last area was floating came back as a second
    // top-level window (a strip over an empty main window). Only a pane that
    // is OPEN there stays there (go_to raises it in place).
    const bool area_outside =
        existing_area && dw->isClosed() && (existing_area->dockContainer() != manager_ || existing_area->isAutoHide());
    const bool must_place = needs_add || !existing_area || area_is_poisoned || area_outside;

    // ── Helper: sync grid tracking from currently open areas ────────────────
    // After restoreState(), exclusive navigate, or user drag, the grid pointers
    // may be stale. This lambda rebuilds them from whatever ADS actually has.
    auto sync_grid_from_reality = [this]() {
        const auto opened = manager_->openedDockAreas();
        panel_count_ = std::min(static_cast<int>(opened.size()), 4);

        // Invalidate pointers that no longer exist
        if (grid_top_left_ && !opened.contains(grid_top_left_))
            grid_top_left_ = nullptr;
        if (grid_top_right_ && !opened.contains(grid_top_right_))
            grid_top_right_ = nullptr;
        if (grid_bottom_left_ && !opened.contains(grid_bottom_left_))
            grid_bottom_left_ = nullptr;
        if (grid_bottom_right_ && !opened.contains(grid_bottom_right_))
            grid_bottom_right_ = nullptr;

        // Fill in missing pointers from opened areas
        int idx = 0;
        if (!grid_top_left_ && idx < opened.size())
            grid_top_left_ = opened.at(idx);
        if (grid_top_left_)
            idx = opened.indexOf(grid_top_left_) + 1;
        if (!grid_top_right_ && idx < opened.size())
            grid_top_right_ = opened.at(idx);
        if (grid_top_right_)
            idx = opened.indexOf(grid_top_right_) + 1;
        if (!grid_bottom_left_ && idx < opened.size())
            grid_bottom_left_ = opened.at(idx);
        if (grid_bottom_left_)
            idx = opened.indexOf(grid_bottom_left_) + 1;
        if (!grid_bottom_right_ && idx < opened.size())
            grid_bottom_right_ = opened.at(idx);

        LOG_INFO("DockRouter", QString("GRID synced: panel_count=%1 opened=%2 TL=%3 TR=%4 BL=%5 BR=%6")
                                   .arg(panel_count_)
                                   .arg(opened.size())
                                   .arg(grid_top_left_ ? "ok" : "-")
                                   .arg(grid_top_right_ ? "ok" : "-")
                                   .arg(grid_bottom_left_ ? "ok" : "-")
                                   .arg(grid_bottom_right_ ? "ok" : "-"));
    };

    if (exclusive) {
        // Skip addDockWidget when dw is already correctly placed: the
        // exclusive-hide loop above just cleared every other widget, so if
        // dw still owns a solo, non-poisoned area, it's ALREADY the only
        // thing at center. Calling addDockWidget(CenterDockWidgetArea, dw)
        // anyway forces ADS to tear down the layout and rebuild it from
        // scratch — measured at 800-1500ms per warm nav and the dominant
        // cost of the post-1af16b67 nav-tab lag the user reports.
        if (must_place && !reopen) {
            auto* area = manager_->addDockWidget(ads::CenterDockWidgetArea, dw);
            grid_top_left_ = area;
        } else {
            // Already-placed, solo, non-poisoned area — reuse it.
            grid_top_left_ = existing_area;
        }
        grid_top_right_ = grid_bottom_left_ = grid_bottom_right_ = nullptr;
        panel_count_ = 1;

    } else if (must_place) {
        // Sync grid from reality before placing
        sync_grid_from_reality();

        LOG_INFO("DockRouter", QString("GRID [%1] must_place panel_count=%2").arg(id).arg(panel_count_));

        if (panel_count_ == 0) {
            LOG_INFO("DockRouter", QString("GRID [%1] -> PANEL 1 (full)").arg(id));
            auto* area = manager_->addDockWidget(ads::CenterDockWidgetArea, dw);
            grid_top_left_ = area;
            panel_count_ = 1;

        } else if (panel_count_ == 1 && grid_top_left_) {
            LOG_INFO("DockRouter", QString("GRID [%1] -> PANEL 2 (right of TL)").arg(id));
            auto* area = manager_->addDockWidget(ads::RightDockWidgetArea, dw, grid_top_left_);
            grid_top_right_ = area;
            panel_count_ = 2;

        } else if (panel_count_ == 2 && grid_top_left_) {
            LOG_INFO("DockRouter", QString("GRID [%1] -> PANEL 3 (below TL)").arg(id));
            auto* area = manager_->addDockWidget(ads::BottomDockWidgetArea, dw, grid_top_left_);
            grid_bottom_left_ = area;
            panel_count_ = 3;

        } else if (panel_count_ == 3 && grid_bottom_left_) {
            LOG_INFO("DockRouter", QString("GRID [%1] -> PANEL 4 (right of BL)").arg(id));
            auto* area = manager_->addDockWidget(ads::RightDockWidgetArea, dw, grid_bottom_left_);
            grid_bottom_right_ = area;
            panel_count_ = 4;

        } else {
            // 5th+ panel or missing grid pointer: tab into last area
            LOG_INFO("DockRouter", QString("GRID [%1] -> tab into last (panel_count=%2)").arg(id).arg(panel_count_));
            ads::CDockAreaWidget* target =
                grid_bottom_right_
                    ? grid_bottom_right_
                    : (manager_->openedDockAreas().isEmpty() ? nullptr : manager_->openedDockAreas().last());
            if (target)
                manager_->addDockWidget(ads::CenterDockWidgetArea, dw, target);
            else
                manager_->addDockWidget(ads::CenterDockWidgetArea, dw);
            panel_count_++;
        }

    } else {
        // Widget already has a dedicated area — just show it.
        // But sync grid tracking so it knows about this area for future placements.
        LOG_INFO("DockRouter", QString("GRID [%1] already placed, syncing grid").arg(id));
        sync_grid_from_reality();
    }

    // Always call toggleView(true) — addDockWidget() marks the widget as
    // not-closed but does NOT make the tab visible. Without this unconditional
    // call, the tab stays hidden because isClosed() returns false and the
    // previous conditional `if (isClosed()) toggleView(true)` was skipped.
    dw->toggleView(true);
    // ADS does not restore CDockWidgetTab visibility when toggleView(true)
    // re-opens a previously hidden widget — the tab stays hidden from the
    // ensure_all_registered() phase where all widgets were toggleView(false)'d.
    // Force the tab visible so the label text appears in the title bar.
    if (auto* tab = dw->tabWidget()) {
        if (tab->isHidden())
            tab->setVisible(true);
    }
    dw->raise();
    dw->setAsCurrentTab();

    apply_ads_theme();

    // If we have a saved layout snapshot for this primary, restore it now.
    // restoreState() reuses the existing CDockWidgets (matched by objectName),
    // so the work done above — placing dw at center, toggleView(true), etc. —
    // is harmlessly overridden by the saved arrangement. The user's pre-leave
    // layout (e.g. Portfolio + ER side-by-side) is back in one paint.
    if (exclusive) {
        if (reopen) {
            for (const auto& [pane, area] : reopen->panes) {
                if (pane == dw)
                    continue;
                pane->toggleView(true);
                if (auto* tab = pane->tabWidget(); tab && tab->isHidden())
                    tab->setVisible(true);
            }
            for (const auto& front : reopen->current_tabs) {
                if (front)
                    front->setAsCurrentTab();
            }
            sync_grid_from_reality();
        } else if (auto it = layout_snapshots_.constFind(id); with_view && it != layout_snapshots_.constEnd()) {
            if (it->panes.isEmpty()) {
                // From the last session: re-open its areas where they were —
                // split_alongside, not restoreState().
                const QString tree = it->tree;
                layout_snapshots_.remove(id); // leaving the tab saves it afresh
                reopen_tree(id, tree);
                sync_grid_from_reality();
            } else {
                manager_->restoreState(it->state);
                sync_grid_from_reality();
                apply_ads_theme();
            }
        }
        // current_primary_id_ tracks the most-recently-exclusive-navigated
        // screen — that's the key under which we'll save the layout next time
        // the user navigates exclusively away. Also persist this distinctly
        // from last_screen so startup can re-seed current_primary_id_ even
        // when split_alongside has since overwritten last_screen with a
        // secondary's id (e.g. "equity_research").
        set_primary(id);
    } else if (current_primary_id_.isEmpty()) {
        set_primary(id); // the first screen opened is the tab
    }

    current_id_ = id;
    SessionManager::instance().set_last_screen(id);
    LOG_INFO("DockRouter", "Navigated to: " + id);
    emit screen_changed(id);
}

void DockScreenRouter::load_tab_layouts(int window_id, bool use_saved, const QString& shown_tab) {
    tab_store_window_ = window_id;
    const auto saved = SessionManager::instance().tab_layouts(window_id);
    for (auto it = saved.cbegin(); it != saved.cend(); ++it) {
        const QString tree = QString::fromUtf8(it.value());
        // Stale (no restored window beside it), the tab the restored window
        // already is, or not this build's form: dropped.
        if (!use_saved || it.key() == shown_tab ||
            !(tree.startsWith(QLatin1Char('H')) || tree.startsWith(QLatin1Char('V')))) {
            SessionManager::instance().save_tab_layout(window_id, it.key(), {});
            continue;
        }
        if (!layout_snapshots_.contains(it.key()))
            layout_snapshots_[it.key()].tree = tree;
    }
}

void DockScreenRouter::store_tab_layout(const QString& tab, const QString& tree) {
    if (tab_store_window_ >= 0 && !tab.isEmpty())
        SessionManager::instance().save_tab_layout(tab_store_window_, tab, tree.toUtf8());
}

namespace {

/// The open part of an ADS splitter tree (closed panes keep hidden areas).
QString tree_of(QWidget* w) {
    if (auto* area = qobject_cast<ads::CDockAreaWidget*>(w)) {
        if (area->isHidden() || area->openDockWidgetsCount() == 0)
            return {};
        QStringList panes;
        if (auto* cur = area->currentDockWidget(); cur && !cur->isClosed())
            panes << cur->objectName(); // the front tab first
        for (auto* dw : area->openedDockWidgets())
            if (!panes.contains(dw->objectName()))
                panes << dw->objectName();
        panes.removeAll(QString());
        return panes.isEmpty() ? QString() : QLatin1Char('{') + panes.join(QLatin1Char('|')) + QLatin1Char('}');
    }
    auto* sp = qobject_cast<QSplitter*>(w);
    if (!sp || sp->isHidden())
        return {};
    QStringList kids;
    for (int i = 0; i < sp->count(); ++i)
        if (const QString k = tree_of(sp->widget(i)); !k.isEmpty())
            kids << k;
    if (kids.size() <= 1)
        return kids.value(0); // a splitter of one is that one
    return (sp->orientation() == Qt::Horizontal ? QStringLiteral("H(") : QStringLiteral("V(")) +
           kids.join(QLatin1Char(',')) + QLatin1Char(')');
}

struct TreeNode {
    bool leaf = true;
    Qt::Orientation orientation = Qt::Horizontal;
    QVector<TreeNode> kids;
    QStringList panes;
    bool holds(const QString& id) const {
        if (leaf)
            return panes.contains(id);
        for (const auto& k : kids)
            if (k.holds(id))
                return true;
        return false;
    }
    /// The first screen of the subtree `ok` accepts (a build may have dropped
    /// one); empty when none.
    QString first_pane(const std::function<bool(const QString&)>& ok) const {
        if (leaf) {
            for (const auto& p : panes)
                if (ok(p))
                    return p;
            return {};
        }
        for (const auto& k : kids)
            if (const QString p = k.first_pane(ok); !p.isEmpty())
                return p;
        return {};
    }
    const TreeNode* leaf_of(const QString& id) const {
        if (leaf)
            return panes.contains(id) ? this : nullptr;
        for (const auto& k : kids)
            if (const auto* l = k.leaf_of(id))
                return l;
        return nullptr;
    }
};

/// Parses what tree_of wrote; false on anything else.
bool parse_tree(const QString& s, int& i, TreeNode& out, int depth = 0) {
    if (i >= s.size() || depth > 16) // a window is never nested deeper; a corrupt value is
        return false;
    if (s[i] == QLatin1Char('{')) {
        const int end = s.indexOf(QLatin1Char('}'), i);
        if (end < 0)
            return false;
        out.leaf = true;
        out.panes = s.mid(i + 1, end - i - 1).split(QLatin1Char('|'), Qt::SkipEmptyParts);
        i = end + 1;
        return !out.panes.isEmpty();
    }
    if ((s[i] != QLatin1Char('H') && s[i] != QLatin1Char('V')) || i + 1 >= s.size() || s[i + 1] != QLatin1Char('('))
        return false;
    out.leaf = false;
    out.orientation = s[i] == QLatin1Char('H') ? Qt::Horizontal : Qt::Vertical;
    i += 2;
    while (true) {
        TreeNode kid;
        if (!parse_tree(s, i, kid, depth + 1))
            return false;
        out.kids.append(kid);
        if (i < s.size() && s[i] == QLatin1Char(',')) {
            ++i;
            continue;
        }
        if (i < s.size() && s[i] == QLatin1Char(')')) {
            ++i;
            return out.kids.size() >= 2;
        }
        return false;
    }
}

} // namespace

QString DockScreenRouter::open_tree() const {
    if (!manager_ || !manager_->layout())
        return {};
    // The root splitter is the one in the container's layout — ADS swaps
    // roots (restoreState, a removed area) and an old one can linger as a
    // child until it is deleted.
    auto* layout = manager_->layout();
    for (int i = 0; i < layout->count(); ++i)
        if (auto* sp = qobject_cast<QSplitter*>(layout->itemAt(i)->widget())) {
            const QString t = tree_of(sp);
            return t.startsWith(QLatin1Char('H')) || t.startsWith(QLatin1Char('V')) ? t : QString();
        }
    return {};
}

void DockScreenRouter::reopen_tree(const QString& primary, const QString& tree) {
    auto* pdw = find_dock_widget(primary);
    if (!pdw || !pdw->dockAreaWidget())
        return;
    TreeNode root;
    int i = 0;
    if (!parse_tree(tree, i, root) || i != tree.size() || !root.holds(primary))
        return;
    auto known = [this](const QString& id) { return factories_.contains(id) || screens_.contains(id); };
    auto tab_into = [this](const QString& id, ads::CDockAreaWidget* area) {
        auto* dw = find_dock_widget(id);
        if (!dw)
            dw = create_dock_widget(id);
        materialize_screen(id);
        if (!dw)
            return;
        manager_->addDockWidget(ads::CenterDockWidgetArea, dw, area);
        dw->toggleView(true);
        if (auto* tab = dw->tabWidget(); tab && tab->isHidden())
            tab->setVisible(true);
    };
    // A subtree's "pivot" leaf is the one already placed for it: the tab's own
    // for the subtrees that hold it, else the first. Its siblings are placed
    // around it in order (Left/Top before it, Right/Bottom after) while each
    // is still one area; then each fills its own area — ADS nests a split of
    // the other orientation in place, so the tree comes back as it was.
    std::function<void(const TreeNode&, ads::CDockAreaWidget*, const QString&)> place;
    place = [&](const TreeNode& n, ads::CDockAreaWidget* area, const QString& pivot) {
        if (n.leaf) {
            for (const auto& id : n.panes)
                if (id != pivot && id != primary && known(id))
                    tab_into(id, area);
            for (const auto& id : n.panes) // the front tab as saved (the first that came back)
                if (auto* front = find_dock_widget(id);
                    front && !front->isClosed() && front->dockAreaWidget() == area) {
                    front->setAsCurrentTab();
                    break;
                }
            return;
        }
        int k = 0;
        while (k < n.kids.size() && !(n.kids[k].holds(pivot)))
            ++k;
        if (k == n.kids.size())
            k = 0;
        const bool horizontal = n.orientation == Qt::Horizontal;
        QVector<ads::CDockAreaWidget*> areas(n.kids.size(), nullptr);
        QVector<QString> pivots(n.kids.size());
        areas[k] = area;
        pivots[k] = pivot;
        auto place_first = [&](int j, ads::CDockAreaWidget* anchor, ads::DockWidgetArea side) {
            const QString first = n.kids[j].first_pane(known);
            if (!anchor || first.isEmpty())
                return;
            split_alongside(first, side, anchor);
            if (auto* dw = find_dock_widget(first); dw && !dw->isClosed())
                areas[j] = dw->dockAreaWidget(), pivots[j] = first;
        };
        for (int j = k - 1; j >= 0; --j)
            place_first(j, areas[j + 1] ? areas[j + 1] : area,
                        horizontal ? ads::LeftDockWidgetArea : ads::TopDockWidgetArea);
        for (int j = k + 1; j < n.kids.size(); ++j)
            place_first(j, areas[j - 1] ? areas[j - 1] : area,
                        horizontal ? ads::RightDockWidgetArea : ads::BottomDockWidgetArea);
        for (int j = 0; j < n.kids.size(); ++j)
            if (areas[j])
                place(n.kids[j], areas[j], pivots[j]);
    };
    place(root, pdw->dockAreaWidget(), primary); // the tab's own area keeps its saved front tab
}

void DockScreenRouter::set_primary(const QString& id) {
    current_primary_id_ = id;
    if (!id.isEmpty())
        SessionManager::instance().set_last_primary_screen(id);
    emit primary_changed(id);
}

const DockScreenRouter::PrimaryLayout* DockScreenRouter::reopenable_layout(const QString& id,
                                                                           ads::CDockWidget* primary) const {
    auto it = layout_snapshots_.constFind(id);
    if (it == layout_snapshots_.constEnd() || it->panes.isEmpty())
        return nullptr;
    bool has_primary = false;
    for (const auto& [pane, area] : it->panes) {
        // A pane that was closed, deleted, dragged elsewhere, floated or
        // auto-hidden since: only restoreState() can put it back.
        if (!pane || !area || pane->dockAreaWidget() != area || area->dockContainer() != manager_ || area->isAutoHide())
            return nullptr;
        has_primary = has_primary || pane == primary;
    }
    return has_primary ? &*it : nullptr;
}

bool DockScreenRouter::is_open(const QString& id) const {
    auto* dw = find_dock_widget(id);
    return dw && !dw->isClosed() && dw->dockAreaWidget() != nullptr;
}

void DockScreenRouter::raise(const QString& id) {
    auto* dw = find_dock_widget(id);
    if (!dw || dw->isClosed() || !dw->dockAreaWidget()) {
        // Not currently part of the layout — caller decides what to do
        // (typically split_alongside or navigate).
        return;
    }
    // Materialize before the visibility flip so any caller that immediately
    // publishes a follow-up event (e.g. equity_research.load_symbol AAPL)
    // finds the screen subscribed and ready to receive it. After a layout
    // restore, dock widgets exist as lazy shells whose inner screen widget
    // is otherwise only constructed on the deferred ADS visibilityChanged
    // signal — that delay is what dropped the symbol on first click.
    // materialize_screen() is idempotent.
    materialize_screen(id);
    if (auto* tab = dw->tabWidget()) {
        if (tab->isHidden())
            tab->setVisible(true);
    }
    dw->setAsCurrentTab();
    dw->raise();
    current_id_ = id;
    SessionManager::instance().set_last_screen(id);
    emit screen_changed(id);
    LOG_INFO("DockRouter", "Raised existing panel: " + id);
}

void DockScreenRouter::split_alongside(const QString& id, ads::DockWidgetArea side, ads::CDockAreaWidget* anchor) {
    if (const QString host = host_of(id); host != id) { // a moved page: its host, then the page
        split_alongside(host, side, anchor);
        show_page(id);
        return;
    }
    if (!factories_.contains(id) && !screens_.contains(id)) {
        LOG_WARN("DockRouter", "split_alongside: unknown screen: " + id);
        return;
    }

    // Already in the layout? Just raise the existing tab — no reflow, no
    // surprise layout changes. This matches the user's intent: "open this
    // alongside what I'm looking at" → if it's already alongside (or
    // anywhere), just focus it. raise() handles synchronous materialization
    // for layout-restored shells, so subscribers are wired before we return.
    if (is_open(id)) {
        raise(id);
        return;
    }

    // Materialize the screen if it was lazily registered, and ensure a
    // CDockWidget exists.
    auto* dw = find_dock_widget(id);
    if (!dw) {
        dw = create_dock_widget(id);
    }
    materialize_screen(id);
    if (!dw) {
        LOG_WARN("DockRouter", "split_alongside: dock widget creation failed for " + id);
        return;
    }

    // Anchor the split on the caller-chosen area, else the currently-focused
    // dock area; fall back to the first opened area if nothing has focus yet.
    if (!anchor && manager_->focusedDockWidget())
        anchor = manager_->focusedDockWidget()->dockAreaWidget();
    if (!anchor) {
        const auto opened = manager_->openedDockAreas();
        if (!opened.isEmpty())
            anchor = opened.first();
    }

    if (!anchor) {
        // Nothing open yet — fall through to a full-area placement so the
        // call still produces a visible result.
        manager_->addDockWidget(ads::CenterDockWidgetArea, dw);
    } else {
        manager_->addDockWidget(side, dw, anchor);
    }

    dw->toggleView(true);
    if (auto* tab = dw->tabWidget()) {
        if (tab->isHidden())
            tab->setVisible(true);
    }
    dw->raise();
    dw->setAsCurrentTab();
    after_layout_change();

    current_id_ = id;
    SessionManager::instance().set_last_screen(id);
    emit screen_changed(id);
    LOG_INFO("DockRouter", QString("split_alongside [%1] placed (side=%2, anchor=%3, panel_count=%4)")
                               .arg(id)
                               .arg(static_cast<int>(side))
                               .arg(anchor ? "ok" : "none")
                               .arg(panel_count_));
}

void DockScreenRouter::after_layout_change() {
    apply_ads_theme();
    // Refresh panel-count tracking so subsequent navigate() calls don't
    // place into a stale grid slot.
    panel_count_ = manager_->openedDockAreas().size();
}

void DockScreenRouter::show_beside(const QString& id, const QString& anchor_id) {
    auto* anchor_dw = find_dock_widget(anchor_id);
    ads::CDockAreaWidget* anchor = anchor_dw ? anchor_dw->dockAreaWidget() : nullptr;
    if (!anchor) {
        split_alongside(id);
        return;
    }
    if (!is_open(id)) {
        split_alongside(id, ads::RightDockWidgetArea, anchor);
        return;
    }
    auto* dw = find_dock_widget(id);
    if (dw && dw->dockAreaWidget() == anchor) {
        // Same area: raising it there would hide the anchor behind it. Move it
        // out to the right, and keep the anchor the current tab of its area.
        manager_->addDockWidget(ads::RightDockWidgetArea, dw, anchor);
        anchor_dw->setAsCurrentTab();
        after_layout_change();
    }
    // raise() for every open case: it materializes a layout-restored lazy
    // shell synchronously (so the caller's load_symbol publish has a
    // subscriber), brings a floating container forward, and keeps current_id_
    // / the session's last screen / screen_changed right.
    raise(id);
}

bool DockScreenRouter::hide_beside(const QString& id, const QString& anchor_id) {
    auto* anchor_dw = find_dock_widget(anchor_id);
    auto* dw = find_dock_widget(id);
    if (!anchor_dw || !dw || !is_open(id) || dw->isFloating())
        return false;
    ads::CDockAreaWidget* area = dw->dockAreaWidget();
    ads::CDockAreaWidget* anchor = anchor_dw->dockAreaWidget();
    if (!area || !anchor || area == anchor || area->dockContainer() != anchor->dockContainer() ||
        area->openDockWidgetsCount() != 1) // closed screens stay in an area as hidden tabs
        return false;
    // directly right: its left edge at the anchor's right edge (a splitter
    // handle between), overlapping it vertically
    const QRect a(anchor->mapToGlobal(QPoint(0, 0)), anchor->size());
    const QRect b(area->mapToGlobal(QPoint(0, 0)), area->size());
    const bool beside = std::abs(b.left() - a.right()) <= 12 && b.top() < a.bottom() && a.top() < b.bottom();
    if (!beside)
        return false;
    dw->toggleView(false); // as its own close button does
    after_layout_change();
    raise(anchor_id); // the anchor is the current screen again (nav highlight, last screen)
    return true;
}

void DockScreenRouter::open_beside_focused(const QString& id) {
    // Resolve the anchor BEFORE any screen materialization: split_alongside
    // creates the widget first, and construction can move focus.
    ads::CDockAreaWidget* anchor = nullptr;
    if (auto* focused = manager_->focusedDockWidget())
        anchor = focused->dockAreaWidget();
    if (anchor && (anchor->dockManager() != manager_ || !anchor->isVisible()))
        anchor = nullptr;

    if (!anchor && !is_open(id)) {
        // Nothing (of ours) has focus — an empty workspace, or focus left in
        // a container that is gone. The grid placement is fine there.
        navigate(id, false);
        return;
    }

    // Split along the anchor's longer axis so the new panel lands beside a
    // wide panel and under a tall one, instead of a fixed grid slot.
    // (If `id` is already open, split_alongside just raises it.)
    const auto side =
        (anchor && anchor->width() < anchor->height()) ? ads::BottomDockWidgetArea : ads::RightDockWidgetArea;
    split_alongside(id, side, anchor);
}

void DockScreenRouter::add_alongside(const QString& primary, const QString& secondary) {
    if (const QString host = host_of(primary); host != primary) { // a moved page: its host, then the page
        add_alongside(host, secondary);
        show_page(primary);
        return;
    }
    // If primary is already open, just add secondary into the next grid slot
    // without resetting the layout. This allows building up to a 2x2 grid
    // (4 panels) incrementally via repeated "add" commands.
    auto* primary_dw = find_dock_widget(primary);
    bool primary_visible = primary_dw && !primary_dw->isClosed() && primary_dw->dockAreaWidget();

    LOG_INFO("DockRouter", QString("add_alongside: primary=%1 visible=%2 secondary=%3 panel_count=%4")
                               .arg(primary)
                               .arg(primary_visible)
                               .arg(secondary)
                               .arg(panel_count_));

    if (primary_visible) {
        // Primary already showing — add secondary non-exclusively
        navigate(secondary, false);
    } else {
        // Primary not showing — open it exclusively, then split secondary alongside
        navigate(primary, true);
        navigate(secondary, false);
    }

    // Re-focus the primary so it stays the "main" panel — the user typed
    // "primary add secondary", meaning primary is what they're working in.
    primary_dw = find_dock_widget(primary);
    if (primary_dw && !primary_dw->isClosed()) {
        primary_dw->raise();
        primary_dw->setAsCurrentTab();
        current_id_ = primary;
        emit screen_changed(primary);
    }
}

void DockScreenRouter::remove_screen(const QString& primary) {
    if (const QString host = host_of(primary); host != primary) { // a moved page: its host, then the page
        remove_screen(host);
        show_page(primary);
        return;
    }
    // Close all panels except primary, which expands to fill the area.
    auto* keep = find_dock_widget(primary);
    for (auto* dw : manager_->dockWidgetsMap()) {
        if (dw != keep && !dw->isClosed())
            dw->toggleView(false);
    }
    if (keep) {
        if (keep->isClosed())
            keep->toggleView(true);
        keep->raise();
        keep->setAsCurrentTab();
        current_id_ = primary;
        emit screen_changed(primary);
        if (!current_primary_id_.isEmpty() && current_primary_id_ != primary) {
            layout_snapshots_.remove(current_primary_id_); // taken apart here: not brought back
            store_tab_layout(current_primary_id_, {});
        }
        set_primary(primary); // the one screen left is the tab
    }
}

void DockScreenRouter::replace_screen(const QString& primary, const QString& secondary) {
    // Navigate to primary (ensures it exists), close everything else, then
    // navigate to secondary in exclusive mode so it fills the full area.
    Q_UNUSED(primary)
    navigate(secondary, true);
}

void DockScreenRouter::ensure_all_registered() {
    // Pre-create CDockWidgets for ALL known screens and register them
    // with the dock manager so restoreState() can find them by objectName
    // in the DockWidgetsMap. All widgets are added as tabs into a single
    // dock area (not separate splits!) and immediately closed. restoreState()
    // will reopen and reposition only those that were visible in the saved layout.
    QStringList all_ids;
    for (auto it = factories_.cbegin(); it != factories_.cend(); ++it)
        all_ids.append(it.key());
    for (auto it = screens_.cbegin(); it != screens_.cend(); ++it) {
        if (!all_ids.contains(it.key()))
            all_ids.append(it.key());
    }

    ads::CDockAreaWidget* first_area = nullptr;
    for (const QString& id : all_ids) {
        if (!dock_widgets_.contains(id)) {
            auto* dw = create_dock_widget(id);
            // Add all widgets as tabs in the SAME dock area to avoid
            // creating 47 vertical splits. The first widget creates the area,
            // all subsequent ones tab into it.
            if (first_area)
                manager_->addDockWidget(ads::CenterDockWidgetArea, dw, first_area);
            else
                first_area = manager_->addDockWidget(ads::CenterDockWidgetArea, dw);
            dw->toggleView(false); // start hidden
        }
    }
    // Apply theme directly to all title bars and tabs created above.
    apply_ads_theme();
}

ads::CDockWidget* DockScreenRouter::find_dock_widget(const QString& id) const {
    return dock_widgets_.value(id, nullptr);
}

void DockScreenRouter::cycle_focused_panel(bool forward) {
    if (!manager_)
        return;
    // Build an ordered list of currently-visible dock widgets — we cycle
    // through those, not the entire registration catalogue.
    QList<ads::CDockWidget*> visible;
    visible.reserve(dock_widgets_.size());
    for (auto it = dock_widgets_.cbegin(); it != dock_widgets_.cend(); ++it) {
        ads::CDockWidget* dw = it.value();
        if (dw && !dw->isClosed())
            visible.append(dw);
    }
    if (visible.size() < 2)
        return;

    // Find the currently-focused dock widget. ADS exposes focusedDockWidget()
    // but it may be null if the focused QWidget isn't inside any dock —
    // fall back to the dock containing current_id_.
    ads::CDockWidget* current = manager_->focusedDockWidget();
    if (!current)
        current = dock_widgets_.value(current_id_, nullptr);

    int idx = visible.indexOf(current);
    if (idx < 0)
        idx = 0;
    else
        idx = (idx + (forward ? 1 : -1) + visible.size()) % visible.size();

    ads::CDockWidget* next = visible.at(idx);
    next->raise();
    next->setAsCurrentTab();
    if (auto* w = next->widget())
        w->setFocus(Qt::ShortcutFocusReason);
    current_id_ = next->objectName();
    emit screen_changed(current_id_);
}

ads::CDockWidget* DockScreenRouter::duplicate_panel(const QString& id) {
    if (!manager_)
        return nullptr;

    // Strip any existing #dup<N> suffix so duplicates-of-duplicates all derive
    // from the same original factory — prevents unbounded id drift.
    QString base = id;
    const int hash = id.indexOf('#');
    if (hash > 0)
        base = id.left(hash);

    // We need a factory to produce a fresh widget — the eagerly-registered
    // path gives one instance that we can't clone safely.
    auto fit = factories_.find(base);
    // Special case: the original factory was consumed on first materialise,
    // so factories_ may no longer contain `base`. In that case reconstruct
    // from a registered rebuild helper (we don't have one yet) — fail with a
    // warning so the user sees a concrete reason rather than a silent no-op.
    if (fit == factories_.end()) {
        // Only eager (one-instance) screens reach here. Duplication is not
        // supported for them in this phase.
        LOG_WARN("DockRouter", QString("duplicate_panel('%1'): factory not available — duplication requires "
                                       "register_factory() and the original factory is consumed on first materialise. "
                                       "Re-register a factory before duplication to support this path.")
                                   .arg(base));
        return nullptr;
    }

    // Allocate a unique suffixed id. Scan existing ids to avoid collisions.
    int n = 2;
    QString dup_id;
    do {
        dup_id = QString("%1#dup%2").arg(base).arg(n++);
    } while (dock_widgets_.contains(dup_id) || factories_.contains(dup_id));

    // Build the duplicate via a fresh factory copy so navigate() can
    // materialize it on-demand through the existing path. Re-install the
    // base factory too so further duplicates remain possible.
    ScreenFactory factory_copy = fit.value();
    factories_[dup_id] = factory_copy;
    factories_[base] = factory_copy;

    // Title: "<Original Title> 2", "<Original Title> 3", ...
    const int dup_index = n - 1;
    // Populate title for the synthetic id so the tab label reads cleanly.
    // title_for_id() is static — we can't extend it at runtime, so we store
    // the custom title via the existing user-rename path.
    save_tab_title(dup_id, QString("%1 %2").arg(title_for_id(base)).arg(dup_index));

    // Create the dock widget. This path also wraps the widget in a
    // GroupBadge container if the source screen implements IGroupLinked,
    // materialises via the factory, and adds the dock widget to the manager.
    auto* dw = create_dock_widget(dup_id);
    if (!dw) {
        LOG_WARN("DockRouter", QString("duplicate_panel: create_dock_widget failed for %1").arg(dup_id));
        return nullptr;
    }
    materialize_screen(dup_id);

    // Copy IStatefulScreen state from source → duplicate so the user doesn't
    // re-type the ticker etc. Source is the inner screen widget, not the
    // group-badge container — screens_ always stores the inner widget.
    auto* src_screen = screens_.value(base, nullptr);
    auto* dup_screen = screens_.value(dup_id, nullptr);
    if (src_screen && dup_screen) {
        auto* src_stateful = dynamic_cast<screens::IStatefulScreen*>(src_screen);
        auto* dup_stateful = dynamic_cast<screens::IStatefulScreen*>(dup_screen);
        if (src_stateful && dup_stateful)
            dup_stateful->restore_state(src_stateful->save_state());
    }

    // Place the duplicate next to the original as a tabbed sibling so the
    // user sees it immediately without manually docking.
    auto* src_dw = dock_widgets_.value(base, nullptr);
    if (src_dw && src_dw->dockAreaWidget()) {
        manager_->addDockWidgetTabToArea(dw, src_dw->dockAreaWidget());
    } else {
        manager_->addDockWidget(ads::CenterDockWidgetArea, dw);
    }
    dw->setAsCurrentTab();
    dw->raise();

    LOG_INFO("DockRouter", QString("Duplicated '%1' → '%2'").arg(base, dup_id));
    return dw;
}

// ── Phase 12 — tab right-click context menu ──────────────────────────────────

void DockScreenRouter::show_tab_context_menu(const QString& id, const QPoint& global_pos) {
    auto* dw = dock_widgets_.value(id, nullptr);
    if (!dw)
        return;

    QMenu menu;
    menu.setStyleSheet("QMenu{background:#111827;color:#e5e7eb;border:1px solid #374151;padding:4px 0;}"
                       "QMenu::item{padding:5px 24px 5px 12px;}"
                       "QMenu::item:selected{background:#1f2937;color:#d97706;}"
                       "QMenu::item:disabled{color:#6b7280;}"
                       "QMenu::separator{background:#374151;height:1px;margin:4px 8px;}");

    // Rename — reuses the inline editor code path. Simpler to pop a modal
    // prompt here; the inline editor requires the label's geometry which is
    // awkward to invoke from a menu click.
    auto* act_rename = menu.addAction("Rename Tab…");
    connect(act_rename, &QAction::triggered, this, [this, id, dw]() {
        bool ok = false;
        const QString name =
            QInputDialog::getText(nullptr, "Rename Tab", "New name:", QLineEdit::Normal, dw->windowTitle(), &ok);
        if (ok && !name.trimmed().isEmpty()) {
            dw->setWindowTitle(name.trimmed());
            save_tab_title(id, name.trimmed());
        }
    });

    // Duplicate — only enabled for factory-registered screens. We can't tell
    // from here reliably without re-running the factory lookup, so we flag the
    // item as enabled and let duplicate_panel no-op with a log warning on
    // unsupported screens.
    auto* act_dup = menu.addAction("Duplicate Panel");
    connect(act_dup, &QAction::triggered, this, [this, id]() { duplicate_panel(id); });

    menu.addSeparator();

    // Float or re-dock. ADS's setFloating() has no matching setDocked(); to
    // re-dock a floating widget we close its view and re-open it, which
    // causes ADS to re-attach it to the main container.
    const bool floating = dw->isFloating();
    auto* act_float = menu.addAction(floating ? "Re-dock Panel" : "Float Panel");
    connect(act_float, &QAction::triggered, this, [this, dw, floating]() {
        if (floating) {
            dw->toggleView(false);
            dw->toggleView(true);
            if (manager_ && manager_->dockAreaCount() == 0)
                manager_->addDockWidget(ads::CenterDockWidgetArea, dw);
        } else {
            dw->setFloating();
        }
    });

    // Always-on-top — only meaningful when the dock is a top-level floating
    // window. For docked tabs, the flag lives on the MainWindow; we don't
    // expose it here to avoid confusion.
    if (floating) {
        if (auto* fc = dw->floatingDockContainer()) {
            const bool on = fc->windowFlags().testFlag(Qt::WindowStaysOnTopHint);
            auto* act_top = menu.addAction("Always on Top");
            act_top->setCheckable(true);
            act_top->setChecked(on);
            connect(act_top, &QAction::triggered, this, [fc, on]() {
                Qt::WindowFlags f = fc->windowFlags();
                if (on)
                    f &= ~Qt::WindowStaysOnTopHint;
                else
                    f |= Qt::WindowStaysOnTopHint;
                fc->setWindowFlags(f);
                fc->show();
            });
        }
    }

    menu.addSeparator();

    // Link to Group (Phase 1) — only for screens implementing IGroupLinked.
    // The inner screen is in screens_[id]; the container wrapping happens at
    // dw->widget(), so cast from the stored screen to test the interface.
    if (auto* screen = screens_.value(id, nullptr)) {
        if (auto* linked = dynamic_cast<IGroupLinked*>(screen)) {
            auto* group_menu = menu.addMenu("Link to Group");
            group_menu->setStyleSheet(menu.styleSheet());
            const SymbolGroup current = linked->group();
            auto& registry = SymbolGroupRegistry::instance();

            auto* unlink = group_menu->addAction("(None)");
            unlink->setCheckable(true);
            unlink->setChecked(current == SymbolGroup::None);
            connect(unlink, &QAction::triggered, this, [this, id]() {
                if (auto* s = screens_.value(id, nullptr)) {
                    if (auto* l = dynamic_cast<IGroupLinked*>(s))
                        l->set_group(SymbolGroup::None);
                }
                QPointer<ui::GroupBadge> badge = group_badges_.value(id);
                if (badge)
                    badge->set_group_silent(SymbolGroup::None);
            });
            group_menu->addSeparator();

            // Only enabled slots are selectable; disabled ones are surfaced
            // as greyed-out entries so the full inventory stays visible.
            for (SymbolGroup g : all_symbol_groups()) {
                const bool en = registry.enabled(g);
                QString label = QStringLiteral("%1  (%2)").arg(registry.name(g)).arg(symbol_group_letter(g));
                if (!en)
                    label += QStringLiteral("  — disabled");
                auto* a = group_menu->addAction(label);
                a->setCheckable(true);
                a->setChecked(g == current);
                a->setEnabled(en);
                connect(a, &QAction::triggered, this, [this, id, g]() {
                    auto* s = screens_.value(id, nullptr);
                    auto* l = s ? dynamic_cast<IGroupLinked*>(s) : nullptr;
                    if (!l)
                        return;
                    l->set_group(g);
                    QPointer<ui::GroupBadge> badge = group_badges_.value(id);
                    if (badge)
                        badge->set_group_silent(g);
                    // Seed the newly-linked group with the screen's current
                    // symbol (if any) so the other group panels follow it.
                    const SymbolRef own = l->current_symbol();
                    if (own.is_valid())
                        SymbolContext::instance().set_group_symbol(g, own, dynamic_cast<QObject*>(l));
                });
            }
        }
    }

    menu.addSeparator();

    // Copy tab title to clipboard — small but handy for sharing a panel id
    // over chat / for scripting.
    auto* act_copy = menu.addAction("Copy Tab Title");
    connect(act_copy, &QAction::triggered, this, [dw]() { QApplication::clipboard()->setText(dw->windowTitle()); });

    // Close tab.
    auto* act_close = menu.addAction("Close Tab");
    connect(act_close, &QAction::triggered, this, [dw]() { dw->toggleView(false); });

    menu.exec(global_pos);
}

bool DockScreenRouter::eventFilter(QObject* obj, QEvent* event) {
    // Phase 12 — right-click context menu on any installed tab/label. Handled
    // first so we don't gate on QLabel-only below (the tab widget itself is
    // also a watched object now).
    if (event->type() == QEvent::ContextMenu) {
        const QString id = obj->property("dock_id").toString();
        if (!id.isEmpty() && dock_widgets_.contains(id)) {
            auto* cm = static_cast<QContextMenuEvent*>(event);
            show_tab_context_menu(id, cm->globalPos());
            return true;
        }
    }

    if (event->type() != QEvent::MouseButtonDblClick)
        return QObject::eventFilter(obj, event);

    auto* lbl = qobject_cast<QLabel*>(obj);
    if (!lbl)
        return QObject::eventFilter(obj, event);

    const QString id = lbl->property("dock_id").toString();
    auto* dw = dock_widgets_.value(id, nullptr);
    if (!dw)
        return QObject::eventFilter(obj, event);

    // Show a QLineEdit overlaid on the label for inline rename.
    // Parent it to the label's parent (the tab frame) so geometry is correct.
    QWidget* tab_frame = lbl->parentWidget();
    auto* editor = new QLineEdit(tab_frame);
    editor->setText(dw->windowTitle());
    editor->selectAll();
    editor->setFrame(false);
    editor->setStyleSheet("QLineEdit{"
                          "  background:#1a1a1a;"
                          "  color:#ffffff;"
                          "  border:1px solid #d97706;"
                          "  padding:0 4px;"
                          "  font-size:12px;"
                          "  font-family:'Consolas',monospace;"
                          "}");
    // Map label rect into the tab frame's coordinate space
    editor->setGeometry(tab_frame->mapFromGlobal(lbl->mapToGlobal(QPoint(0, 0))).x(), 2, lbl->width(),
                        tab_frame->height() - 4);
    editor->show();
    editor->raise();
    editor->setFocus();

    auto commit = [dw, editor]() {
        const QString name = editor->text().trimmed();
        if (!name.isEmpty()) {
            // setWindowTitle on CDockWidget propagates to the tab label via
            // Qt's QEvent::WindowTitleChange handling inside CDockWidget.
            dw->setWindowTitle(name);
        }
        editor->deleteLater();
    };

    connect(editor, &QLineEdit::returnPressed, editor, commit);
    connect(editor, &QLineEdit::editingFinished, editor, commit);

    // Cancel on Escape via a local event filter
    struct EscFilter : QObject {
        QLineEdit* ed;
        explicit EscFilter(QLineEdit* e) : QObject(e), ed(e) {}
        bool eventFilter(QObject*, QEvent* e) override {
            if (e->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(e)->key() == Qt::Key_Escape) {
                ed->deleteLater();
                return true;
            }
            return false;
        }
    };
    editor->installEventFilter(new EscFilter(editor));

    return true; // consume double-click so ADS doesn't float the widget
}

ads::CDockWidget* DockScreenRouter::create_dock_widget(const QString& id) {
    if (dock_widgets_.contains(id))
        return dock_widgets_[id];

    auto* dw = new ads::CDockWidget(manager_, title_for_id(id));
    // Closing the tab's own screen (its ✕, any route) hands the tab to what
    // is left; deferred — an exclusive navigate closes the old tab first and
    // names the new one after.
    connect(dw, &ads::CDockWidget::viewToggled, this, [this](bool open) {
        if (!open)
            QTimer::singleShot(0, this, [this]() { reassign_primary_if_closed(); });
    });
    dw->setObjectName(id);

    // Pinnable is intentionally excluded: the auto-hide pin button converts panels
    // to collapsible sidebars, which causes them to disappear when another panel
    // is opened alongside them. Movable/Floatable/Closable/Focusable are kept.
    dw->setFeatures(ads::CDockWidget::DockWidgetMovable | ads::CDockWidget::DockWidgetFloatable |
                    ads::CDockWidget::DockWidgetClosable | ads::CDockWidget::DockWidgetFocusable);

    // Use dock-widget minimum size (not content size) so screens with large
    // internal canvases (like DashboardCanvas) don't prevent side-by-side splits.
    dw->setMinimumSizeHintMode(ads::CDockWidget::MinimumSizeHintFromDockWidget);
    dw->setMinimumWidth(200);

    // Register the dock widget early so attach_group_badge_to_tab() (called
    // from wrap_with_group_badge below) can resolve the tab via dock_widgets_.
    dock_widgets_[id] = dw;

    // Screen widgets must allow shrinking so ADS can create side-by-side splits.
    // Factory screens get a lightweight placeholder here; the real widget is swapped
    // in on first navigation via materialize_screen().
    if (screens_.contains(id)) {
        screens_[id]->setMinimumWidth(0);
        dw->setWidget(wrap_with_group_badge(id, screens_[id]));
    } else {
        auto* placeholder = new QWidget;
        auto* lbl = new QLabel(title_for_id(id));
        lbl->setAlignment(Qt::AlignCenter);
        lbl->setStyleSheet("color:#555;font-size:16px;");
        auto* vl = new QVBoxLayout(placeholder);
        vl->addWidget(lbl);
        dw->setWidget(placeholder);
        // Attach a decorative `[·]` badge for factory screens too — once the
        // real screen materialises, attach_group_badge_to_tab is idempotent
        // and won't add a second badge, so the existing one stays in place.
        attach_group_badge_to_tab(id, placeholder);
    }

    // Intercept double-click on the title label inside CDockWidgetTab to allow
    // inline rename. We use the label (objectName "dockWidgetTabLabel"), NOT the
    // tab frame — ADS already uses tab frame double-click to undock/float.
    //
    // Phase 12 — also install the filter on the tab widget itself so right-click
    // anywhere on the tab (including the icon / padding) opens the context
    // menu. The event filter distinguishes by event type, not watched object.
    if (auto* tab = dw->tabWidget()) {
        tab->installEventFilter(this);
        tab->setProperty("dock_id", id);
        tab->setContextMenuPolicy(Qt::DefaultContextMenu);
        if (auto* lbl = tab->findChild<QLabel*>("dockWidgetTabLabel")) {
            lbl->installEventFilter(this);
            lbl->setProperty("dock_id", id);
        }
    }

    // Restore a previously saved custom title (user may have renamed this tab).
    const QString saved_title = load_tab_title(id);
    if (!saved_title.isEmpty())
        dw->setWindowTitle(saved_title);

    // Persist the title whenever the user renames it via the inline editor.
    connect(dw, &ads::CDockWidget::titleChanged, this, [this, id](const QString& title) {
        if (title != title_for_id(id)) // only save if user actually changed it
            save_tab_title(id, title);
    });

    // Materialize on first show; save state on hide.
    // Grid tracking (panel_count_, grid_*) is NOT updated here — hide signals
    // fire during exclusive resets and would corrupt the counter before the
    // new panel is placed. Grid is updated only inside navigate() itself.
    connect(dw, &ads::CDockWidget::visibilityChanged, this, [this, id](bool visible) {
        if (visible) {
            materialize_screen(id);
        } else {
            save_screen_state(id);
        }
    });

    // dock_widgets_[id] was registered earlier (before wrap_with_group_badge)
    // so attach_group_badge_to_tab could resolve the tab during construction.
    return dw;
}

void DockScreenRouter::materialize_screen(const QString& id) {
    if (screens_.contains(id))
        return;

    auto fit = factories_.find(id);
    if (fit == factories_.end())
        return;

    LOG_INFO("DockRouter", "Lazy-constructing screen: " + id);
    QWidget* screen = nullptr;
    try {
        screen = fit.value()();
    } catch (const std::exception& e) {
        LOG_ERROR("DockRouter", QString("Factory threw for '%1': %2").arg(id, e.what()));
    } catch (...) {
        LOG_ERROR("DockRouter", QString("Factory threw unknown exception for '%1'").arg(id));
    }
    if (!screen) {
        LOG_ERROR("DockRouter", "Factory returned null for: " + id);
        return;
    }
    screen->setMinimumWidth(0);
    factories_.erase(fit);

    auto* dw = dock_widgets_.value(id, nullptr);
    if (!dw)
        return;

    QWidget* old = dw->widget();
    dw->setWidget(wrap_with_group_badge(id, screen));
    if (old) {
        old->setParent(nullptr);
        old->deleteLater();
    }
    screens_[id] = screen;
    restore_screen_state(id);
}

// ── Tab title persistence ─────────────────────────────────────────────────────

void DockScreenRouter::save_tab_title(const QString& id, const QString& title) {
    SessionManager::instance().save_tab_state("title/" + id, {{"title", title}});
}

QString DockScreenRouter::load_tab_title(const QString& id) const {
    const auto state = SessionManager::instance().load_tab_state("title/" + id);
    return state.value("title").toString();
}

// ── Screen state persistence (IStatefulScreen opt-in) ────────────────────────

void DockScreenRouter::save_screen_state(const QString& id) {
    auto* screen = screens_.value(id, nullptr);
    if (!screen)
        return;
    auto* stateful = dynamic_cast<screens::IStatefulScreen*>(screen);
    if (!stateful)
        return;
    ScreenStateManager::instance().save_now(stateful);
}

void DockScreenRouter::save_all_screen_state() {
    for (auto it = screens_.cbegin(); it != screens_.cend(); ++it) {
        if (auto* stateful = dynamic_cast<screens::IStatefulScreen*>(it.value()))
            ScreenStateManager::instance().save_now(stateful);
    }
}

void DockScreenRouter::restore_screen_state(const QString& id) {
    auto* screen = screens_.value(id, nullptr);
    if (!screen)
        return;
    auto* stateful = dynamic_cast<screens::IStatefulScreen*>(screen);
    if (!stateful)
        return;
    ScreenStateManager::instance().restore(stateful);
}

void DockScreenRouter::apply_ads_theme() {
    // ADS's CSS (build_ads_qss on CDockManager) handles all ADS widget styling.
    // This function ensures tab widgets and labels don't have stale widget-level
    // QSS that could interfere with ADS's CSS cascade, and forces hidden tabs
    // visible (they can get stuck hidden after ensure_all_registered()).
    for (auto* dw : manager_->dockWidgetsMap()) {
        if (auto* tab = dw->tabWidget()) {
            if (!tab->styleSheet().isEmpty())
                tab->setStyleSheet(QString());
            if (tab->isHidden() && !dw->isClosed())
                tab->setVisible(true);
            for (auto* lbl : tab->findChildren<QLabel*>()) {
                if (!lbl->styleSheet().isEmpty())
                    lbl->setStyleSheet(QString());
            }
        }
    }
}

} // namespace finterm
