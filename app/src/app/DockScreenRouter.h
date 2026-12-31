#pragma once
#include "core/symbol/SymbolGroup.h"

#include <QHash>
#include <QObject>
#include <QPointer>

#include <DockManager.h>
#include <DockWidget.h>
#include <functional>

namespace finterm::ui {
class GroupBadge;
}

namespace finterm {

class IGroupLinked;
struct SymbolRef;

/// ADS-aware screen router. Each screen is wrapped in a CDockWidget that can be
/// docked, tabbed, floated, or auto-hidden.
///
/// Lazy loading: factories are stored and only called when a screen is first
/// navigated to (or when ensure_all_registered() pre-creates placeholders for
/// state restore).
class DockScreenRouter : public QObject {
    Q_OBJECT
  public:
    /// Persist state for EVERY materialised stateful screen.
    ///
    /// Per-screen saving is driven by visibilityChanged(false), which never
    /// fires for the screen that is on top when the app quits — so the view the
    /// user was actually looking at was the one view that never came back.
    /// Called from MainWindow::closeEvent.
    void save_all_screen_state();

    using ScreenFactory = std::function<QWidget*()>;

    explicit DockScreenRouter(ads::CDockManager* manager, QObject* parent = nullptr);

    /// Register a pre-built screen (eager — lightweight screens).
    void register_screen(const QString& id, QWidget* screen);

    /// Register a factory that creates the screen on first navigation (lazy).
    void register_factory(const QString& id, ScreenFactory factory);

    /// Navigate to a screen: ensures the dock widget exists, shows it, and
    /// brings it to the front. Creates from factory on first access.
    /// exclusive: all other screens are closed first ("this screen alone");
    /// otherwise the screen is ADDED as a pane of the current view (grid fill:
    /// perspectives, the panel menu). No default — "add a pane" must be asked
    /// for; a caller that means "take me to X" wants go_to().
    void navigate(const QString& id, bool exclusive, bool with_view = false);

    /// Open `primary` alone, then split `secondary` alongside it (side-by-side).
    void add_alongside(const QString& primary, const QString& secondary);

    /// Open `id` alongside the currently-focused dock area, splitting on the
    /// requested side (default: Right → side-by-side, splitter handle
    /// vertical, panes arranged left-right). Use this for intent-based
    /// "open this next to what I'm looking at" gestures (e.g. right-click
    /// "Open in Equity Research" from a holdings list). Bypasses the
    /// panel_count_ math used by navigate(), which can drift to "place
    /// below" after multi-screen sessions.
    ///
    /// If `id` is already open in the layout: no new placement — just raise
    /// + focus the existing tab. Preserves the user's current split.
    /// If nothing is open yet: opens `id` as the sole screen.
    ///
    /// `anchor` pins the split to a specific dock area; when null, the
    /// currently-focused area is looked up at placement time. Pass it when
    /// the anchor was chosen BEFORE materializing the screen — widget
    /// construction can move focus (e.g. a search field calling setFocus),
    /// and a post-construction lookup would then split a different area.
    void split_alongside(const QString& id, ads::DockWidgetArea side = ads::RightDockWidgetArea,
                         ads::CDockAreaWidget* anchor = nullptr);

    /// Open `id` next to the panel the user is working in: splits the focused
    /// dock area along its longer axis (right of a wide panel, below a tall
    /// one). Falls back to navigate()'s 2x2 grid when nothing has focus yet.
    /// Used by the Component Browser (Ctrl+K), whose fixed grid used to drop
    /// the new panel in the lower-left regardless of where the user was.
    /// If `id` is already open, just raises it.
    void open_beside_focused(const QString& id);

    /// Show `id` to the RIGHT of `anchor_id`'s panel, keeping `anchor_id` in
    /// view: opens it there if closed; if it is a tab in the anchor's own
    /// area (where raising it would cover the anchor), moves it beside; if it
    /// is already in another area, just raises it there. For list → detail
    /// screens (Screener → Equity Research).
    void show_beside(const QString& id, const QString& anchor_id);

