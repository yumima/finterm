# finterm colours

The colour scheme of every menu, tab, button and heading. Follow it when you add or change a screen.
The values live in `app/src/ui/theme/ThemeManager.cpp`; screens read them through `ui::colors::…`
(`app/src/ui/theme/Theme.h`). Never write a hex value for a control in a screen.

## The idea

- **A page tab and an action button have a box.** They open another page or do something, and the box is
  what tells them from a label beside them.
- **An option has no box**: 1D 5D 1M, AREA LINE CANDLES, LOG SMA20, HIGH MED+ ALL, a news filter. It only
  changes what one panel shows. A row of short words with one in amber already reads as a choice.
- **A list has no boxes.** News items, TV channels, side menus, questions that unfold and search results
  are rows: a hairline between them, a fill under the mouse, amber with an amber left edge when open. The
  list itself shows that its rows can be clicked; a box round each one is only noise.
- No box either for the main top bar (DASHBOARD, MARKETS …), a link, a heading that folds its section, or
  a small ×, refresh or configure button.
- Clickable text is light; grey text is never clickable.
- **Amber means selected, or the one main action.** Nothing else is amber, except the small mark
  beside a heading.
- **Green and red mean something**: up, buy, connected; down, sell, stop, delete. They are not decoration.
- A page, module, country or data source has no colour of its own in its controls.

## Tokens

Contrast is against the panel background `#0a0a0a`. Text needs at least 4.5 to 1.

| Token | Value | Contrast | Use |
|---|---|---|---|
| `TEXT_PRIMARY` | `#e5e5e5` | 15.7 | Data, body text, headings, any control under the mouse |
| `TEXT_ACTION` | `#e5e5e5` | 15.7 | A tab, menu entry or button that is not selected |
| `TEXT_NAV` | `#c8c8c8` | 11.8 | A tab of the main top bar that is not open |
| `TEXT_SECONDARY` | `#8a8a8a` | 5.7 | Captions, field labels, column heads |
| `TEXT_TERTIARY` | `#7f7f7f` | 4.9 | Footnotes, units, sources |
| `TEXT_DIM` | `#666666` | 3.5 | Not available, and placeholders. Never for text to be read |
| `AMBER` | `#d97706` | 6.2 | Selected, the main action, focus, the heading mark |
| `AMBER_HOVER` | `#f28507` | | A filled amber button under the mouse. Not `AMBER_DIM`: dark text cannot be read on it |
| `TEXT_ON_ACCENT` | `#0a0a0a` | 6.2 on amber | Text on filled amber, green or red. White on amber would be 3.2 |
| `ACCENT_BG` | `#241600` | | Fill of a selected tab, menu entry or toggle |
| `POSITIVE` | `#16a34a` | 6.0 | Up, buy, connected |
| `NEGATIVE`, `DANGER` | `#e5403f` | 4.8 | Down, sell, stop, delete, error |
| `WARNING` | `#ca8a04` | 6.7 | Needs attention |
| `INFO` | `#3b82f6` | 5.4 | Information status |
| `CYAN` | `#0891b2` | 5.4 | A link that leaves finterm |
| `BORDER_ACTION` | `#626262` | 3.2 | Outline of a box. At least 3 to 1, or the box cannot be seen |
| `BG_ACTION` | `#1c1c1c` | | Fill of a box |
| `BG_ACTION_HOVER` | `#333333` | | A box, a row or a small button under the mouse |
| `BORDER_BRIGHT` | `#3a3a3a` | | Dividers and scroll bars. Never the outline of a control |
| `BORDER_MED`, `BORDER_DIM` | `#222222`, `#1a1a1a` | | Panel edges and separators |

## Controls

| Control | Not selected | Under the mouse | Selected |
|---|---|---|---|
| Main top bar | `TEXT_NAV`, no box | `TEXT_PRIMARY` on `BG_HOVER` | Filled amber, `TEXT_ON_ACCENT` |
| The page row in a header | Box | `BG_ACTION_HOVER`, outline `TEXT_SECONDARY` | Filled amber, `TEXT_ON_ACCENT` |
| Tabs inside a page | Box | the same | Amber text and outline on `ACCENT_BG` |
| Option or filter (1Y, LINE, SMA20, HIGH) | `TEXT_ACTION`, no box | `BG_ACTION_HOVER` | Amber text on `ACCENT_BG`, no outline |
| Side menu, list row, fold heading | `TEXT_ACTION`, a `BORDER_DIM` line under it | `BG_ACTION_HOVER` | Amber text and left edge on `ACCENT_BG` |

**Box** is `TEXT_ACTION` on `BG_ACTION`, a 1 px `BORDER_ACTION` outline and 3 px corners, with about
6 px between two boxes. For a row made of buttons use `ui::styles::row_button()`, and for a small ×,
refresh or configure button `ui::styles::icon_button()` (`app/src/ui/theme/StyleSheets.h`).

| Button | Look |
|---|---|
| Main action, at most one per panel | Filled amber, `TEXT_ON_ACCENT` |
| Any other action | Box |
| ×, refresh, configure in a panel header | No box, `BG_ACTION_HOVER` under the mouse |
| Link | `CYAN`, or `TEXT_ACTION` inside finterm; underlined under the mouse |
| Buy, sell | Green, red |
| Stop, delete | Red outline and text |
| Not available | `TEXT_DIM` on `BG_RAISED` |

## Headings

A section heading is `TEXT_PRIMARY`, bold, with a small amber mark on its left. Add
`ui::colors::HEADING_MARK` to the label's style sheet; it brings the mark and its padding. Large page
titles are white without the mark.

## Where other colours are right

Chart lines, heat maps, the world map, news categories, the linked-window groups and the avatars in
Alpha Arena use colour to tell things apart. For a new chart, use `chart_palette` from the theme.

## A label with an ampersand

Qt reads `&` in a button or tab label as a keyboard shortcut and draws "Security _Lock". Write `&&`.
For text that comes from data, use `.replace("&", "&&")`.

## Checking

`test_theme_colors` fails when a text colour falls under its minimum contrast, or when clickable text
gets close to the grey of captions, or the outline of a control falls under 3 to 1.
