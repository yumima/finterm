# Insider features in moomoo and Bloomberg — what they show, what we took (2026-12-22)

Asked for: align the per-stock insider panel with moomoo's and Bloomberg's.
Neither product publishes its screens, so everything below is read from
screenshots in vendor help pages and university Bloomberg manuals. "Seen"
means read off a screenshot; "not found" means no evidence either way.

The video that prompted this (youtube.com/watch?v=Oeb_dDu_x0Q, "How To Use
MOOMOO Insider Trading Scanner In 2027") is a 53-second mock-up from a
templated channel, not a recording of the app. Its screens match Futu's own
description of the feature but are not evidence of it.

## moomoo — per stock only (Company → Shareholders → Insiders)

Seen:
- Headline: "Past Year Net Buy: $X", with an updated date. Older builds:
  two tiles, "Bullish Insiders N / Bearish Insiders N" over six months —
  head-counts of people who raised or cut holdings.
- Chart: buy bars above zero, sell bars below, per quarter over eight
  quarters, in dollars, with the price as a line on a second axis.
- List: All | Buy | Sell. Title and name, shares and price (or a price range),
  direction and date. One row per insider per filing, not per lot.
- Tap a row: relation, transaction type, security type, shares held after,
  and "View History" for that person.
- Roster ("N insiders >"): name, title, shares held, % of shares outstanding.
- Form 144 proposed sales, tagged "Intent to Sell".

Not found: a market-wide insider list or ranking, cluster detection, alerts,
markers on the price chart, a period selector, dollar value per row, filing
date, a link to the filing, any 10b5-1 marking.

Its weakness is classification. The headline appears to count every
acquisition as a buy: a Tesla screenshot shows "Past Year Net Buy 218.64B"
with a top "Buy" row of 14,191 shares at $14.99 — an option exercise.

## Bloomberg — HDS / OWN / GPTR / INSD

Seen (WU Vienna 2024, Babson 2023, Scranton 2015 manuals):
- `HDS` tab 5, Insider Transactions (the old `GPTR`): price line with green
  flags under it for buys and red above for sells; click a flag for the lots
  (participant, relation, transaction type, shares, price, date).
- Controls: Transaction Type ("All", "All Open Market Buy/Sells"), date range,
  Chart | Table, a Shareholders dropdown (everyone or one named insider), and
  a Net Transaction Volume checkbox.
- A "Largest Transactions" strip: the largest single sale and single purchase.
- `OWN` insider panel, "based on last 6 months", each figure against a prior
  date: % of shares held, % change in insider positions, # of insiders,
  # of buyers and sellers on the open market, shares bought and sold on the
  open market, average open-market buy and sell price.
- `INSD`: market-wide, stocks with the most insider buying and selling,
  filtered by region, period, sector and transaction type (text only; no
  screenshot found).

Not found: a 10b5-1 flag, cluster detection, a sentiment score, returns after
the trade, role or size filters.

## What the panel has now, and where it came from

| In the panel | From |
|---|---|
| Bought / Sold / Net in dollars for the period | moomoo headline |
| Insiders and trades each side, shares net, average buy and sell price | Bloomberg OWN |
| Largest single buy and sale | Bloomberg "Largest Transactions" |
| Price line with a marker per day and direction, sized by value | Bloomberg GPTR |
| Bought and sold per month under the price | moomoo bars, Bloomberg net volume |
| Period: 3 months, 6 months, 1 year, 2 years | neither has it selectable |
| BY INSIDER: one row per person, holding, % of company | moomoo roster |
| Double-click a person: their trades alone, on the chart and in the table | Bloomberg Shareholders dropdown |
| "Of holding": the trade against what they held before it | neither |
| Share of selling under 10b5-1 plans; plan markers drawn faint | neither |
| Open-market only by default; 10% owners and plan buys kept out of the totals | neither — moomoo's known fault |

Kept from before: cluster band, 10b5-1 column, filing date (now amber when
filed more than five days after the trade), the filing one double-click away,
1w / 1m / 3m after the trade.

## Built after the first pass

- **Form 144 notices** (PROPOSED SALES view, and a "PROPOSED" total of the
  last 90 days). Structured XML on EDGAR since 2023; read with the same care
  as Form 4 — an absent field stays absent. Shown in amber, never red: a
  notice is not a sale.
- **Routine / opportunistic per person**, now from the person's open-market
  trades in this stock over four years, three consecutive years required
  (Cohen, Malloy, Pomorski). It used to be read from every Form 4 the person
  filed anywhere, and labelled Tim Cook's Nike purchases "routine — September"
  from his Apple vesting dates. On Nike the honest result is 1 routine,
  2 opportunistic, 28 unclassified.
- **The 80-filing cap.** A filed Form 4 never changes, so each is parsed once
  and kept by accession number (form4_filings.sqlite). The cap now bounds what
  one load fetches, not what is shown: Nike's 208 filings arrive over two
  loads (70 s, then 27 s, then instant), where it used to stop at the same 80.
- **Sales on the market-wide tab** (Side: Purchases | Sales), as Bloomberg
  INSD has. Labelled for reading and not as a signal — our own backtest
  (form4_forward_returns_2026-09) has the median sale followed by −0.1 % over
  the index at one month. Plan sales are excluded by default.
- **Prices in another unit than the quote.** Found on Alibaba: some insiders
  file in ordinary shares at $14, others in ADSs at $95. Dollar values hold;
  an average of the two prices beside the quote says insiders bought at a
  sixth of the market. Such trades are counted, flagged in amber, and the
  average prices and net share count are withheld.

## Still left out, and why

- **CEO / CFO weighting.** Three primary sources find no rank hierarchy
  (ownership_research_2026-09, C1).
- **Quarterly bars.** Monthly reads better over one year; at two years the
  bars are 24 and still legible.
