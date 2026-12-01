#pragma once
#include "ai_chat/AiChatBubble.h"

#include <QMainWindow>
#include <QStackedWidget>
#include <QTimer>

class QScreen;
class QToolBar;

namespace ads {
class CDockManager;
}
namespace finterm {
class DockScreenRouter;
}
namespace finterm::ui {
class DockToolBar;
class DockStatusBar;
class PushpinBar;
class TabBar;
} // namespace finterm::ui
namespace finterm::screens {
class LockScreen;
class WorkbenchScreen;
} // namespace finterm::screens

namespace finterm {

class MainWindow : public QMainWindow {
    Q_OBJECT
  public:
    /// @param window_id  Unique id for this window instance (0 = primary, 1+ = secondary).
    ///                   Primary restores saved geometry; secondary uses smart placement.
    explicit MainWindow(int window_id = 0, QWidget* parent = nullptr);

    int window_id() const { return window_id_; }

    /// Returns the next unique window ID (thread-safe via Qt UI thread only).
    /// The allocator is seeded from saved state on first call so that IDs
    /// never collide with orphaned saved layouts from a previous session.
    static int next_window_id();

    /// Screen router used by this window. Exposed so WindowCycler can ask
    /// the currently-focused window to cycle its own panels.
    DockScreenRouter* dock_router() const { return dock_router_; }

    /// Relocate this window to the given QScreen, preserving maximised /
    /// fullscreen state and clamping size to the target's available area.
    /// Called by WindowCycler for the Ctrl+Shift+N series of shortcuts.
    void move_to_screen(QScreen* target);

    /// Apply / clear Qt::WindowStaysOnTopHint. Handles the Qt requirement
    /// that the window be re-shown after toggling the flag. Persists the
    /// state per-window in SessionManager. Safe to call with the current
    /// state (no-op). Also called from Phase 12's right-click context menu.
    void set_always_on_top(bool on);

  protected:
    void closeEvent(QCloseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;

  private:
    QStackedWidget* stack_ = nullptr;
    QStackedWidget* auth_stack_ = nullptr;
    QWidget* login_page_ = nullptr;    ///< auth_stack_ page: LoginScreen
    QWidget* register_page_ = nullptr; ///< auth_stack_ page: RegisterScreen

    int window_id_ = 0;

    // ADS dock system
    ads::CDockManager* dock_manager_ = nullptr;
    DockScreenRouter* dock_router_ = nullptr;
    ui::DockToolBar* dock_toolbar_ = nullptr;
    ui::DockStatusBar* dock_status_bar_ = nullptr;
    ui::PushpinBar* pushpin_bar_ = nullptr;
    QToolBar* pushpin_toolbar_ = nullptr; // outer QToolBar that hosts pushpin_bar_
    ui::TabBar* tab_bar_ = nullptr;

    // View state
    bool focus_mode_ = false;
    bool always_on_top_ = false;
    bool locked_ = false;             ///< True while lock/PIN screen is active — blocks navigation.
    bool pin_gate_cleared_ = false;   ///< Set once the user has passed the PIN gate this session.
    bool signed_in_with_pin_ = false; ///< The PIN was just typed on the sign-in screen (it unlocks).
                                      ///< Prevents subsequent auth_state_changed events (profile
                                      ///< refresh, subscription fetch, focus refresh) from
                                      ///< re-locking the terminal. Reset on lock / logout.
    bool boot_prefetched_ = false;    ///< guard: the boot cache-warm runs once, after unlock.
    AiChatBubble* chat_bubble_ = nullptr;

    // Debounced persistence of dock layout on add/replace/remove via command bar.
    // Without this, layout changes only survive clean shutdown (closeEvent),
    // so a crash or kill loses the user's dock setup.
    QTimer* dock_layout_save_timer_ = nullptr;
    void schedule_dock_layout_save();

    // AI Workbench (Track 13)
    screens::WorkbenchScreen* workbench_screen_ = nullptr;
    bool workbench_mode_ = false;

    // Lock/PIN screen
    screens::LockScreen* lock_screen_ = nullptr;

    void setup_auth_screens();
    void setup_docking_mode();
    void setup_dock_screens();
    /// Deferred FUTURES/PORTFOLIO cache warm. No-ops while the terminal is
    /// locked so the ~20s yfinance hydration doesn't starve PIN entry;
    /// on_terminal_unlocked() re-invokes it once the user is in. Runs once
    /// (guarded by boot_prefetched_).
    void try_boot_prefetch();
    void on_auth_state_changed();
    void toggle_workbench();
    void show_lock_screen();
    void show_lock_overlay(); // show lock screen as overlay; shell stays at index 1
    void hide_lock_overlay(); // hide overlay; no page switch needed
    void on_terminal_unlocked();
    /// Ask before signing out. The toolbar LOGOUT button sits directly under
    /// the window-manager controls, so a stray click used to log the user
    /// out with no confirmation.
    void confirm_and_logout();
    void save_screenshot();
    void update_window_title();
    /// Show or hide the toolbar/status bar shell (hidden during auth screens).
    void set_shell_visible(bool visible);
    /// Settings › Appearance › Ticker Bar: the banner row (tape + pins) shown.
    static bool banner_enabled();
    /// After sign-in / unlock: a window with no screen open starts on DASHBOARD.
    void show_default_screen_if_empty();
    /// Show the given auth_stack_ page and hide the privileged shell.
    /// All login/register/info transitions go through here.
    void enter_auth_stack(QWidget* page);

    // Info screens stack (Contact, Terms, Privacy, Trademarks, Help)
    QStackedWidget* info_stack_ = nullptr;

  private slots:
    void show_login();
    void show_register();
    void show_info_contact();
    void show_info_terms();
    void show_info_privacy();
};

} // namespace finterm