    /// Undo show_beside: close `id` if it sits DIRECTLY to the right of
    /// `anchor_id`'s area, alone in its own area, so the anchor gets the room
    /// back. Anywhere else (tabbed with other screens, a column further away,
    /// below, floating, closed) it is left alone: the reader put it there.
    /// Returns whether it closed it.
    bool hide_beside(const QString& id, const QString& anchor_id);

    /// Build a layout-restored lazy screen (no raise, no focus change) so its
    /// EventBus subscriptions exist before something is published to it.
    void ensure_built(const QString& id) {
        if (is_open(id))
            materialize_screen(id);
    }

    /// Build a screen ahead of its first navigation, open or not (no raise,
    /// no focus change). For the home screen: a session reopened on another
    /// screen used to build the Dashboard on the click — 0.8–1.4 s with
    /// nothing painted (FFmpeg init for the video tile plus every tile),
    /// read as "the indices take seconds to load" although their quotes were
    /// already in the hub. Its tiles subscribe on show, so a pre-built,
    /// hidden Dashboard costs nothing after construction.
    void prebuild(const QString& id) {
        if (dock_widgets_.contains(id))
            materialize_screen(id);
    }

    /// True if `id`'s dock widget is currently part of the visible layout
    /// (exists, not closed, has a dock area). Use this to decide whether
    /// a "navigate to X" gesture should preserve the split (raise) or
    /// take over the layout (navigate exclusively).
    bool is_open(const QString& id) const;

    /// Raise an already-open screen to the front of its dock area without
    /// changing the layout. No-op if `id` isn't currently open — the
    /// caller should decide whether to navigate() or split_alongside()
    /// in that case.
    void raise(const QString& id);

    /// Close all panels except `primary`, which fills the full area.
    void remove_screen(const QString& primary);

    /// Close current panel and open `secondary` in its place (full area).
    void replace_screen(const QString& primary, const QString& secondary);

    /// Returns the currently focused/active screen id.
    QString current_screen_id() const { return current_id_; }

    /// Re-derive the current screen from what the dock actually shows (the
    /// focused panel, else the current tab of the first open area) and emit
    /// screen_changed if it differs. For layouts that appear without a
    /// navigate() — a restored or pre-login layout, a tab clicked in ADS — so
    /// the top nav highlight does not stay on a screen that is not shown.
    void sync_current_from_view();

    /// Pre-create CDockWidgets (with placeholder content) for ALL registered
    /// factories. Required before calling CDockManager::restoreState() since
    /// ADS needs all dock widgets to exist by objectName.
    void ensure_all_registered();

    /// Seed current_primary_id_ at startup so the very first nav-away
    /// after a restart fires the layout-snapshot save. Without this, a
    /// restart that successfully restores Portfolio+ER alongside would
    /// nevertheless lose ER on the first switch to another primary —
    /// the save block guards on a non-empty current_primary_id_, which
    /// only gets populated inside navigate(). Caller is MainWindow,
    /// reading SessionManager::last_primary_screen() after restoreState.
    void set_current_primary_id(const QString& id) { set_primary(id); }

    /// A tab-bar click / "go to". The tab already on: its view stays (the
    /// panes beside it are part of it). Any other: its view as it was left.
    /// navigate(id, true) itself is "this screen alone" (the command bar's
    /// replace, perspectives) — what the user then leaves is that tab's view.
    void open_tab(const QString& id);
    /// "Take me to X" from anywhere but the tab bar (command bar, links, help,
    /// MCP, a workspace): X already on screen — a pane beside the tab — is
    /// raised where it is; otherwise X's tab opens, its view as it was left.
    /// Never adds X as a pane of the view the user is on.
    void go_to(const QString& id);
    /// The screen whose tab holds `id`: FUTURES is a page of MARKETS, SOCIAL
    /// (the weekly brief) of NEWS, BACKTESTING of STRATEGY ("algo_trading"),
    /// QUANTLIB of QUANT LAB ("ai_quant_lab"); any other screen is its own.
    static QString host_of(const QString& id);
    /// When the tab's own screen is no longer open, the screen in front of
    /// what is left becomes the tab.
    void reassign_primary_if_closed();
    /// Each tab's own arrangement persists per window: load what was saved
    /// (a tab left with panes beside it) — reopened by restoreState the first
    /// time the tab is visited — and save from now on.
    /// `use_saved` false (the window's dock layout did not restore — a
    /// version change, a reset): what was saved is stale and dropped. The
    /// `shown_tab`'s saved view is dropped too: the restored window is it.
    void load_tab_layouts(int window_id, bool use_saved, const QString& shown_tab);

