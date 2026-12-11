#pragma once
#include "screens/dashboard/canvas/GridLayout.h"
#include "screens/dashboard/canvas/PlaceholderOverlay.h"
#include "screens/dashboard/canvas/WidgetTile.h"
#include "ui/theme/ThemeTokens.h"

#include <QTimer>
#include <QWidget>

#include <optional>

namespace finterm::screens {

struct WidgetMeta;

/// Absolute-positioned canvas — react-grid-layout port.
/// 12 columns, drag from title bar, resize from bottom-right, vertical compaction.
class DashboardCanvas : public QWidget {
    Q_OBJECT
  public:
    explicit DashboardCanvas(QWidget* parent = nullptr);
    ~DashboardCanvas() override;

    void load_layout(const GridLayout& layout);
    /// The layout as designed (canonical columns) — what is saved. A narrow
    /// viewport's temporary refit is never persisted as the user's design.
    GridLayout current_layout() const;
    void apply_template(const QString& template_id);
    void add_widget(const QString& widget_type_id);
    void remove_widget(const QString& instance_id);
    void set_row_height(int px);
    /// Scale row_h so tiles fill vp_h exactly. Only expands — never shrinks
    /// below the current row_h or the minimum (36px). Called by DashboardScreen
    /// on every viewport resize so the dashboard always fills the window.
    void fit_rows_to_viewport(int vp_h);
    /// fit_rows_to_viewport() also SHRINKS rows to fit (Markets screens: a
    /// screen is meant to be read without scrolling).
    void set_fit_exact(bool on) { fit_exact_ = on; }

  signals:
    void layout_changed(GridLayout layout);
    void widget_count_changed(int count);

  protected:
    void resizeEvent(QResizeEvent* e) override;
    void paintEvent(QPaintEvent* e) override;
    void showEvent(QShowEvent* e) override;

  private slots:
    void on_drag_started(WidgetTile* tile, QPoint canvas_pos);
    void on_drag_moved(WidgetTile* tile, QPoint canvas_pos);
    void on_drag_released(WidgetTile* tile, QPoint canvas_pos);
    void on_resize_started(WidgetTile* tile, QPoint canvas_pos);
    void on_resize_moved(WidgetTile* tile, QPoint canvas_pos);
    void on_resize_released(WidgetTile* tile);
    void on_tile_close(WidgetTile* tile);
    void on_scroll_tick();

  private:
    void apply_bg();
    void reflow_tiles(bool animate = false);
    void update_canvas_height();
    void update_placeholder(const GridCell& cell);
    void hide_placeholder();
    void connect_tile(WidgetTile* tile);
    WidgetTile* tile_for_id(const QString& instance_id) const;
    GridItem* item_for_id(const QString& instance_id);
    /// The least height of a widget, in this canvas's rows.
    int min_rows(const WidgetMeta& meta) const;
    /// The least row_h at which every tile still shows its title bar.
    int min_row_height() const;

    /// Emit layout_changed, keeping designed_items_ in step (see below).
    void notify_layout_changed(bool user_edit = false);

    GridLayout layout_;
    /// The arrangement as made at canonical_cols_. A narrow viewport refits
    /// a copy of it; widening back restores it exactly.
    QVector<GridItem> designed_items_;
    QVector<WidgetTile*> tiles_;
    PlaceholderOverlay* placeholder_ = nullptr;

    // Drag state
    WidgetTile* dragging_tile_ = nullptr;
    QPoint drag_offset_;
    GridCell ghost_cell_;
    GridLayout pre_drag_layout_;

    // Resize state
    WidgetTile* resizing_tile_ = nullptr;
    GridCell resize_origin_cell_;
    QPoint resize_offset_; // pointer -> the tile's bottom-right corner, when grabbed
    GridLayout pre_resize_layout_;
    /// The layout with tile `id` resized to `target` (others pushed down and
    /// packed up). On a fit-to-view canvas the page's rows are kept: a tile
    /// pushed past the last row gives up height instead, and nullopt when it
    /// cannot (the resize stops there).
    std::optional<QVector<GridItem>> resized_items(const QString& id, const GridCell& target) const;
    /// The layout with tile `id` dropped at `ghost` — what a drag shows while
    /// moving and commits on release (the same function: they cannot differ).
    std::optional<QVector<GridItem>> dragged_items(const QString& id, const GridCell& ghost) const;

    // Auto-scroll during drag
    QTimer* scroll_timer_ = nullptr;
    QPoint last_drag_canvas_pos_;

    // Debounce rapid resize events (e.g. ADS splitter drag).
    // Column recalculation and compaction only happen after the timer fires,
    // preventing layout destruction during transient width changes.
    QTimer* resize_timer_ = nullptr;
    int pending_resize_w_ = 0;

    // The column count the user last explicitly set (via load/apply/drag).
    // Responsive shrink is allowed, but we restore this when width permits.
    int canonical_cols_ = 12;
    bool fit_exact_ = false;

    finterm::ui::ThemeTokens tokens_{};
    QString applied_bg_; // background apply_bg() last applied (skip if unchanged)
};

} // namespace finterm::screens
