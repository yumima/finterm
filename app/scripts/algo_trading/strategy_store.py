"""
The ALGO builder's saved strategies (algo_strategies in the algo database).

    python strategy_store.py save '<strategy json>' --db <path>
    python strategy_store.py list --db <path>
    python strategy_store.py delete '<id>' --db <path>

One JSON line out: {"success": true, ...} or {"success": false, "error": "..."} (exit 1).
A strategy is checked by the rule engine (base/rules.py) before it is saved: a set that cannot
run - an unknown indicator, field or operator, a bad parameter - is refused with the reason.
Stops are percents of the entry price (2.5 = 2.5 %), 0 = none.
"""

import argparse
import contextlib
import json
import math
import os
import sqlite3
import sys

_HERE = os.path.dirname(os.path.abspath(__file__))
_SCRIPTS = os.path.dirname(_HERE)
for _p in (_SCRIPTS, os.path.join(_SCRIPTS, 'Analytics', 'backtesting')):
    if _p not in sys.path:
        sys.path.insert(0, _p)

from base import rules as RULES  # noqa: E402
from finterm_paths import user_data_dir  # noqa: E402

_SCHEMA = """
    CREATE TABLE IF NOT EXISTS algo_strategies (
        id TEXT PRIMARY KEY,
        name TEXT NOT NULL,
        description TEXT DEFAULT '',
        timeframe TEXT DEFAULT '1d',
        entry_conditions TEXT DEFAULT '[]',
        exit_conditions TEXT DEFAULT '[]',
        entry_logic TEXT DEFAULT 'AND',
        exit_logic TEXT DEFAULT 'AND',
        stop_loss REAL DEFAULT 0,
        take_profit REAL DEFAULT 0,
        trailing_stop REAL DEFAULT 0,
        trailing_stop_type TEXT DEFAULT 'percent',
        is_active INTEGER DEFAULT 1,
        created_at TEXT DEFAULT CURRENT_TIMESTAMP,
        updated_at TEXT DEFAULT CURRENT_TIMESTAMP
    )
"""


class StoreError(Exception):
    pass


def db_path(arg: str) -> str:
    if arg:
        return arg
    path = user_data_dir() / 'algo_trading.db'
    path.parent.mkdir(parents=True, exist_ok=True)
    return str(path)


def open_db(path: str) -> sqlite3.Connection:
    conn = sqlite3.connect(path, timeout=10)
    conn.row_factory = sqlite3.Row
    conn.execute('PRAGMA journal_mode=WAL')
    conn.execute('PRAGMA busy_timeout=5000')
    conn.execute(_SCHEMA)
    return conn


def _percent(s: dict, key: str, most: float = 0.0) -> float:
    """A percent: a loss (stop, trail) from 0 to below 100; with `most`, from 0 to `most` (take-profit)."""
    v = s.get(key, 0) or 0
    try:
        f = float(v)
    except (TypeError, ValueError):
        raise StoreError(f'{key} must be a number of percent, not {v!r}.') from None
    if most:
        if not math.isfinite(f) or f < 0 or f > most:
            raise StoreError(f'{key} must be from 0 to {most:g} percent, not {v!r}.')
    elif not math.isfinite(f) or f < 0 or f >= 100:
        raise StoreError(f'{key} must be from 0 to below 100 percent, not {v!r}.')
    return f


def save(s: dict, path: str) -> dict:
    sid = str(s.get('id') or '').strip()
    name = str(s.get('name') or '').strip()
    if not sid:
        raise StoreError('The strategy has no id.')
    if not name:
        raise StoreError('Give the strategy a name.')
    entry, exit_ = s.get('entry_conditions') or [], s.get('exit_conditions') or []
    rules = {'entry': entry, 'exit': exit_, 'entryLogic': s.get('entry_logic') or 'AND',
             'exitLogic': s.get('exit_logic') or 'AND'}
    try:
        RULES.validate(rules)
    except RULES.RulesError as e:
        raise StoreError(str(e)) from None
    sl, ts = _percent(s, 'stop_loss'), _percent(s, 'trailing_stop')
    tp = _percent(s, 'take_profit', most=1000)  # the builder's spin goes to 1000
    with contextlib.closing(open_db(path)) as conn, conn:
        conn.execute("""
            INSERT INTO algo_strategies (id, name, description, timeframe, entry_conditions, exit_conditions,
                                         entry_logic, exit_logic, stop_loss, take_profit, trailing_stop, updated_at)
            VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, CURRENT_TIMESTAMP)
            ON CONFLICT(id) DO UPDATE SET
                name = excluded.name, description = excluded.description, timeframe = excluded.timeframe,
                entry_conditions = excluded.entry_conditions, exit_conditions = excluded.exit_conditions,
                entry_logic = excluded.entry_logic, exit_logic = excluded.exit_logic,
                stop_loss = excluded.stop_loss, take_profit = excluded.take_profit,
                trailing_stop = excluded.trailing_stop, is_active = 1, updated_at = CURRENT_TIMESTAMP
        """, (sid, name, str(s.get('description') or ''), str(s.get('timeframe') or '1d'),
              json.dumps(entry), json.dumps(exit_), rules['entryLogic'], rules['exitLogic'], sl, tp, ts))
    return {'success': True, 'id': sid}


def list_all(path: str) -> dict:
    with contextlib.closing(open_db(path)) as conn, conn:
        rows = conn.execute("""
            SELECT id, name, description, timeframe, entry_conditions, exit_conditions, entry_logic, exit_logic,
                   stop_loss, take_profit, trailing_stop, created_at, updated_at
            FROM algo_strategies WHERE is_active = 1 ORDER BY updated_at DESC, created_at DESC
        """).fetchall()
    out = []
    for r in rows:
        s = dict(r)
        for k in ('entry_conditions', 'exit_conditions'):
            try:
                s[k] = json.loads(s[k] or '[]')
            except ValueError:
                s[k] = []
                s.setdefault('problems', []).append(f'{k} is not readable JSON')
        out.append(s)
    return {'success': True, 'strategies': out}


def delete(sid: str, path: str) -> dict:
    sid = str(sid or '').strip()
    if not sid:
        raise StoreError('No strategy id to delete.')
    with contextlib.closing(open_db(path)) as conn, conn:
        n = conn.execute('DELETE FROM algo_strategies WHERE id = ?', (sid,)).rowcount
    if not n:
        raise StoreError('That strategy is not saved any more.')
    return {'success': True, 'id': sid}


def main() -> int:
    ap = argparse.ArgumentParser(description='ALGO saved strategies')
    ap.add_argument('command', choices=['save', 'list', 'delete'])
    ap.add_argument('payload', nargs='?', default=None)
    ap.add_argument('--db', default=None)
    a = ap.parse_args()
    path = db_path(a.db)
    try:
        if a.command == 'save':
            try:
                s = json.loads(a.payload or '{}')
            except ValueError as e:
                raise StoreError(f'Invalid JSON: {e}') from None
            out = save(s if isinstance(s, dict) else {}, path)
        elif a.command == 'list':
            out = list_all(path)
        else:
            out = delete(a.payload, path)
    except (StoreError, sqlite3.Error) as e:
        print(json.dumps({'success': False, 'error': str(e)}))
        return 1
    print(json.dumps(out))
    return 0


if __name__ == '__main__':
    sys.exit(main())