    /// The tab the user is on (the screen last navigated to exclusively).
    /// Panes opened beside it — Equity Research beside Portfolio — belong to
    /// its view; they are not the tab.
    QString primary_id() const { return current_primary_id_; }

    /// Find an existing dock widget by screen id, or nullptr.
    ads::CDockWidget* find_dock_widget(const QString& id) const;

    /// Cycle focus between all currently-open dock widgets in this manager.
    /// Wraps at either end. No-op if fewer than 2 panels are open.
    /// `forward = true` moves to the next panel in open order; false moves back.
    void cycle_focused_panel(bool forward);

    /// Duplicate an open dock widget into a new tab. Only works for screens
    /// that were registered via register_factory() — eagerly-registered
    /// screens use a single widget instance and cannot be duplicated. The
    /// new tab gets a synthetic id `<base>#dup<N>` so it doesn't collide in
    /// QSettings. If the source screen implements IStatefulScreen, its
    /// save_state() is applied to the duplicate via restore_state() so the
    /// duplicate starts in the same view (e.g. same ticker loaded in
    /// EquityResearch, same watchlist selected in WatchlistScreen).
    /// Returns the new dock widget or nullptr on failure.
    ads::CDockWidget* duplicate_panel(const QString& id);

  signals:
    /// The pane in front changed (focus, a pane opened beside, a raise): the
    /// window title, last screen, keyboard cycling.
    void screen_changed(const QString& id);
    /// The tab changed — what the tab bar highlights. Opening a pane beside
    /// the tab does NOT change it (the old tab bar followed screen_changed,
    /// lit RESEARCH for ER opened beside Portfolio, and the click back on
    /// PORTFOLIO then closed ER).
    void primary_changed(const QString& id);

  protected:
    bool eventFilter(QObject* obj, QEvent* event) override;

  private:
    ads::CDockManager* manager_ = nullptr;
    QHash<QString, ads::CDockWidget*> dock_widgets_;
    QHash<QString, QWidget*> screens_;        // materialized screen widgets
    QHash<QString, ScreenFactory> factories_; // pending lazy factories
    QString current_id_;

    // Grid layout tracking — stores the dock area for each grid position.
    // Populated as panels are opened (up to 4), used to place the next panel
    // correctly (2x2 grid default). Cleared when exclusive navigation resets.
    ads::CDockAreaWidget* grid_top_left_ = nullptr;
    ads::CDockAreaWidget* grid_top_right_ = nullptr;
    ads::CDockAreaWidget* grid_bottom_left_ = nullptr;
    ads::CDockAreaWidget* grid_bottom_right_ = nullptr;
    int panel_count_ = 0; // number of currently open panels

