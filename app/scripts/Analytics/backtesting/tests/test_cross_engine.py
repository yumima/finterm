"""One strategy, one answer: the same request through every engine gives the same trades.

A user who runs "SMA Crossover" on VectorBT, Backtesting.py, Zipline and bt must not get four
different backtests. Each provider runs as the terminal runs it (a subprocess, JSON in, one JSON
line out) on the frozen SPY bars; the entry and exit dates must agree exactly, and the final
equity within the whole-share rounding of the engines that buy whole shares (bt, backtesting.py).
The one engine difference allowed is backtesting.py's, and only when it reports it: an order
placed on the last bar is filled on the next bar by that library, so it never fills.
"""
import os

import pytest

from base.price_store import PriceStore
from helpers import FakeYahoo, yahoo_layout
from run_provider import run

ENGINES = ('vectorbt', 'backtestingpy', 'zipline', 'bt')
# Strategies every engine offers under the same id and parameter names.
SHARED = {
    'sma_crossover': {'fastPeriod': 20, 'slowPeriod': 50},
    'ema_crossover': {'fastPeriod': 12, 'slowPeriod': 26},
    'macd': {'fastPeriod': 12, 'slowPeriod': 26, 'signalPeriod': 9},
}


@pytest.fixture(scope='module')
def data_dir(spy, _isolated_data_dir):
    os.environ.pop('FINTERM_CACHE_DIR', None)
    fake = FakeYahoo({'SPY': yahoo_layout(spy)})
    res = PriceStore(fetcher=fake, offline=False).get(['SPY'], '2014-01-01', '2024-12-31', progress=False)
    assert not res.errors
    return str(_isolated_data_dir)


def _request(strategy, params, fill):
    return {'symbols': ['SPY'], 'startDate': '2016-01-04', 'endDate': '2024-12-31', 'interval': '1d',
            'initialCapital': 100000, 'commission': 0.0, 'slippage': 0.0, 'positionSizing': 'percent',
            'positionSizeValue': 100, 'allowShort': False, 'benchmarkSymbol': 'SPY', 'riskFreeRate': 0.0,
            'fillTiming': fill, 'strategy': {'type': strategy, 'params': dict(params)}}


@pytest.mark.parametrize('fill', ['next_open', 'same_close'])
@pytest.mark.parametrize('strategy', sorted(SHARED))
def test_every_engine_gives_the_same_trades(data_dir, strategy, fill):
    env = {'FINTERM_PRICE_CACHE_OFFLINE': '1', 'FINTERM_BT_PROGRESS': '0'}
    out = {}
    for eng in ENGINES:
        r = run(eng, 'run_backtest', _request(strategy, SHARED[strategy], fill), env=env, data_dir=data_dir)
        assert r.envelope and r.envelope.get('success'), (eng, r.envelope, r.stderr[-800:])
        d = r.data
        trades = [(t['entryDate'][:10], (t['exitDate'] or '')[:10]) for t in d['trades']]
        codes = {w['code'] for w in d['warnings']}
        out[eng] = (trades, d['statistics']['finalCapital'], codes, d['equity'][-1]['date'][:10])
    ref_trades, ref_final, _, last_day = out['vectorbt']
    assert ref_trades, 'the fixture produced no trades'
    for eng, (trades, final, codes, _) in out.items():
        expect = list(ref_trades)
        if eng == 'backtestingpy' and 'LAST_BAR_ORDER_NOT_FILLED' in codes and expect[-1][1] == last_day:
            # The library fills an order one bar after it is placed: an exit the other engines
            # fill at the last close (same_close) stays open there - and the run says so.
            expect[-1] = (expect[-1][0], '')
        assert trades == expect, (eng, [t for t in trades if t not in expect][:3],
                                  [t for t in expect if t not in trades][:3])
        # whole shares leave up to one share's price in cash at every entry
        assert abs(final / ref_final - 1) < 0.01, (eng, final, ref_final)


# The ALGO builder's rule set (strategy 'rules', base/rules.py): an SMA cross written as two rules
# must trade exactly like the catalogue's sma_crossover, on every engine that runs signal strategies.
RULE_SMA_CROSS = {'rules': {
    'entry': [{'indicator': 'SMA', 'params': {'period': 20}, 'field': 'value', 'operator': 'crosses_above',
               'compareMode': 'indicator', 'compareIndicator': 'SMA', 'compareParams': {'period': 50},
               'compareField': 'value'}],
    'exit': [{'indicator': 'SMA', 'params': {'period': 20}, 'field': 'value', 'operator': 'crosses_below',
              'compareMode': 'indicator', 'compareIndicator': 'SMA', 'compareParams': {'period': 50},
              'compareField': 'value'}],
    'entryLogic': 'AND', 'exitLogic': 'AND'}}


@pytest.mark.parametrize('engine', ['vectorbt', 'backtestingpy', 'bt'])
def test_rule_set_trades_like_the_catalogue_strategy(data_dir, engine):
    env = {'FINTERM_PRICE_CACHE_OFFLINE': '1', 'FINTERM_BT_PROGRESS': '0'}
    got = {}
    for strategy, params in (('sma_crossover', SHARED['sma_crossover']), ('rules', RULE_SMA_CROSS)):
        r = run(engine, 'run_backtest', _request(strategy, params, 'next_open'), env=env, data_dir=data_dir)
        assert r.envelope and r.envelope.get('success'), (engine, strategy, r.envelope, r.stderr[-800:])
        d = r.data
        got[strategy] = ([(t['entryDate'][:10], (t['exitDate'] or '')[:10]) for t in d['trades']],
                         d['statistics']['finalCapital'])
    assert got['sma_crossover'][0], 'the fixture produced no trades'
    assert got['rules'] == got['sma_crossover']


@pytest.mark.parametrize('engine', ['vectorbt', 'backtestingpy', 'bt'])
def test_a_bad_rule_is_an_input_error(data_dir, engine):
    env = {'FINTERM_PRICE_CACHE_OFFLINE': '1', 'FINTERM_BT_PROGRESS': '0'}
    bad = {'rules': {'entry': [{'indicator': 'RSI', 'field': 'line', 'operator': '>', 'value': 50}]}}
    r = run(engine, 'run_backtest', _request('rules', bad, 'next_open'), env=env, data_dir=data_dir)
    assert r.envelope and not r.envelope.get('success'), (engine, r.envelope)
    assert 'RSI has no field' in str(r.envelope.get('error')), r.envelope
