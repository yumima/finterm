#pragma once
#include <QJsonObject>
#include <QRect>
#include <QString>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <optional>

namespace finterm::screens {

// ── Grid coordinate types ─────────────────────────────────────────────────────

struct GridCell {
    int x = 0; // column index [0, cols)
    int y = 0; // row index    [0, inf)
    int w = 4; // column span  [1, cols]
    int h = 4; // row span     [1, inf)
    int min_w = 2;
    // One row as authored (60 px). Widgets whose content
    // needs less height than their default were otherwise stuck with a blank
    // band the user could never drag away; the grid no longer vetoes a shrink,
    // and content that can't fit is simply clipped.
    int min_h = 1;

    bool operator==(const GridCell& o) const { return x == o.x && y == o.y && w == o.w && h == o.h; }
};

struct GridItem {
    QString id;          // widget type id, e.g. "indices"
    QString instance_id; // unique UUID per tile
    GridCell cell;
    bool is_static = false;
    QJsonObject config; // per-instance widget config (broker, account, symbol, …)
};

struct GridLayout {
    QVector<GridItem> items;
    int cols = 12;
    int row_h = 60; // px per row as authored (see row_div)
    int margin = 4; // px gap between tiles
    /// A fit-to-view canvas (a MARKETS page): the rows the view is divided
    /// into. Resizing a tile within them changes no other tile's size; only
    /// content running past them adds rows. 0 = as many as the tiles use.
    int rows = 0;
    /// How many grid rows one authored row of row_h px is cut into. Templates
    /// and layouts saved before this are whole rows (1); a canvas works in
    /// kRowDiv, so a tile can be sized finer than a 60 px row — up to 200 px
    /// on a fitted page, where a two-row tile could only be halved. The gap is
    /// part of the cut (a tile of `row_div` rows is exactly row_h px), so
    /// converting a layout moves nothing.
    int row_div = 1;
};

inline constexpr int kRowDiv = 8;

/// `l` in grid rows of 1/div: the same pixels.
inline GridLayout with_row_div(GridLayout l, int div) {
    const int from = std::max(1, l.row_div);
    if (from == div)
        return l;
    auto conv = [&](int v) { return int(std::lround(double(v) * div / from)); };
    for (auto& it : l.items) {
        const int bottom = conv(it.cell.y + it.cell.h);
        it.cell.y = conv(it.cell.y);
        it.cell.h = std::max(1, bottom - it.cell.y);
        it.cell.min_h = std::max(1, conv(it.cell.min_h));
    }
    l.rows = conv(l.rows);
    l.row_div = div;
    return l;
}

// ── Pure math helpers ─────────────────────────────────────────────────────────

/// px from one grid row to the next, gap included. Fractional: the rows of a
/// fitted page share the view's height.
inline double row_pitch(int row_h, int margin, int row_div = 1) {
    return double(row_h + margin) / std::max(1, row_div);
}

/// Convert grid coords -> pixel rect inside a container of given width.
inline QRect grid_to_rect(const GridCell& c, int cols, int container_w, int row_h, int margin, int row_div = 1) {
    if (cols <= 0 || container_w <= 0)
        return {};
    const int total_margin = margin * (cols + 1);
    const int col_w = (container_w - total_margin) / cols;
    const int px_x = margin + c.x * (col_w + margin);
    const double pitch = row_pitch(row_h, margin, row_div);
    // Both edges from the top of the page: tiles ending on the same row line up.
    const int px_y = margin + int(std::lround(c.y * pitch));
    const int px_w = c.w * col_w + (c.w - 1) * margin;
    const int px_h = int(std::lround((c.y + c.h) * pitch)) - px_y;
    return QRect(px_x, px_y, std::max(px_w, 1), std::max(px_h, 1));
}

/// Convert pixel rect -> grid coords. Clamps to valid range.
inline GridCell rect_to_grid(const QRect& r, int cols, int container_w, int row_h, int margin, int min_w = 1,
                             int min_h = 1, int row_div = 1) {
    if (cols <= 0 || container_w <= 0)
        return {};
    const int total_margin = margin * (cols + 1);
    const int col_w = (container_w - total_margin) / cols;
    if (col_w <= 0)
        return {};

    GridCell c;
    c.x = std::max(0, (r.x() - margin + col_w / 2) / (col_w + margin));
    const double pitch = row_pitch(row_h, margin, row_div);
    c.y = std::max(0, int(std::lround((r.y() - margin) / pitch)));
    c.w = std::max(1, (r.width() + margin / 2) / (col_w + margin));
    c.h = std::max(1, int(std::lround((r.height() + margin) / pitch)));

    c.x = std::min(c.x, cols - 1);
    c.w = std::max(min_w, std::min(c.w, cols - c.x));
    c.h = std::max(min_h, c.h);
    return c;
}

/// The row nearest to `y` px where another tile starts or ends (`edges`), when
/// one is within `reach` px; else the nearest grid row. What makes tiles line
/// up without counting rows.
inline int snap_row(double y, const QVector<int>& edges, double pitch, double reach) {
    int best = -1;
    double best_d = reach;
    for (int e : edges) {
        const double d = std::abs(e * pitch - y);
        if (d <= best_d) {
            best_d = d;
            best = e;
        }
    }
    return best >= 0 ? best : std::max(0, int(std::lround(y / pitch)));
}

/// True if two grid cells overlap.
inline bool cells_overlap(const GridCell& a, const GridCell& b) {
    return a.x < b.x + b.w && a.x + a.w > b.x && a.y < b.y + b.h && a.y + a.h > b.y;
}

/// Vertical compaction — pack all items upward. Takes FIRST (lowest) valid y.
inline QVector<GridItem> compact_vertical(QVector<GridItem> items) {
    std::stable_sort(items.begin(), items.end(), [](const GridItem& a, const GridItem& b) {
        return a.cell.y != b.cell.y ? a.cell.y < b.cell.y : a.cell.x < b.cell.x;
    });

    QVector<GridItem> placed;
    placed.reserve(items.size());

    for (auto item : items) {
        if (item.is_static) {
            placed.append(item);
            continue;
        }
        int best_y = item.cell.y;
        for (int try_y = 0; try_y <= item.cell.y; ++try_y) {
            GridCell candidate = item.cell;
            candidate.y = try_y;
            bool fits = true;
            for (const auto& p : placed) {
                if (p.instance_id != item.instance_id && cells_overlap(candidate, p.cell)) {
                    fits = false;
                    break;
                }
            }
            if (fits) {
                best_y = try_y;
                break;
            }
        }
        item.cell.y = best_y;
        placed.append(item);
    }
    return placed;
}

/// Find first available position for a widget of size (w, h).
inline GridCell find_first_fit(const QVector<GridItem>& items, int w, int h, int cols) {
    for (int row = 0; row < 1000; ++row) {
        for (int col = 0; col <= cols - w; ++col) {
            GridCell candidate{col, row, w, h};
            bool ok = true;
            for (const auto& item : items) {
                if (cells_overlap(candidate, item.cell)) {
                    ok = false;
                    break;
                }
            }
            if (ok)
                return candidate;
        }
    }
    return {0, 0, w, h};
}

/// Swap positions: when dragged tile lands on another, swap their positions.
/// For tiles that don't directly collide with the moving tile, push down.
inline QVector<GridItem> resolve_collisions_with_swap(QVector<GridItem> items, const GridItem& moving) {
    // Find the item most overlapped by the moving item
    QString swap_id;
    int max_overlap = 0;
    for (const auto& item : items) {
        if (item.instance_id == moving.instance_id || item.is_static)
            continue;
        if (cells_overlap(item.cell, moving.cell)) {
            int ox = std::min(item.cell.x + item.cell.w, moving.cell.x + moving.cell.w) -
                     std::max(item.cell.x, moving.cell.x);
            int oy = std::min(item.cell.y + item.cell.h, moving.cell.y + moving.cell.h) -
                     std::max(item.cell.y, moving.cell.y);
            int area = ox * oy;
            if (area > max_overlap) {
                max_overlap = area;
                swap_id = item.instance_id;
            }
        }
    }

    if (!swap_id.isEmpty()) {
        // Find the original position of the moving item to swap
        GridCell moving_original;
        for (const auto& item : items) {
            if (item.instance_id == moving.instance_id) {
                moving_original = item.cell;
                break;
            }
        }

        // Swap: the collided item takes the original position of the moving item
        for (auto& item : items) {
            if (item.instance_id == swap_id) {
                item.cell.x = moving_original.x;
                item.cell.y = moving_original.y;
                break;
            }
        }
    }

    // Push down any remaining collisions (non-swap items)
    bool changed = true;
    int passes = 0;
    while (changed && passes++ < static_cast<int>(items.size()) * 2 + 2) {
        changed = false;
        for (auto& item : items) {
            if (item.instance_id == moving.instance_id || item.is_static)
                continue;
            if (cells_overlap(item.cell, moving.cell)) {
                item.cell.y = moving.cell.y + moving.cell.h;
                changed = true;
            }
            for (const auto& other : items) {
                if (other.instance_id == item.instance_id || other.instance_id == moving.instance_id)
                    continue;
                if (cells_overlap(item.cell, other.cell)) {
                    int new_y = std::max(other.cell.y + other.cell.h, item.cell.y);
                    if (new_y != item.cell.y) {
                        item.cell.y = new_y;
                        changed = true;
                    }
                }
            }
        }
    }
    return items;
}

/// Push-down collision resolution (for resize — no swapping).
inline QVector<GridItem> resolve_collisions(QVector<GridItem> items, const GridItem& moving) {
    bool changed = true;
    int passes = 0;
    while (changed && passes++ < static_cast<int>(items.size()) * 2 + 2) {
        changed = false;
        for (auto& item : items) {
            if (item.instance_id == moving.instance_id || item.is_static)
                continue;
            if (cells_overlap(item.cell, moving.cell)) {
                item.cell.y = moving.cell.y + moving.cell.h;
                changed = true;
            }
            for (const auto& other : items) {
                if (other.instance_id == item.instance_id || other.instance_id == moving.instance_id)
                    continue;
                if (cells_overlap(item.cell, other.cell)) {
                    int new_y = std::max(other.cell.y + other.cell.h, item.cell.y);
                    if (new_y != item.cell.y) {
                        item.cell.y = new_y;
                        changed = true;
                    }
                }
            }
        }
    }
    return items;
}

/// Compute responsive column count based on container width.
inline int responsive_cols(int container_w) {
    if (container_w < 600)
        return 6; // small: 2 widgets per row (each w=3 in 6-col grid)
    if (container_w < 1000)
        return 9; // medium: 3 widgets
    return 12;    // large: 3-4 widgets (standard)
}

/// Re-fit a layout to `cols` columns: clamp each tile's width and x, then
/// push any tile that now collides with one already placed DOWN until it
/// fits, and compact. Clamping alone (the old path) left tiles that were side
/// by side in 12 columns stacked on top of each other in 9 — x is clamped
/// leftwards into its neighbour, and vertical compaction never separates two
/// tiles on the same rows.
inline QVector<GridItem> refit_to_cols(QVector<GridItem> items, int cols) {
    if (cols <= 0)
        return items;
    std::stable_sort(items.begin(), items.end(), [](const GridItem& a, const GridItem& b) {
        return a.cell.y != b.cell.y ? a.cell.y < b.cell.y : a.cell.x < b.cell.x;
    });
    QVector<GridItem> placed;
    placed.reserve(items.size());
    for (auto item : items) {
        item.cell.w = std::max(1, std::min(item.cell.w, cols));
        item.cell.x = std::max(0, std::min(item.cell.x, cols - item.cell.w));
        if (!item.is_static) {
            auto collides = [&]() {
                for (const auto& p : placed)
                    if (cells_overlap(item.cell, p.cell))
                        return true;
                return false;
            };
            while (collides())
                ++item.cell.y;
        }
        placed.append(item);
    }
    return compact_vertical(placed);
}

/// A fit-to-view page keeps its rows when a tile grows: a tile pushed past
/// the last row gives up height (down to `floor_rows`, or its minimum if larger)
/// rather than adding a row — re-fitting the rows to taller content shrank
/// every tile on the page. nullopt when that cannot be done (the growing tile
/// itself, or a tile pushed too far): the resize stops at the last fit.
inline std::optional<QVector<GridItem>> keep_within_rows(QVector<GridItem> items, const QString& growing_id, int rows,
                                                         int floor_rows = 2) {
    if (rows <= 0)
        return items;
    for (auto& it : items) {
        if (it.cell.y + it.cell.h <= rows)
            continue;
        const int floor = std::max(it.cell.min_h, std::min(floor_rows, it.cell.h));
        if (it.instance_id == growing_id || it.is_static || rows - it.cell.y < floor)
            return std::nullopt;
        it.cell.h = rows - it.cell.y;
    }
    return items;
}

/// Maximum row bottom edge across all items.
inline int max_row(const QVector<GridItem>& items) {
    int m = 0;
    for (const auto& i : items)
        m = std::max(m, i.cell.y + i.cell.h);
    return m;
}

/// A fit-to-view page fills the view: each tile grows down into the free rows
/// beneath it, to the page's last row (`rows`, or the lowest tile's bottom),
/// so no column ends short of the window's bottom edge. A tile stops at the
/// first tile below it; nothing moves sideways. Lowest tiles grow first, so a
/// wide tile above several narrow ones never takes their room. True when a
/// tile changed.
inline bool fill_down(QVector<GridItem>& items, int rows = 0) {
    const int last = std::max(rows, max_row(items));
    QVector<int> order(items.size());
    for (int i = 0; i < order.size(); ++i)
        order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&items](int a, int b) {
        return items[a].cell.y + items[a].cell.h > items[b].cell.y + items[b].cell.h;
    });
    bool changed = false;
    for (int i : order) {
        GridCell& c = items[i].cell;
        while (c.y + c.h < last) {
            GridCell next = c;
            next.h += 1;
            bool blocked = false;
            for (int j = 0; j < items.size() && !blocked; ++j)
                blocked = j != i && cells_overlap(next, items[j].cell);
            if (blocked)
                break;
            c = next;
            changed = true;
        }
    }
    return changed;
}

} // namespace finterm::screens