    // Per-primary layout snapshots. When the user navigates exclusively from
    // primary A to primary B, we snapshot the ADS dock layout under "A"; when
    // they later navigate exclusively back to A, we restoreState() from that
    // blob so any panes that were alongside A last session (e.g. an ER
    // split next to Portfolio) come back. In-memory only — the existing
    // SessionManager::save_dock_layout already handles cross-restart state
    // for whichever primary was active at quit.
    //
    // restoreState() is the slow path: it rebuilds the splitter tree and
    // re-parents every screen, and a re-parent re-polishes the whole subtree
    // against its stylesheets (3-5 s for Portfolio + ER). An exclusive
    // navigate only CLOSES the other panes, and ADS keeps a closed pane's
    // area hidden in place, so the arrangement is usually still there:
    // `panes` records which dock widget sat in which area, and coming back
    // just re-opens them. restoreState() runs only when that no longer holds.
    //
    // Each tab is a view of its own: a pane beside it (ER beside Portfolio)
    // stays part of it even while that pane is a tab of its own elsewhere
    // (RESEARCH): coming back to Portfolio shows Portfolio + ER as left. Only
    // tab clicks and "go to" (open_tab) bring a view back; navigate(id, true)
    // from the command bar's replace, perspectives and the like is that
    // screen alone.
    //
    // Across a restart a tab's view is kept as its splitter tree of open
    // areas (SessionManager tab_layouts: "V(H({portfolio},{equity_research|news}),{dashboard})",
    // each area's screens front tab first) and rebuilt around the tab's own
    // area with split_alongside — never restoreState(), the multi-second
    // path. Splitter sizes are not kept (even splits).
    struct PrimaryLayout {
        QByteArray state;
        QVector<QPair<QPointer<ads::CDockWidget>, QPointer<ads::CDockAreaWidget>>> panes;
        QVector<QPointer<ads::CDockWidget>> current_tabs; // each area's front tab
        QString tree;                                     // the persisted form (from a previous session: panes empty)
    };
    QString current_primary_id_;
    /// After its host is shown: brings a moved page (host_of) to the front.
    void show_page(const QString& id);
    void set_primary(const QString& id);
    int tab_store_window_ = -1; ///< -1: tab layouts not persisted (load_tab_layouts not called)
    void store_tab_layout(const QString& tab, const QString& tree);
    QString open_tree() const; ///< the window's open areas as a splitter tree ("" when one area)
    void reopen_tree(const QString& primary, const QString& tree);
    QHash<QString, PrimaryLayout> layout_snapshots_;

    // The snapshot for `id` when its panes still sit, closed, in the areas
    // they were left in — i.e. re-opening them reproduces the layout.
    const PrimaryLayout* reopenable_layout(const QString& id, ads::CDockWidget* primary) const;

    ads::CDockWidget* create_dock_widget(const QString& id);
    void materialize_screen(const QString& id);

    // ── Symbol group linking ──────────────────────────────────────────────────
    // If `screen` (or one of its descendants) implements IGroupLinked, wraps
    // it in a thin container with a top-bar GroupBadge and wires the badge to
    // SymbolContext. Returns the container (or `screen` itself if no linking
    // is supported). Safe to call once per materialised screen.
    QWidget* wrap_with_group_badge(const QString& id, QWidget* screen);

    // Inserts a GroupBadge at index 0 of the CDockWidgetTab's layout (next to
    // the title label / close button). Idempotent — safe to call multiple
    // times for the same id. Called from create_dock_widget once the tab is
    // built, and from materialize_screen if the linked-pointer was discovered
    // after the tab existed.
    void attach_group_badge_to_tab(const QString& id, QWidget* screen);

    // The IGroupLinked* for each screen id, so SymbolContext signals can be
    // routed back. Held as raw pointer since lifetime matches the wrapped
    // QWidget in screens_, which we already manage.
    QHash<QString, IGroupLinked*> group_linked_;
    QHash<QString, QPointer<ui::GroupBadge>> group_badges_;

    void on_group_symbol_changed_external(finterm::SymbolGroup g, const finterm::SymbolRef& ref, QObject* source);
    /// Apply theme colors directly to all CDockAreaTitleBar and CDockWidgetTab
    /// widgets. Called after any addDockWidget() call since those create new
    /// QFrame-derived widgets that the app-level QFrame rule overrides.
    void apply_ads_theme();
    void after_layout_change(); // theme + panel-count bookkeeping after a dock move

  public:
    /// Map a screen id to its human-readable title.
    static QString title_for_id(const QString& id);

  private:
    /// Persist and restore a user-edited tab title (separate from screen state).
    void save_tab_title(const QString& id, const QString& title);
    QString load_tab_title(const QString& id) const;

    /// Save/restore IStatefulScreen state for a materialized screen widget.
    void save_screen_state(const QString& id);
    void restore_screen_state(const QString& id);

    /// Phase 12 — build + show the right-click tab context menu at the given
    /// global position for the given dock widget id. Public so callers outside
    /// the router can trigger it (e.g. a "menu" key or toolbar action), but
    /// primarily invoked from the event filter on the tab widget.
  public:
    void show_tab_context_menu(const QString& id, const QPoint& global_pos);
};

} // namespace finterm
