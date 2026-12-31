# finterm — test suite (opt-in)
#
# Enable by configuring with -DFINTERM_BUILD_TESTS=ON. Disabled by default so
# normal dev / release builds remain unchanged. Each test is a self-contained
# Qt Test executable that links the minimum subset of sources it needs
# (no linking against the full finterm target — keeps tests fast).

# Inherits ${_finterm_qt_match} from the parent CMakeLists (exact pin under
# -DFINTERM_QT_STRICT=ON, else a major.minor floor that accepts system Qt).
find_package(Qt6 ${_finterm_qt_match} REQUIRED COMPONENTS Gui Widgets Network Test)

enable_testing()

# ── DataHub tests ────────────────────────────────────────────────────────────
# Links against the datahub sources and the Logger (a direct dependency).

add_executable(test_datahub
    datahub/test_datahub.cpp
    ../src/datahub/DataHub.cpp
    ../src/core/logging/Logger.cpp
)

target_include_directories(test_datahub PRIVATE
    ../src
)

target_link_libraries(test_datahub PRIVATE
    Qt6::Core
    Qt6::Gui   # DataHub.cpp includes <QGuiApplication>
    Qt6::Test
)

# Tests shouldn't need the app's unity build settings.
set_target_properties(test_datahub PROPERTIES
    UNITY_BUILD OFF
    AUTOMOC ON
)

add_test(NAME datahub COMMAND test_datahub)

# ── EventBus tests ───────────────────────────────────────────────────────────
# Reentrancy + thread-safety regression suite. Locks in the invariants that
# (1) handlers can subscribe()/unsubscribe()/publish() during dispatch
# without crashing or skipping events, and (2) cross-thread publish is safe
# (MCP tools publish from a worker thread).

add_executable(test_event_bus
    core/test_event_bus.cpp
    ../src/core/events/EventBus.cpp
)

target_include_directories(test_event_bus PRIVATE
    ../src
)

target_link_libraries(test_event_bus PRIVATE
    Qt6::Core
    Qt6::Test
)

set_target_properties(test_event_bus PROPERTIES
    UNITY_BUILD OFF
    AUTOMOC ON
)

add_test(NAME event_bus COMMAND test_event_bus)

# ── LiveHlsProxy::trim_playlist tests ────────────────────────────────────────
# Locks in the playlist-trim correctness. The whole live-HLS fix
# (commit 59a0e513) depends on the trim producing a valid playlist with
# the right MEDIA-SEQUENCE, per-segment tags carried through, etc.
# Compiles only the LiveHlsProxy.cpp + its Logger dependency — the
# trim function is static and pure, so we don't need to instantiate
# any QNetwork/QTcpServer machinery to exercise it.

add_executable(test_live_hls_proxy
    services/video/test_live_hls_proxy.cpp
    ../src/services/video/LiveHlsProxy.cpp
    ../src/core/logging/Logger.cpp
)

target_include_directories(test_live_hls_proxy PRIVATE
    ../src
)

target_link_libraries(test_live_hls_proxy PRIVATE
    Qt6::Core
    Qt6::Network
    Qt6::Test
)

set_target_properties(test_live_hls_proxy PROPERTIES
    UNITY_BUILD OFF
    AUTOMOC ON
)

add_test(NAME live_hls_proxy COMMAND test_live_hls_proxy)

# ── Native video backend availability ────────────────────────────────────────
# No multimedia backend (Windows N without Media Foundation): the player says
# why instead of reconnecting five times. On Windows, also that finterm's own
# ffmpegmediaplugin.dll (qt-plugins/ffmpeg) gives QMediaPlayer a backend —
# with or without Media Foundation on the machine.
add_executable(test_video_backend services/video/test_video_backend.cpp)
target_include_directories(test_video_backend PRIVATE ../src)
target_link_libraries(test_video_backend PRIVATE Qt6::Core Qt6::Multimedia Qt6::Test)
set_target_properties(test_video_backend PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
if(FINTERM_FFMPEG_PLUGIN_TARGET)
    add_dependencies(test_video_backend ${FINTERM_FFMPEG_PLUGIN_TARGET})
    target_compile_definitions(test_video_backend PRIVATE
        FINTERM_QT_PLUGINS_DIR="${CMAKE_BINARY_DIR}/qt-plugins"
        FINTERM_FFMPEG_PLUGIN="$<TARGET_FILE:${FINTERM_FFMPEG_PLUGIN_TARGET}>")
endif()
add_test(NAME video_backend COMMAND test_video_backend)

# ── News feed two-pane layout tests ──────────────────────────────────────────
# Guards the refactor that replaced the parity-proxy 2-column feed (+ a detail
# pane summoned between the columns) with one headline list and a permanent
# reading pane. Widget-level, so it needs a QApplication — run under the
# offscreen platform plugin in CI. Links the three news feed widget sources
# plus theme/logging; it never touches NewsService, so no network or storage
# machinery is pulled in.

add_executable(test_news_feed_panel
    ui/test_news_feed_panel.cpp
    ../src/screens/news/NewsFeedPanel.cpp
    ../src/screens/news/NewsSidePanel.cpp
    ../src/screens/news/NewsFeedModel.cpp
    ../src/screens/news/NewsFeedDelegate.cpp
    ../src/ui/theme/Theme.cpp
    ../src/ui/theme/ThemeManager.cpp
    ../src/core/logging/Logger.cpp
)

target_include_directories(test_news_feed_panel PRIVATE
    ../src
)

target_link_libraries(test_news_feed_panel PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Network  # headers only — NewsService.h includes QNetworkAccessManager
    Qt6::Test
)

set_target_properties(test_news_feed_panel PROPERTIES
    UNITY_BUILD OFF
    AUTOMOC ON
)

add_test(NAME news_feed_panel COMMAND test_news_feed_panel)
# Headless: no display in CI, and the test only asserts geometry/model wiring.
set_tests_properties(news_feed_panel PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# ── Earnings calendar maths tests ────────────────────────────────────────────
# parse_money() and growth_verdict() decide what the Earnings Calendar tile
# prints and what colour it prints it in. Both are pure functions in a header,
# so the test needs no widget, no network and no Python daemon.

add_executable(test_earnings_math
    screens/test_earnings_math.cpp
)

target_include_directories(test_earnings_math PRIVATE
    ../src
)

target_link_libraries(test_earnings_math PRIVATE
    Qt6::Core
    Qt6::Test
)

set_target_properties(test_earnings_math PROPERTIES
    UNITY_BUILD OFF
    AUTOMOC ON
)

add_test(NAME earnings_math COMMAND test_earnings_math)

# ── Extended-hours (EXT%) maths tests ────────────────────────────────────────
# ExtendedHoursMath.h keeps one reading per session (pre-market, after-hours,
# overnight) and picks the one every EXT surface shows; ExtendedSessions.h puts
# the same readings in the ER panel. Sign inversions, a pre-market paired with
# the wrong close and two unnamed sessions have each been on screen — the
# fixtures are real prices. Pure JSON-in/struct-out, no widget and no daemon.

add_executable(test_extended_hours_math
    screens/test_extended_hours_math.cpp
)

target_include_directories(test_extended_hours_math PRIVATE
    ../src
)

target_link_libraries(test_extended_hours_math PRIVATE
    Qt6::Core
    Qt6::Test
)

set_target_properties(test_extended_hours_math PROPERTIES
    UNITY_BUILD OFF
    AUTOMOC ON
)

add_test(NAME extended_hours_math COMMAND test_extended_hours_math)

# ── Update policy ────────────────────────────────────────────────────────────
# The updater's decisions: semver compare, the manifest entry for this
# platform, and when the daily automatic check is due. No network, no dialogs.
add_executable(test_update_policy
    services/test_update_policy.cpp
    ../src/services/updater/UpdatePolicy.cpp
)
target_include_directories(test_update_policy PRIVATE ../src)
target_link_libraries(test_update_policy PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_update_policy PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME update_policy COMMAND test_update_policy)

# ── Skill store ──────────────────────────────────────────────────────────────
# A skill the user changes is their own copy: it wins over the shipped one,
# which an update replaces and nothing here writes.
add_executable(test_skill_store
    services/test_skill_store.cpp
    ../src/services/agents/SkillStore.cpp
)
target_include_directories(test_skill_store PRIVATE ../src)
target_link_libraries(test_skill_store PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_skill_store PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME skill_store COMMAND test_skill_store)

# ── Microphone samples for speech recognition ───────────────────────────────
add_executable(test_pcm_16k_mono services/test_pcm_16k_mono.cpp)
target_include_directories(test_pcm_16k_mono PRIVATE ../src)
target_link_libraries(test_pcm_16k_mono PRIVATE Qt6::Core Qt6::Multimedia Qt6::Test)
set_target_properties(test_pcm_16k_mono PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME pcm_16k_mono COMMAND test_pcm_16k_mono)

# ── In-place update helper ───────────────────────────────────────────────────
# apply-update.sh swaps an AppImage / a macOS bundle for the staged update,
# keeps the previous version, rolls back, waits for the app, reports a status.
if(UNIX) # a POSIX sh script (the Windows helper is exercised in release.yml)
    add_test(NAME apply_update_sh
             COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/updater/test_apply_update.sh
                     ${CMAKE_CURRENT_SOURCE_DIR}/../src/services/updater/scripts/apply-update.sh)
endif()

# ── Terminal installer (packaging/linux/install.sh) ──────────────────────────
# The one-line Linux install: reads the Linux entry of the manifest, checks the
# download's SHA-256, starts it with --install; errors leave nothing behind.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_test(NAME install_sh
             COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/installer/test_install_sh.sh
                     ${CMAKE_CURRENT_SOURCE_DIR}/../packaging/linux/install.sh)
endif()

# ── Market clock ─────────────────────────────────────────────────────────────
# The toolbar's NYSE/Nasdaq clock: New York time, session state, countdown to
# the bell — DST, weekend, holiday, early close.
add_executable(test_market_clock services/test_market_clock.cpp)
target_include_directories(test_market_clock PRIVATE ../src)
target_link_libraries(test_market_clock PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_market_clock PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME market_clock COMMAND test_market_clock)

# ── Windows installer rules ──────────────────────────────────────────────────
# installscript.qs and controlscript.qs with IFW's objects stubbed: the update
# over an install, the data another install shares, tools by full path.
find_program(FINTERM_NODE node)
if(FINTERM_NODE)
    add_test(NAME installscript
             COMMAND ${FINTERM_NODE} ${CMAKE_CURRENT_SOURCE_DIR}/installer/test_installscript.js
                     ${CMAKE_CURRENT_SOURCE_DIR}/../packaging/installer/packages/io.github.yumima.finterm.core/meta/installscript.qs
                     ${CMAKE_CURRENT_SOURCE_DIR}/../packaging/installer/config/controlscript.qs)
endif()

# ── Earnings refresh policy ──────────────────────────────────────────────────
# When the ER Earnings data is refreshed: once a day between prints, each
# minute in a release window, at the reaction close. Pure policy, real ET times.
add_executable(test_earnings_refresh
    services/test_earnings_refresh.cpp
    ../src/services/equity/EarningsRefresh.cpp
)
target_include_directories(test_earnings_refresh PRIVATE ../src)
target_link_libraries(test_earnings_refresh PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_earnings_refresh PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME earnings_refresh COMMAND test_earnings_refresh)

# ── Earnings signal tests ────────────────────────────────────────────────────
# The pre-earnings BUY/HOLD/SELL scorer. Pure struct-in/verdict-out — no
# network, no widgets — so its calibration and its missing-data behaviour can
# be pinned exactly.

add_executable(test_earnings_signal
    services/test_earnings_signal.cpp
    ../src/services/equity/EarningsSignal.cpp
)

target_include_directories(test_earnings_signal PRIVATE
    ../src
)

target_link_libraries(test_earnings_signal PRIVATE
    Qt6::Core
    Qt6::Test
)

set_target_properties(test_earnings_signal PROPERTIES
    UNITY_BUILD OFF
    AUTOMOC ON
)

add_test(NAME earnings_signal COMMAND test_earnings_signal)

# ── Technical rating tests ───────────────────────────────────────────────────
# The STRONG BUY … STRONG SELL read under ER Technicals. Same shape as the
# earnings scorer — struct in, verdict out, no network and no widgets — so the
# rules that used to invert the verdict (oscillator-only voting, unsigned ADX,
# MACD against zero instead of its signal line) stay pinned.

add_executable(test_technical_rating
    services/test_technical_rating.cpp
    ../src/services/equity/TechnicalRating.cpp
)

target_include_directories(test_technical_rating PRIVATE
    ../src
)

target_link_libraries(test_technical_rating PRIVATE
    Qt6::Core
    Qt6::Test
)

set_target_properties(test_technical_rating PROPERTIES
    UNITY_BUILD OFF
    AUTOMOC ON
)

add_test(NAME technical_rating COMMAND test_technical_rating)

# ── prune_scripts_junk smoke test ────────────────────────────────────────────
# Pure cmake -P script that builds a fixture tree, runs the real prune script,
# and asserts legitimate dirs survive while junk is gone. Guards against the
# GLOB_RECURSE/LIST_DIRECTORIES regression that previously wiped technicals/.
add_test(
    NAME prune_scripts_junk
    COMMAND ${CMAKE_COMMAND}
            -DPRUNE_SCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/../cmake/prune_scripts_junk.cmake
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/test_prune_scripts_junk.cmake
)

# ── technicals series scorer (tool, not a test) ──────────────────────────────
# Walks the real TechnicalRating scorer over a whole history so the rating can
# be measured against forward returns rather than argued about. Built here
# because this is the only target that already links TechnicalRating.cpp on its
# own. Driven by scripts/factor_rating; see tools/technicals_series/.

add_executable(technicals_score_series
    ../tools/technicals_series/score_series.cpp
    ../src/services/equity/TechnicalRating.cpp
)
target_include_directories(technicals_score_series PRIVATE ../src)
target_link_libraries(technicals_score_series PRIVATE Qt6::Core)
set_target_properties(technicals_score_series PROPERTIES UNITY_BUILD OFF AUTOMOC OFF)

# ── Portfolio snapshot provenance tests ──────────────────────────────────────
# Runs the real migrations against a temp SQLite file and pins the invariant
# that backfill (synthetic, current-quantity back-projection) can never
# overwrite a 'live' snapshot (a real valuation). The guard is SQL — an
# ON CONFLICT ... WHERE source <> 'live' upsert — so it is exercised through
# the actual Database/MigrationRunner/PortfolioRepository stack.

find_package(Qt6 ${_finterm_qt_match} REQUIRED COMPONENTS Sql)

add_executable(test_portfolio_snapshots
    storage/test_portfolio_snapshots.cpp
    ../src/storage/sqlite/Database.cpp
    ../src/storage/sqlite/ThreadConnections.cpp
    ../src/services/portfolio/PortfolioLedger.cpp
    ../src/storage/sqlite/migrations/MigrationRunner.cpp
    ../src/storage/sqlite/migrations/v006_portfolio_multi.cpp
    ../src/storage/sqlite/migrations/v048_snapshot_source.cpp
    ../src/storage/sqlite/migrations/v049_opening_balances.cpp
    ../src/storage/repositories/PortfolioRepository.cpp
    ../src/core/logging/Logger.cpp
)

target_include_directories(test_portfolio_snapshots PRIVATE
    ../src
)

target_link_libraries(test_portfolio_snapshots PRIVATE
    Qt6::Core
    Qt6::Sql
    Qt6::Test
)

set_target_properties(test_portfolio_snapshots PROPERTIES
    UNITY_BUILD OFF
    AUTOMOC ON
)

add_test(NAME portfolio_snapshots COMMAND test_portfolio_snapshots)

# ── Chat session context tag ─────────────────────────────────────────────────
# An untagged session must bind '' not NULL: the NOT NULL DEFAULT '' column
# rejected every chat-bubble session ("Session error — please restart").
add_executable(test_chat_sessions
    storage/test_chat_sessions.cpp
    ../src/storage/sqlite/Database.cpp
    ../src/storage/sqlite/ThreadConnections.cpp
    ../src/storage/sqlite/migrations/MigrationRunner.cpp
    ../src/storage/sqlite/migrations/v002_llm_chat.cpp
    ../src/storage/sqlite/migrations/v043_chat_session_persona.cpp
    ../src/storage/sqlite/migrations/v055_chat_session_context.cpp
    ../src/storage/repositories/ChatRepository.cpp
    ../src/core/logging/Logger.cpp
)

target_include_directories(test_chat_sessions PRIVATE
    ../src
)

target_link_libraries(test_chat_sessions PRIVATE
    Qt6::Core
    Qt6::Sql
    Qt6::Test
)

set_target_properties(test_chat_sessions PROPERTIES
    UNITY_BUILD OFF
    AUTOMOC ON
)

add_test(NAME chat_sessions COMMAND test_chat_sessions)

# ── News: a stored story can be bookmarked; the prune keeps bookmarks ────────
add_executable(test_news_articles
    storage/test_news_articles.cpp
    ../src/storage/sqlite/Database.cpp
    ../src/storage/sqlite/ThreadConnections.cpp
    ../src/storage/sqlite/migrations/MigrationRunner.cpp
    ../src/storage/sqlite/migrations/v013_news_articles.cpp
    ../src/storage/repositories/NewsArticleRepository.cpp
    ../src/core/logging/Logger.cpp
)
target_include_directories(test_news_articles PRIVATE ../src)
target_link_libraries(test_news_articles PRIVATE Qt6::Core Qt6::Network Qt6::Sql Qt6::Test)
set_target_properties(test_news_articles PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME news_articles COMMAND test_news_articles)

# ── Cache age derivation ─────────────────────────────────────────────────────
# "How old is this value" must come from the cache row, not from a field a
# writer has to remember to stamp. A forgotten stamp silently disabled quote
# staleness gating; these pin that a rewrite cannot un-age an entry.
add_executable(test_cache_aged
    storage/test_cache_aged.cpp
    ../src/storage/cache/CacheManager.cpp
    ../src/storage/sqlite/CacheDatabase.cpp
    ../src/storage/sqlite/ThreadConnections.cpp
    ../src/core/logging/Logger.cpp
)

target_include_directories(test_cache_aged PRIVATE
    ../src
)

target_link_libraries(test_cache_aged PRIVATE
    Qt6::Core
    Qt6::Sql
    Qt6::Test
)

set_target_properties(test_cache_aged PROPERTIES
    UNITY_BUILD OFF
    AUTOMOC ON
)

add_test(NAME cache_aged COMMAND test_cache_aged)

# ── Portfolio ledger (cost-basis engine) tests ───────────────────────────────
# The single average-cost convention every position number derives from.
# Pure replay function — struct in, position out — same shape as the
# TechnicalRating and EarningsSignal suites.

add_executable(test_portfolio_ledger
    services/test_portfolio_ledger.cpp
    ../src/services/portfolio/PortfolioLedger.cpp
)

target_include_directories(test_portfolio_ledger PRIVATE
    ../src
)

target_link_libraries(test_portfolio_ledger PRIVATE
    Qt6::Core
    Qt6::Test
)
# The sample file the download page links to is replayed by this test.
target_compile_definitions(test_portfolio_ledger PRIVATE
    FINTERM_SAMPLE_PORTFOLIO="${CMAKE_CURRENT_SOURCE_DIR}/../../docs/samples/sample-portfolio.json")

set_target_properties(test_portfolio_ledger PROPERTIES
    UNITY_BUILD OFF
    AUTOMOC ON
)

add_test(NAME portfolio_ledger COMMAND test_portfolio_ledger)

# ── Broker CSV import (positions / activity exports → transactions) ──────────
add_executable(test_broker_csv
    services/test_broker_csv.cpp
    ../src/services/portfolio/BrokerCsv.cpp
)
target_include_directories(test_broker_csv PRIVATE ../src)
target_link_libraries(test_broker_csv PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_broker_csv PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME broker_csv COMMAND test_broker_csv)

# ── Portfolio totals: whole book, or say what is left out ────────────────────
# A sum over part of the book showed as "≈" — "NAV ≈0.00" for a $905 position
# whose currency was unknown. Header-only rules every total display uses.

add_executable(test_portfolio_summary_totals
    services/test_portfolio_summary_totals.cpp
)

target_include_directories(test_portfolio_summary_totals PRIVATE
    ../src
)

target_link_libraries(test_portfolio_summary_totals PRIVATE
    Qt6::Core
    Qt6::Test
)

set_target_properties(test_portfolio_summary_totals PROPERTIES
    UNITY_BUILD OFF
    AUTOMOC ON
)

add_test(NAME portfolio_summary_totals COMMAND test_portfolio_summary_totals)

# ── Portfolio time-weighted return tests ─────────────────────────────────────
# The period-return convention: deposits are flows, not performance. Pure
# chaining function over the snapshot series + transaction log.

add_executable(test_portfolio_returns
    services/test_portfolio_returns.cpp
    ../src/services/portfolio/PortfolioReturns.cpp
    ../src/services/portfolio/PortfolioFx.cpp
)

target_include_directories(test_portfolio_returns PRIVATE
    ../src
)

target_link_libraries(test_portfolio_returns PRIVATE
    Qt6::Core
    Qt6::Test
)

set_target_properties(test_portfolio_returns PROPERTIES
    UNITY_BUILD OFF
    AUTOMOC ON
)

add_test(NAME portfolio_returns COMMAND test_portfolio_returns)

# ── Portfolio FX convention tests ────────────────────────────────────────────
# London pence (GBp = 1/100 GBP) and the FX pair naming whose fetch key must
# equal its lookup key — a drift there silently reverts every cross-currency
# total to face value.

add_executable(test_portfolio_fx
    services/test_portfolio_fx.cpp
    ../src/services/portfolio/PortfolioFx.cpp
)

target_include_directories(test_portfolio_fx PRIVATE
    ../src
)

target_link_libraries(test_portfolio_fx PRIVATE
    Qt6::Core
    Qt6::Test
)

set_target_properties(test_portfolio_fx PROPERTIES
    UNITY_BUILD OFF
    AUTOMOC ON
)

add_test(NAME portfolio_fx COMMAND test_portfolio_fx)

# ── TALIpp indicator correctness ─────────────────────────────────────────────
# Pure-Python indicator tests. RSI and MFI returned the INVERSE of the truth
# for windows with no downside (0 = maximally oversold, for the strongest
# possible uptrend), and Stochastic %D overwrote a genuine 0.0 %K with a
# neutral 50 — plus the shim contract: the tab's indicator ids resolve,
# errors reach stderr, zigzag pairs with its own pivot timestamps.
# Skips (77) when talipp isn't importable from the test interpreter.

find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    # Prefer the app's analytics venv (_APP_TEST_PY, used by every test that
    # needs the app's packages): it carries talipp, so the end-to-end tests
    # actually run there. The system interpreter usually lacks it, and
    # the test then exits 77 (skip) after its static drift checks — green CI
    # with zero coverage of the code under test.
    set(_APP_TEST_PY "${Python3_EXECUTABLE}")
    # The app's data root (AppPaths::root), or an older build's not yet moved.
    foreach(_root finterm com.fincept.terminal)
        if(EXISTS "$ENV{HOME}/.local/share/${_root}/venv-numpy2/bin/python3")
            set(_APP_TEST_PY "$ENV{HOME}/.local/share/${_root}/venv-numpy2/bin/python3")
            break()
        elseif(EXISTS "$ENV{LOCALAPPDATA}/${_root}/venv-numpy2/Scripts/python.exe")
            set(_APP_TEST_PY "$ENV{LOCALAPPDATA}/${_root}/venv-numpy2/Scripts/python.exe")
            break()
        endif()
    endforeach()
    add_test(
        NAME equity_talipp
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_equity_talipp.py
    )
    set_tests_properties(equity_talipp PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
    # SCREENER backend: universe parse, price signals, the ten screens and the
    # vendor-null rule, on synthetic data (no network). The venv interpreter,
    # because it has pandas; 77 = skipped without it.
    add_test(
        NAME screener_data
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_screener.py
    )
    set_tests_properties(screener_data PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
endif()

# ── QueryStore provenance / revalidate tests ─────────────────────────────────
# The contract every ER panel depends on: data carries its upstream fetch
# time, and a periodic refresh (revalidate) never blanks a panel that is
# showing good numbers — including when the refresh itself fails.

add_executable(test_query_store
    services/test_query_store.cpp
    ../src/services/query/QueryStore.cpp
    ../src/core/logging/Logger.cpp
)

target_include_directories(test_query_store PRIVATE
    ../src
)

target_link_libraries(test_query_store PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Test
)

set_target_properties(test_query_store PROPERTIES
    UNITY_BUILD OFF
    AUTOMOC ON
)

add_test(NAME query_store COMMAND test_query_store)

# ── Daemon dispatch: single-flight ───────────────────────────────────────────
# N concurrent misses of the same key used to make N upstream calls, because
# the cache is checked before the call and populated after it. That duplicate
# load is what pushes the account into 429 rate limiting, which a user
# experiences as missing data rather than as slowness.

# ── Yahoo statements vs the company's SEC filings ────────────────────────────
# fundamentals_crosscheck.py decides "Yahoo agrees with what the company filed"
# or not. A false mismatch accuses a correct figure; a false match certifies a
# wrong one. Pure comparison over hand-built documents — no network.
if(Python3_Interpreter_FOUND)
    add_test(
        NAME fundamentals_crosscheck
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_fundamentals_crosscheck.py
    )
    set_tests_properties(fundamentals_crosscheck PROPERTIES TIMEOUT 60)
endif()

# ── Data daemon over loopback TCP (the Windows transport) ───────────────────
# CPython on Windows has no AF_UNIX: the Unix-socket daemon died at start-up
# there and the app showed no data. `--tcp` is that platform's only path to
# market data and the Linux CI cannot reach it through the app, so the real
# daemon process is driven here: token accepted, strangers served nothing,
# loopback only. 77 = the app's Python environment is not present (skipped).
if(Python3_Interpreter_FOUND)
    add_test(
        NAME daemon_tcp_transport
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_daemon_tcp_transport.py
    )
    set_tests_properties(daemon_tcp_transport PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)
endif()

# ── Session boundaries per product ───────────────────────────────────────────
# The previous-session close each product is measured against: equity 16:00,
# FX 17:00 NY, crude's 14:30 settle, crypto at UTC midnight, weekends and US
# holidays walked back (the holiday case needs pandas, skipped without it).
if(Python3_Interpreter_FOUND)
    add_test(
        NAME exchange_sessions
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_exchange_sessions.py
    )
endif()

# ── Agent runtime suites ─────────────────────────────────────────────────────
# The pytest suites kept beside the agent code (finagent_core/tests,
# evals/tests, evals/conformance): agent facade, persona and memory isolation,
# MCP bridge, skills loader, stream handler, eval harness. 77 = the app's
# agent Python environment is not present (skipped).
if(Python3_Interpreter_FOUND)
    add_test(
        NAME agent_suites
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_agent_suites.py
    )
    set_tests_properties(agent_suites PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
    # The statistical arbitrage agent's peer prices and analyst estimates: real
    # data or none, and an overvalued share never counts as a reason to buy.
    add_test(
        NAME stat_arb_inputs
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_stat_arb_inputs.py
    )
    set_tests_properties(stat_arb_inputs PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
endif()

# ── Statement lines replaced by the filed figure ─────────────────────────────
# sec_statement_overlay.py changes numbers the user reads (operating income to
# the filed one; a zero equity to the filed one). Mostly pinned: what it must
# NOT touch — agreeing lines, empty cells, equity that merely differs.
if(Python3_Interpreter_FOUND)
    add_test(
        NAME sec_statement_overlay
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_sec_statement_overlay.py
    )
    set_tests_properties(sec_statement_overlay PROPERTIES TIMEOUT 60)
endif()

# ── Python locks ─────────────────────────────────────────────────────────────
# Each user installs the packages a release was tested with: the per-platform
# locks are remade (tools/lock_python.py) whenever a requirements file changes.
if(Python3_Interpreter_FOUND)
    add_test(
        NAME python_locks
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_python_locks.py
    )
    set_tests_properties(python_locks PROPERTIES TIMEOUT 60)
endif()

# ── User files ───────────────────────────────────────────────────────────────
# What finterm writes for the user is never beside the scripts: an update
# replaces the program's folder.
if(Python3_Interpreter_FOUND)
    add_test(
        NAME user_files_location
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_user_files_location.py
    )
    set_tests_properties(user_files_location PROPERTIES TIMEOUT 60)
    # Scripts started as modules find their siblings.
    add_test(
        NAME module_scripts
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_module_scripts.py
    )
    set_tests_properties(module_scripts PROPERTIES TIMEOUT 60)
endif()

# ── Earnings release + webcast links ─────────────────────────────────────────
# earnings_links.py turns filing text into a clickable link on the ER Earnings
# tab: it must find the address in each house style (bare domain, YouTube
# channel, the call's own video) and never promote an email, a newsroom, a
# social account or a non-web scheme. Offline — the release wordings are inline.
if(Python3_Interpreter_FOUND)
    add_test(
        NAME earnings_links
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_earnings_links.py
    )
    set_tests_properties(earnings_links PROPERTIES TIMEOUT 30)
endif()

# ── Number grounding, agent runtime ──────────────────────────────────────────
# The Python twin of ai_chat/NumberGrounding.h (ctest number_grounding), for
# replies that come from the agent runtime instead of LlmService. Same cases,
# same expectations: the two must never disagree about what a made-up figure is.
if(Python3_Interpreter_FOUND)
    add_test(
        NAME number_grounding_agents
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_number_grounding.py
    )
    set_tests_properties(number_grounding_agents PROPERTIES TIMEOUT 60)
endif()

# ── What a local engine is sent: none of its web tools unasked ───────────────
if(Python3_Interpreter_FOUND)
    add_test(
        NAME llm_request_bodies
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_llm_request_bodies.py
    )
    set_tests_properties(llm_request_bodies PROPERTIES TIMEOUT 30)
endif()

if(Python3_Interpreter_FOUND)
    add_test(
        NAME daemon_singleflight
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_daemon_singleflight.py
    )
    # 77 = "the app venv (with yfinance) isn't present" — reported as
    # skipped rather than passed, so a missing dependency can never mask a
    # regression.
    set_tests_properties(daemon_singleflight PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
endif()

# ── Extended hours (EXT%) ────────────────────────────────────────────────────
# yfinance.download() keeps its results in module globals, so two overlapping
# downloads in the daemon returned mislabelled frames — one stock's bars under
# another stock's ticker, which put a foreign after-hours move on the MSFT row.
# Also pins the batch-quote pairing for US stocks (each print against its own
# close, PRE/REGULAR/POST/PREPRE/CLOSED, early close, absent fields absent) and
# the refusal to price an extended print against a close from an earlier day.

if(Python3_Interpreter_FOUND)
    add_test(
        NAME extended_hours
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_extended_hours.py
    )
    set_tests_properties(extended_hours PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
    # The ER overview's after-hours / pre-market summary: each session against
    # its own close, stray prints out of the range, volume only on its own day.
    add_test(
        NAME extended_sessions
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_extended_sessions.py
    )
    set_tests_properties(extended_sessions PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
    # The two views above read the same rules (scripts/extended_rules.py): the
    # same frames through both entry points must give the same after-hours and
    # pre-market prices against the same closes, at a POST and a PRE clock, on
    # an early close and after a holiday.
    add_test(
        NAME extended_consistency
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_extended_consistency.py
    )
    set_tests_properties(extended_consistency PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()

# ── An earnings reaction must come from a session that has closed ────────────
# yfinance returns a bar for the CURRENT session as soon as it opens, with a
# running close. Read as p_after that turned a mid-morning quote into a
# finished "1-day earnings reaction" — and the signal ledger settles a print
# against it PERMANENTLY, since resolve() only touches unresolved rows. Pins
# the split: reaction_pct only once the session closes, reaction_live_pct until
# then, and settled history untouched by either.

if(Python3_Interpreter_FOUND)
    add_test(
        NAME earnings_reaction_finality
        COMMAND ${_APP_TEST_PY}
                ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_earnings_reaction_finality.py
    )
    set_tests_properties(earnings_reaction_finality
                         PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
endif()

# ── An unreachable Yahoo is a refusal, not "no data" ─────────────────────────
# yfinance files a ticker whose timezone lookup failed on the network under
# "no timezone found" — the words for an unknown ticker. Pins: refusal (with
# the network's reason) when the download or a probe shows the network failed.
if(Python3_Interpreter_FOUND)
    add_test(
        NAME download_refusals
        COMMAND ${_APP_TEST_PY}
                ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_download_refusals.py
    )
    set_tests_properties(download_refusals PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()

# ── Bar vs event timestamp decoders ──────────────────────────────────────────
# Two kinds of epoch second, both qint64, both called `timestamp`, decoded
# differently — and fromSecsSinceEpoch() looks correct for both. Wrong in five
# places across four files, twice in one file. Fixing instances did not stop it;
# a new one now fails the build.
if(Python3_Interpreter_FOUND)
    add_test(
        NAME bar_timestamp_decoders
        COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_bar_timestamp_decoders.py
    )
    set_tests_properties(bar_timestamp_decoders PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()

# ── The `info` payload's contracts ───────────────────────────────────────────
# Two ways a number from yfinance's `info` dict lied. (1) It is routinely
# PARTIAL — beta absent in 148 of 231 cached payloads, the margins in 72 — and
# every absent field arrived as JSON null, which toDouble() reads as 0.0, so a
# third of the time the panels reported a real 0.00% margin. (2) Yahoo reports
# dividendYield as a PERCENTAGE while every consumer multiplies by 100, so MSFT
# showed a 73.00% yield and the portfolio's weighted yield was 100x. Guards
# that absent stays absent, and that the /100 stays on that ONE field — every
# other percentage-like field is already a fraction.
if(Python3_Interpreter_FOUND)
    add_test(
        NAME info_contract
        COMMAND ${_APP_TEST_PY}
                ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_info_contract.py
    )
    set_tests_properties(info_contract PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()

# ── A refused lookup is not an answer ────────────────────────────────────────
# Yahoo's 401 "Invalid Crumb" bursts made get_info return blanks (or half a
# profile) that the app stored as facts: "Unclassified" for 7 days, currency
# "unknown" for 6h, NAV ≈0.00 — and yfinance's lru_cache kept the 401 for the
# key-statistics request, failing that symbol until midnight. get_info must
# flag every refused/unanswered lookup "transient", keep answers as answers,
# and recover the moment Yahoo does. Offline: canned responses through
# yfinance's real request path.
if(Python3_Interpreter_FOUND)
    add_test(
        NAME info_transient
        COMMAND ${_APP_TEST_PY}
                ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_info_transient.py
    )
    set_tests_properties(info_transient PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()

# ── A refused chart request is not an empty chart ───────────────────────────
# A Yahoo 429 went out from the daemon as ok:true {"error"} and every chart
# read it as an empty series: "No data available for this period" on the
# Markets chart for symbols with years of bars. Offline, canned responses.
if(Python3_Interpreter_FOUND)
    add_test(
        NAME history_refusal
        COMMAND ${_APP_TEST_PY}
                ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_history_refusal.py
    )
    set_tests_properties(history_refusal PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()

# ── Price-less bars ──────────────────────────────────────────────────────────
# yfinance emits an all-NaN OHLC row for a session it has no prices for yet.
# _sanitize_for_json must turn each NaN into JSON null (bare NaN is invalid
# JSON and Qt rejects the whole document), and QJsonValue::toDouble() then
# reads that null back as 0.0 — so "no price" becomes "priced at zero", one
# zero low drags a chart's y-range to 0, and the log axis flattens every real
# candle into the top 1% of the plot. Guards both halves: that the guard is
# still applied at every builder, and that it stays a finiteness test rather
# than a positivity test (^IRX closed at 0.000; CL=F settled at -37.63).
if(Python3_Interpreter_FOUND)
    add_test(
        NAME priceless_bars
        COMMAND ${_APP_TEST_PY}
                ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_priceless_bars.py
    )
    set_tests_properties(priceless_bars PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()

# ── Unapplied stock splits ───────────────────────────────────────────────────
# On the day a split takes effect Yahoo flips the quote to the new basis before
# it rewrites the historical bars, so history() reports the split in .splits
# while every prior bar is still on the old one. The series then carries a
# one-bar cliff of exactly the split ratio, and the chart, the 52-week band and
# the Technicals rating all read it as a crash — APH came back SELL at -0.399
# the day after its 2-for-1 while TradingView read the same tape at +0.467.
# Pins that detection keys on the ANNOUNCED RATIO, never on the size of the
# gap: real 30%+ earnings moves (ORCL, DELL, MRVL, IONQ all have one) must
# survive untouched, and a split yfinance already applied must not be adjusted
# twice.
if(Python3_Interpreter_FOUND)
    add_test(
        NAME split_repair
        COMMAND ${_APP_TEST_PY}
                ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_split_repair.py
    )
    set_tests_properties(split_repair PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()

# ── AI Forecast reconciliation ───────────────────────────────────────────────
# A model asked for a direction, a target price and a percentage returns three
# figures that need not agree, and the tab stored all three — so the table, the
# chart and the accuracy metric could each quote a different one as "the"
# forecast. Pins that one claim comes out, and that a prediction and an outcome
# are bucketed by the same dead band.
add_executable(test_ai_forecast_math
    screens/test_ai_forecast_math.cpp
)
target_include_directories(test_ai_forecast_math PRIVATE ../src)
target_link_libraries(test_ai_forecast_math PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_ai_forecast_math PROPERTIES AUTOMOC ON)
add_test(NAME ai_forecast_math COMMAND test_ai_forecast_math)

# ── FinGPT prompt assembly ───────────────────────────────────────────────────
# A port of someone else's pipeline drifts invisibly: week anchors read BAR
# dates, news lands on the ET calendar day of its EVENT instant, the 5-item
# sample is deterministic where upstream rolled dice, and absent vendor fields
# must stay out of the prompt (no "nan", no fabricated zero).
add_executable(test_fingpt_prompts
    screens/test_fingpt_prompts.cpp
)
target_include_directories(test_fingpt_prompts PRIVATE ../src)
target_link_libraries(test_fingpt_prompts PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_fingpt_prompts PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME fingpt_prompts COMMAND test_fingpt_prompts)

# ── FinGPT answer parsing ────────────────────────────────────────────────────
# Free text in, "UP by 2-3%" header out — a wrong parse paints a confident
# direction over an answer that said something else. Pins the canonical shape,
# marker drift, think-trace stripping, and the honest-failure path.
add_executable(test_fingpt_parse
    screens/test_fingpt_parse.cpp
)
target_include_directories(test_fingpt_parse PRIVATE ../src)
target_link_libraries(test_fingpt_parse PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_fingpt_parse PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME fingpt_parse COMMAND test_fingpt_parse)

# ── IPO Watch pure parse/format ──────────────────────────────────────────────
# Both helpers have shipped a wrong-but-plausible number: a half-parsed price
# range reported as a confident low side, and a share count run through the
# currency formatter.
add_executable(test_ipo_format
    screens/test_ipo_format.cpp
)
target_include_directories(test_ipo_format PRIVATE ../src)
target_link_libraries(test_ipo_format PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_ipo_format PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME ipo_format COMMAND test_ipo_format)

# ── Dashboard canvas: refitting a layout to fewer columns never overlaps tiles ─
add_executable(test_grid_refit
    screens/test_grid_refit.cpp
)
target_include_directories(test_grid_refit PRIVATE ../src)
target_link_libraries(test_grid_refit PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_grid_refit PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME grid_refit COMMAND test_grid_refit)

# ── Dashboard templates: fit the grid, no overlaps, the default kept as laid out ─
add_executable(test_dashboard_templates
    screens/test_dashboard_templates.cpp
    ../src/screens/dashboard/canvas/DashboardTemplates.cpp
)
target_include_directories(test_dashboard_templates PRIVATE ../src)
target_link_libraries(test_dashboard_templates PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_dashboard_templates PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME dashboard_templates COMMAND test_dashboard_templates)

# ── Private Market valuation math + marketplace slug matching ────────────────
# An implied valuation needs the price and the share count from the same round
# of the same source; a near-miss name must not bind another company's price.
add_executable(test_private_market_math
    screens/test_private_market_math.cpp
)
target_include_directories(test_private_market_math PRIVATE ../src)
target_link_libraries(test_private_market_math PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_private_market_math PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME private_market_math COMMAND test_private_market_math)

# ── Model-collapse detection (news briefs) ───────────────────────────────────
# looks_degenerate() is the only thing between a collapsed local model and the
# reading pane, and it shipped blind to the collapse mode that has fresh
# vocabulary but no punctuation — an observed 225-word noun-phrase chain scored
# 0.89 on variety and rendered in full. Both modes are pinned here, along with
# the false-positive cases, which cost more: rejecting a good brief discards it
# silently and shows "AI brief unavailable" instead.
add_executable(test_degeneracy
    ai_chat/test_degeneracy.cpp
)
target_include_directories(test_degeneracy PRIVATE ../src)
target_link_libraries(test_degeneracy PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_degeneracy PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME degeneracy COMMAND test_degeneracy)

# ── Number grounding (every AI reply) ────────────────────────────────────────
# The rule: a model may quote a figure it was given, never originate one. This
# is the only thing between a hallucinated price and the user, and it fails in
# two directions — passing an invented number, or deleting a true one.
add_executable(test_number_grounding
    ai_chat/test_number_grounding.cpp
)
target_include_directories(test_number_grounding PRIVATE ../src)
target_link_libraries(test_number_grounding PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_number_grounding PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME number_grounding COMMAND test_number_grounding)

# ── Engine addresses, and how long a request to one may take ─────────────────
add_executable(test_llm_url ai_chat/test_llm_url.cpp)
target_include_directories(test_llm_url PRIVATE ../src)
target_link_libraries(test_llm_url PRIVATE Qt6::Core Qt6::Network Qt6::Test)
set_target_properties(test_llm_url PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME llm_url COMMAND test_llm_url)

add_executable(test_thread_helper mcp/test_thread_helper.cpp)
target_include_directories(test_thread_helper PRIVATE ../src)
target_link_libraries(test_thread_helper PRIVATE Qt6::Core Qt6::Concurrent Qt6::Test)
set_target_properties(test_thread_helper PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME thread_helper COMMAND test_thread_helper)
set_tests_properties(thread_helper PROPERTIES TIMEOUT 60)

# ── A destructive tool runs only on "Yes"; a dismissed prompt is a no ────────
add_executable(test_auth_gate
    mcp/test_auth_gate.cpp
    ../src/mcp/McpProvider.cpp
    ../src/mcp/SchemaValidator.cpp
    ../src/core/logging/Logger.cpp
)
target_include_directories(test_auth_gate PRIVATE ../src)
target_link_libraries(test_auth_gate PRIVATE Qt6::Widgets Qt6::Concurrent Qt6::Test)
set_target_properties(test_auth_gate PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME auth_gate COMMAND test_auth_gate)

# ── A request in flight survives our own daemon restart ──────────────────────
add_executable(test_worker_restart
    python/test_worker_restart.cpp
    ../src/python/PythonWorker.cpp
    ../src/python/PythonRunner.cpp
    ../src/python/PythonSetupManager.cpp
    ../src/core/config/AppPaths.cpp
    ../src/core/config/ProfileManager.cpp
    ../src/core/util/AppLifecycle.cpp
    ../src/core/util/HostCpu.cpp
    ../src/core/util/SecureRandom.cpp
    ../src/core/logging/Logger.cpp
)
get_filename_component(_app_test_venv "${_APP_TEST_PY}" DIRECTORY)
get_filename_component(_app_test_venv "${_app_test_venv}" DIRECTORY)
target_compile_definitions(test_worker_restart PRIVATE FINTERM_TEST_VENV="${_app_test_venv}")
target_include_directories(test_worker_restart PRIVATE ../src)
target_link_libraries(test_worker_restart PRIVATE Qt6::Core Qt6::Network Qt6::Concurrent Qt6::Test)
if(WIN32)
    target_link_libraries(test_worker_restart PRIVATE bcrypt) # SecureRandom.cpp
endif()
set_target_properties(test_worker_restart PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME worker_restart COMMAND test_worker_restart)
set_tests_properties(worker_restart PROPERTIES TIMEOUT 300)

# ── QUANTLIB: the screen's client against the real ql_local/cli.py ─────────
add_executable(test_quantlib_client
    quantlib/test_quantlib_client.cpp
    ../src/services/quantlib/QuantLibClient.cpp
    ../src/python/PythonRunner.cpp
    ../src/python/PythonSetupManager.cpp
    ../src/core/config/AppPaths.cpp
    ../src/core/config/ProfileManager.cpp
    ../src/core/util/AppLifecycle.cpp
    ../src/core/util/HostCpu.cpp
    ../src/core/util/SecureRandom.cpp
    ../src/core/logging/Logger.cpp
)
target_compile_definitions(test_quantlib_client PRIVATE FINTERM_TEST_VENV="${_app_test_venv}")
target_include_directories(test_quantlib_client PRIVATE ../src)
target_link_libraries(test_quantlib_client PRIVATE Qt6::Core Qt6::Network Qt6::Concurrent Qt6::Test)
if(WIN32)
    target_link_libraries(test_quantlib_client PRIVATE bcrypt) # SecureRandom.cpp
endif()
set_target_properties(test_quantlib_client PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME quantlib_client COMMAND test_quantlib_client)
set_tests_properties(quantlib_client PROPERTIES TIMEOUT 300)

# ── hearth: its states, and what finterm offers for each ─────────────────────
add_executable(test_engine_state ai_chat/test_engine_state.cpp)
target_include_directories(test_engine_state PRIVATE ../src)
target_link_libraries(test_engine_state PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_engine_state PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME engine_state COMMAND test_engine_state)

# ── "Get hearth": only the script this finterm knows is run ──────────────────
add_executable(test_hearth_installer
    ai_chat/test_hearth_installer.cpp
    ../src/ai_chat/HearthInstaller.cpp
    ../src/core/logging/Logger.cpp
)
target_include_directories(test_hearth_installer PRIVATE ../src)
target_link_libraries(test_hearth_installer PRIVATE Qt6::Core Qt6::Network Qt6::Test)
set_target_properties(test_hearth_installer PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME hearth_installer COMMAND test_hearth_installer)

# ── hearth: the user's answer, and the chat's provider around it ─────────────
add_executable(test_engine_link
    storage/test_engine_link.cpp
    ../src/storage/sqlite/Database.cpp
    ../src/storage/sqlite/ThreadConnections.cpp
    ../src/storage/sqlite/migrations/MigrationRunner.cpp
    ../src/storage/sqlite/migrations/v001_initial.cpp
    ../src/storage/sqlite/migrations/v002_llm_chat.cpp
    ../src/storage/sqlite/migrations/v010_llm_profiles.cpp
    ../src/storage/sqlite/migrations/v059_engine_link.cpp
    ../src/storage/repositories/EngineLinkRepository.cpp
    ../src/core/logging/Logger.cpp
)
target_include_directories(test_engine_link PRIVATE ../src)
target_link_libraries(test_engine_link PRIVATE Qt6::Core Qt6::Sql Qt6::Test)
set_target_properties(test_engine_link PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME engine_link COMMAND test_engine_link)

# ── News brief formatting (TL;DR + DIGEST panes) ─────────────────────────────
# Everything this covers failed silently: a '•'-bulleted brief lost its whole
# BY CATEGORY pane because the fallback compared against a truncated character
# literal, and a "### DEFENSE, CRYPTO" heading cost the breakdown a category
# outright. Nothing logged; the pane simply held less than the model wrote.
add_executable(test_news_brief_format
    screens/test_news_brief_format.cpp
)
target_include_directories(test_news_brief_format PRIVATE ../src)
target_link_libraries(test_news_brief_format PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_news_brief_format PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME news_brief_format COMMAND test_news_brief_format)

# ── Read-aloud text (headings, bullets, pauses) ──────────────────────────────
# A brief's "### DEFENSE" heading ran into its first bullet ("...rates defense
# France ordered...") because the layout's line breaks were flattened away
# before the voice saw them. Pins the sentence-closing and the breaks that
# must survive chunking.
add_executable(test_speech_text
    services/test_speech_text.cpp
)
target_include_directories(test_speech_text PRIVATE ../src)
target_link_libraries(test_speech_text PRIVATE Qt6::Core Qt6::Gui Qt6::Test)
set_target_properties(test_speech_text PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME speech_text COMMAND test_speech_text)
set_tests_properties(speech_text PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# ── News brief story selection ───────────────────────────────────────────────
# What the brief is written FROM, which is where its two shipped failures
# lived: six outlets carrying one story ate six of the sample's slots, and a
# high-volume category filled every slot so the breakdown could not name the
# others. Both produced a well-formed brief that covered half the day, and
# neither logged anything. Also pins the ordering as a total order — the brief
# is content-addressed, so a selection that reshuffles on equal scores makes
# the cache miss and the brief reword itself for no visible reason.
add_executable(test_news_brief_selection
    services/test_news_brief_selection.cpp
    ../src/services/news/NewsClusterService.cpp
)
target_include_directories(test_news_brief_selection PRIVATE ../src)
target_link_libraries(test_news_brief_selection PRIVATE Qt6::Core Qt6::Network Qt6::Test)
set_target_properties(test_news_brief_selection PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME news_brief_selection COMMAND test_news_brief_selection)

# ── News region pills (US / CHN / EU) ────────────────────────────────────────
# Which articles land under a region pill. Whole-word matching is what keeps
# "eu" out of "neutral", "xi" out of "taxi" and the pronoun "us" out of US.
add_executable(test_news_regions
    services/test_news_regions.cpp
)
target_include_directories(test_news_regions PRIVATE ../src)
# Qt6::Network for headers only: NewsFeedMerge.h includes NewsService.h.
target_link_libraries(test_news_regions PRIVATE Qt6::Core Qt6::Network Qt6::Test)
set_target_properties(test_news_regions PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME news_regions COMMAND test_news_regions)

# ── External-link scheme guard ───────────────────────────────────────────────
# open_external_link() sits in front of QDesktopServices::openUrl, which hands
# a URL to the desktop's scheme handler rather than to a browser. Dashboard
# headlines are now clickable and their URLs come from third-party news feeds,
# so the http/https allow-list is a security boundary and is pinned in both
# directions. The accept cases assert on a mirrored predicate rather than
# calling through — a suite that opens ten browser tabs is one nobody runs.
add_executable(test_external_link
    ui/test_external_link.cpp
)
target_include_directories(test_external_link PRIVATE ../src)
target_link_libraries(test_external_link PRIVATE Qt6::Core Qt6::Gui Qt6::Test)
set_target_properties(test_external_link PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME external_link COMMAND test_external_link)

# ── OWNERSHIP read-throughs ──────────────────────────────────────────────────
# The interpretive layer of Ownership: the header figures, the three flags
# and the forward returns. A flag that fires when its input is missing is a
# fabricated claim about a real company, so the negative cases carry most of
# the weight — each test starts from a blank snapshot and adds only the field
# it exercises. The cluster finder is tested for the two exclusions the
# evidence turns on (10% owners, 10b5-1 plans), because they are the whole
# difference between a signal and a leaderboard of grants.
add_executable(test_ownership_flags
    screens/test_ownership_flags.cpp
)
target_include_directories(test_ownership_flags PRIVATE ../src)
target_link_libraries(test_ownership_flags PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_ownership_flags PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME ownership_flags COMMAND test_ownership_flags)

# ── Dashboard BaseWidget: an error must not destroy the content ─────────────
add_executable(test_base_widget_error
    screens/test_base_widget_error.cpp
    ../src/screens/dashboard/widgets/BaseWidget.cpp
    ../src/core/errors/DataFailure.cpp
    ../src/ui/theme/Theme.cpp
    ../src/ui/theme/ThemeManager.cpp
    ../src/core/logging/Logger.cpp
)
target_include_directories(test_base_widget_error PRIVATE ../src)
target_link_libraries(test_base_widget_error PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test)
set_target_properties(test_base_widget_error PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME base_widget_error COMMAND test_base_widget_error)
set_tests_properties(base_widget_error PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# ── Dashboard grid under the mouse: resize to any height, edges line up ──────
add_executable(test_canvas_resize
    screens/test_canvas_resize.cpp
    ../src/screens/dashboard/canvas/DashboardCanvas.cpp
    ../src/screens/dashboard/canvas/DashboardTemplates.cpp
    ../src/screens/dashboard/canvas/PlaceholderOverlay.cpp
    ../src/screens/dashboard/canvas/SelectionLink.cpp
    ../src/screens/dashboard/canvas/WidgetTile.cpp
    ../src/screens/dashboard/widgets/BaseWidget.cpp
    ../src/core/errors/DataFailure.cpp
    ../src/ui/theme/Theme.cpp
    ../src/ui/theme/ThemeManager.cpp
    ../src/core/logging/Logger.cpp
)
target_include_directories(test_canvas_resize PRIVATE ../src)
target_link_libraries(test_canvas_resize PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test)
set_target_properties(test_canvas_resize PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME canvas_resize COMMAND test_canvas_resize)
set_tests_properties(canvas_resize PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# ── Last-known quotes: a late subscriber keeps every row (STOCK INDICES ^AXJO) ─
# DataHub replays only values younger than the TTL; with refreshes refused a
# panel opened later showed one index. Real DataHub, refusing producer.
add_executable(test_last_known_quote
    services/test_last_known_quote.cpp
    ../src/datahub/DataHub.cpp
    ../src/core/logging/Logger.cpp
)
target_include_directories(test_last_known_quote PRIVATE ../src)
target_link_libraries(test_last_known_quote PRIVATE Qt6::Core Qt6::Gui Qt6::Network Qt6::Test)
set_target_properties(test_last_known_quote PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME last_known_quote COMMAND test_last_known_quote)
set_tests_properties(last_known_quote PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# ── OHLCV rules shared by every price-history read (services/markets/Bars.h) ─
add_executable(test_bars services/test_bars.cpp)
target_include_directories(test_bars PRIVATE ../src)
target_link_libraries(test_bars PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_bars PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME bars COMMAND test_bars)

# ── SEC contact identity (C++ half; the Python half is contact_identity) ─────
add_executable(test_sec_identity
    services/test_sec_identity.cpp
)
target_include_directories(test_sec_identity PRIVATE ../src)
target_link_libraries(test_sec_identity PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_sec_identity PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME sec_identity COMMAND test_sec_identity)

# ── SCREENER: scan parse + metric formatting ────────────────────────────────
# A vendor null must reach the table as the placeholder, never as the 0.0
# QJsonValue::toDouble() reads it as; an untested strategy must not render a
# 0.0% excess return on its evidence card.
add_executable(test_screener_model
    screens/test_screener_model.cpp
    ../src/ui/theme/Theme.cpp
    ../src/ui/theme/ThemeManager.cpp
    ../src/core/logging/Logger.cpp
)
target_include_directories(test_screener_model PRIVATE ../src)
target_link_libraries(test_screener_model PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test)
set_target_properties(test_screener_model PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME screener_model COMMAND test_screener_model)

# ── Help page of the AI Quant Lab ────────────────────────────────────────────
# The page once listed groups the screen never had. The test builds the real
# help and compares it with all_quant_modules(), the list the screen uses.
add_executable(test_docs_quant_lab
    screens/test_docs_quant_lab.cpp
    ../src/screens/docs/DocsScreen.h
    ../src/screens/docs/DocsScreen.cpp
    ../src/ui/theme/Theme.cpp
    ../src/ui/theme/ThemeManager.cpp
    ../src/core/logging/Logger.cpp
)
target_include_directories(test_docs_quant_lab PRIVATE ../src)
target_link_libraries(test_docs_quant_lab PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test)
set_target_properties(test_docs_quant_lab PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME docs_quant_lab COMMAND test_docs_quant_lab)
set_tests_properties(docs_quant_lab PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# ── Palette contrast ─────────────────────────────────────────────────────────
# text_dim shipped at 1.91:1 and text_tertiary at 2.53:1 against the ground —
# below WCAG's 3:1 floor for ANY text — and both were used for the lines that
# explain where a number came from. The palette is data, so this is assertable
# without standing up a widget.
add_executable(test_palette_contrast
    ui/test_palette_contrast.cpp
    ../src/ui/theme/Theme.cpp
    ../src/ui/theme/StyleSheets.cpp
    ../src/ui/theme/ThemeManager.cpp
    ../src/core/logging/Logger.cpp
)
target_include_directories(test_palette_contrast PRIVATE ../src)
target_link_libraries(test_palette_contrast PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test)
set_target_properties(test_palette_contrast PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME palette_contrast COMMAND test_palette_contrast)

# ── Top tab bar ──────────────────────────────────────────────────────────────
# Every tab opens its screen with one click; the pages of a screen are in a
# PageBar under it, never in a menu.
add_executable(test_tab_bar
    ui/test_tab_bar.cpp
    ../src/ui/navigation/FKeyBar.h
    ../src/ui/navigation/FKeyBar.cpp
    ../src/ui/widgets/PageBar.h
    ../src/ui/widgets/PageBar.cpp
    ../src/ui/theme/Theme.cpp
    ../src/ui/theme/ThemeManager.cpp
    ../src/core/logging/Logger.cpp
)
target_include_directories(test_tab_bar PRIVATE ../src)
target_link_libraries(test_tab_bar PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test)
set_target_properties(test_tab_bar PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME tab_bar COMMAND test_tab_bar)
set_tests_properties(tab_bar PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# ── Form 4 parsing + insider classification (OWNERSHIP) ──────────────────────
# The screen's whole claim is that its numbers come off the filing. Three of
# these pin bugs found by running against live EDGAR rather than by reading the
# code: the two spellings of SCHEDULE 13D in one index, the filing cap
# colliding with the multi-year classification, and the XSL-wrapped document
# path. The rest pin the rule that a field absent from the filing stays absent
# from the output instead of defaulting to a confident zero.
if(Python3_Interpreter_FOUND)
    # Scripts get their arguments over stdin, never on the command line.
    add_test(
        NAME finterm_run
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_finterm_run.py
    )
    # Deep Agents: no disk, no shell; figures traced to the tools; threads.
    add_test(
        NAME deep_agent
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_deep_agent.py
    )
    # RD-Agent jobs: started, recorded, stopped, interrupted.
    add_test(
        NAME rd_jobs
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_rd_jobs.py
    )
    # Agents are given their skills' text; a model that only thought is asked again.
    add_test(
        NAME agent_skills
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_agent_skills.py
    )
    # Voice input's scripts take their sound from the app.
    add_test(
        NAME voice
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_voice.py
    )
    # The contact identity declared to SEC / FINRA / OSM: only a plain,
    # header-safe address is sent (SEC 403s an undeclared client).
    add_test(
        NAME contact_identity
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_identity.py
    )
    add_test(
        NAME ownership_parse
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_ownership_parse.py
    )
    # FINRA consolidated short interest: the row decode, the publication lag
    # and the market-wide ranking's join and fund exclusion, against a fixture
    # store — no network.
    add_test(
        NAME finra_short_interest
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_finra_short_interest.py
    )
    # Market-wide Form 4 store: the cluster group-by with its two exclusions,
    # and the schema migration that added them, against a fixture store.
    add_test(
        NAME form4_market
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_form4_market.py
    )
    # Market-wide 13D / 13G: index spellings, header parties, structured
    # fields (group stakes, event dates) — fixtures, no network.
    add_test(
        NAME stakes_market
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_stakes_market.py
    )
    # Ownership where the reader already is: watchlist rows from the three
    # local stores, the holdings alert query, and the calendar's date math
    # (13F deadlines, FINRA publication, lock-ups) — fixture stores, stubbed
    # IPO calendar, no network.
    add_test(
        NAME ownership_watch
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_ownership_watch.py
    )
    # Twelve months of Form 4: the SEC bulk ingest on a synthetic data set and
    # the forward-return evaluation on planted closes.
    add_test(
        NAME form4_bulk
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_form4_bulk.py
    )
endif()

# ── 13F information-table parsing ────────────────────────────────────────────
# Every case here pins something that produced a wrong number when written
# against real filings rather than against the schema: the default XML
# namespace that silently returns an empty book, the same CUSIP filed on
# several rows (Berkshire reports Ally three times) which understates every
# weight, the 2023 move from thousands to whole dollars that is a silent 1000x
# error, and share classes sharing an issuer name.
if(Python3_Interpreter_FOUND)
    add_test(
        NAME thirteen_f_parse
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_13f_parse.py
    )
endif()

# ── 13F bulk ingest ──────────────────────────────────────────────────────────
# Runs the shipped ingest against a synthetic data set shaped exactly like
# SEC's. Every case is a bug that actually shipped: duplicate CUSIP rows within
# one filing (8,404 phantom holders of AAPL), a 13F-HR and its /A both counted,
# puts folded into the share count, the 2023 thousands-to-dollars switch, and an
# absent CIK zero-padded to "0000000000" so unrelated filers merged and one
# vanished from the index.
if(Python3_Interpreter_FOUND)
    add_test(
        NAME thirteen_f_ingest
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_13f_ingest.py
    )
endif()

# ── S-1 section slicing ──────────────────────────────────────────────────────
# The slicer anchored on the FIRST heading occurrence, which in a real S-1 is
# the table of contents — so "verbatim excerpts" could be a page-number list.
if(Python3_Interpreter_FOUND)
    add_test(
        NAME s1_sections
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_s1_sections.py
    )
endif()

# ── IPO pipeline: withdrawal detection + readiness clock ─────────────────────
if(Python3_Interpreter_FOUND)
    add_test(
        NAME s1_pipeline
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_s1_pipeline.py
    )
    # IPO Watch calendar: one row per deal, EDGAR ladder, projected pricing date
    add_test(
        NAME ipo_calendar
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_ipo_calendar.py
    )
    # Form D name → CIK must not bind a company to a feeder named after it
    add_test(
        NAME sec_form_d_resolve
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_sec_form_d_resolve.py
    )
    # Private Market: Clarity page parsers (price history, rounds, C50); absent is None, never 0
    add_test(
        NAME clarity_market
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_clarity_market.py
    )
    # Weekly brief: the one-page issue and its posts; no vendor figures published
    add_test(
        NAME weekly_brief
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_weekly_brief.py
    )
    # Social › BRIEFS: drafts — correct, schedule, publish; private sections never published
    add_test(
        NAME brief_drafts
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_brief_drafts.py
    )
    # News › WHAT'S ON company events: refusal ≠ quiet day, absent ≠ 0, own names kept
    add_test(
        NAME whats_on_calendar
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_whats_on_calendar.py
    )
    # Bid/ask (get_orderbook): Nasdaq's real-time book; crossed/empty/refused/
    # non-US → zeros, never Yahoo's frozen quote. Imports the daemon: venv.
    add_test(
        NAME orderbook
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_orderbook.py
    )
    set_tests_properties(orderbook PROPERTIES SKIP_RETURN_CODE 77)
    # The OS proxy (a VPN in system-proxy mode) reaches curl_cffi/yfinance.
    add_test(
        NAME system_proxy
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_system_proxy.py
    )
    set_tests_properties(system_proxy PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
    # requests reuses one TLS context built before the proxy tunnel (a VPN app
    # closed the idle tunnel while requests built one per connection: SSL EOF).
    add_test(
        NAME requests_tls
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_requests_tls.py
    )
    set_tests_properties(requests_tls PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
    # The backtesting engines (scripts/Analytics/backtesting): their pytest suite on frozen
    # bars — contract v2, the simulator, costs, fills, robustness, Monte Carlo, every engine
    # against reference cases. venv-numpy1 (vectorbt, bt, backtesting.py); 77 = skipped without it.
    set(_APP_TEST_PY1 "${Python3_EXECUTABLE}")
    foreach(_root finterm com.fincept.terminal)
        if(EXISTS "$ENV{HOME}/.local/share/${_root}/venv-numpy1/bin/python3")
            set(_APP_TEST_PY1 "$ENV{HOME}/.local/share/${_root}/venv-numpy1/bin/python3")
            break()
        elseif(EXISTS "$ENV{LOCALAPPDATA}/${_root}/venv-numpy1/Scripts/python.exe")
            set(_APP_TEST_PY1 "$ENV{LOCALAPPDATA}/${_root}/venv-numpy1/Scripts/python.exe")
            break()
        endif()
    endforeach()
    add_test(
        NAME backtesting_engines
        COMMAND ${_APP_TEST_PY1} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/run_backtesting_suite.py
                ${CMAKE_CURRENT_BINARY_DIR}/pytest-lib
    )
    set_tests_properties(backtesting_engines PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 900)
    # Strategy Replay: the bar-by-bar trace is the run (equity, trades), conditions follow their values,
    # fills at the next open with costs, position and equity add up
    add_test(
        NAME strategy_replay
        COMMAND ${_APP_TEST_PY1} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_strategy_replay.py
    )
    set_tests_properties(strategy_replay PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
    # STRATEGY › LEARN labs: each answer follows from its numbers, the honest run is the backtest,
    # random strategies hold the real one's lengths (seeded), hold-out and checklist count right
    add_test(
        NAME algo_labs
        COMMAND ${_APP_TEST_PY1} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_algo_labs.py
    )
    set_tests_properties(algo_labs PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
    add_test(
        NAME algo_paper_store
        COMMAND ${_APP_TEST_PY1} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_algo_paper_store.py
    )
    set_tests_properties(algo_paper_store PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
    # The ALGO rule engine (base/rules.py): every indicator against `ta` or a textbook loop on
    # frozen SPY bars, no warm-up fill, no look-ahead, the operators, and the builder's table.
    add_test(
        NAME algo_rules
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_algo_rules.py
    )
    set_tests_properties(algo_rules PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
    # AI Quant Lab: every (script, command) the C++ starts is a command that script dispatches
    add_test(
        NAME quant_lab_contract
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_quant_lab_contract.py
    )
    set_tests_properties(quant_lab_contract PROPERTIES TIMEOUT 60)
    # AI Quant Lab: the LightGBM and CatBoost settings the model list shows are those training uses
    add_test(
        NAME quant_lab_defaults
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_quant_lab_defaults.py
    )
    set_tests_properties(quant_lab_defaults PROPERTIES TIMEOUT 60)
    # AI Quant Lab: a model backtest on a built-in stock list says that the list was made with hindsight
    add_test(
        NAME quant_lab_stock_list
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_quant_lab_stock_list.py
    )
    set_tests_properties(quant_lab_stock_list PROPERTIES TIMEOUT 60)
    # AI Quant Lab: a training that did not record the best number of trees says so (LightGBM with dart)
    add_test(
        NAME quant_lab_tree_counts
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_quant_lab_tree_counts.py
    )
    set_tests_properties(quant_lab_tree_counts PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
    # docs/how-to/quant-features.md names the buttons, tabs, modules, models and tools the app has
    add_test(
        NAME quant_guide
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_quant_guide.py
    )
    set_tests_properties(quant_guide PROPERTIES TIMEOUT 60)
    # AI Quant Lab: every model TRAIN offers trains, predicts and is scored with the real libraries
    add_test(
        NAME quant_lab_models
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_quant_lab_models.py
    )
    set_tests_properties(quant_lab_models PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
    # AI Quant Lab: on frozen Yahoo prices of 16 stocks each model gives the names scores of their own.
    # The names are PARTS in the script; its part "others" checks that none is missing here.
    foreach(_part IN ITEMS networks others)
        add_test(
            NAME quant_lab_real_prices_${_part}
            COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_quant_lab_real_prices.py ${_part}
        )
        set_tests_properties(quant_lab_real_prices_${_part} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
    endforeach()
    # QUANTLIB: every catalogue calculation runs on its defaults; pricing/bond/swap/CDS/curve identities
    add_test(
        NAME ql_local
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_ql_local.py
    )
    set_tests_properties(ql_local PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77)
    # ALGO factor research: look-ahead ranks perfectly, random does not, IC = factor_rating's, run() offline
    add_test(
        NAME algo_factor_research
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_factor_research.py
    )
    set_tests_properties(algo_factor_research PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
    # OPTIMISE on an ALGO rule set: the screen's list of the rules' numbers is the engine's
    add_executable(algo_rule_knobs_dump services/algo_trading/algo_rule_knobs_dump.cpp)
    target_include_directories(algo_rule_knobs_dump PRIVATE ../src)
    target_link_libraries(algo_rule_knobs_dump PRIVATE Qt6::Core)
    set_target_properties(algo_rule_knobs_dump PROPERTIES UNITY_BUILD OFF)
    add_test(
        NAME algo_rule_knobs
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_algo_rule_knobs.py
                $<TARGET_FILE:algo_rule_knobs_dump> ${CMAKE_CURRENT_SOURCE_DIR}/../resources/algo/strategy_library.json
    )
    set_tests_properties(algo_rule_knobs PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
    # Quant Lab momentum backtest: signal known at yesterday's close (no look-ahead), costs on turnover
    add_test(
        NAME quantlab_backtest
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_quantlab_backtest.py
    )
    set_tests_properties(quantlab_backtest PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
    # Every QUANT LAB module answers one light command with its real libraries, offline: ok or FAIL per module
    add_test(
        NAME quant_lab_modules
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_quant_lab_modules.py ${_APP_TEST_PY1}
    )
    set_tests_properties(quant_lab_modules PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
    # FRED keyless (fred_data.py): error page ≠ empty series, "." ≠ 0, keyed shape
    add_test(
        NAME fred_data
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_fred_data.py
    )
    # Vendor price sources → the daemon's payload (NY-midnight bars, total-return
    # basis, Yahoo fallback). Runs the daemon-merge case only where yfinance is
    # importable; the venv interpreter is preferred when present (see _APP_TEST_PY).
    # QStringLiteral is UTF-16: a \xNN escape is one code unit, so UTF-8 byte
    # escapes there render as garbage. Guards every source file.
    add_test(
        NAME qstringliteral_escapes
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_qstringliteral_escapes.py
    )
    add_test(
        NAME price_sources
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_price_sources.py
    )
endif()

# ── Credential catalogue sync ────────────────────────────────────────────────
# The catalogue is generated from the scripts that read the keys, and is also
# the allow-list deciding which credentials survive into a child process. A
# key missing from it is DELETED from the subprocess environment, so the data
# source reports "not configured" for a key the user set correctly. This
# fails the build rather than letting that reach a user.

if(Python3_Interpreter_FOUND)
    add_test(
        NAME credential_catalogue_in_sync
        COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/gen_credential_catalogue.py --check
    )
endif()

# ── Live ticks: the price rule and the flash direction ──────────────────────
# A deepening fall shown as "▼ 1.30" after "▼ 1.25" must flash DOWN; a live
# price re-derives change from the quote's own previous close and never
# invents a day range from a single print.
add_executable(test_live_tick
    ui/test_live_tick.cpp
    ../src/ui/tables/TickFlashDelegate.cpp
    ../src/ui/theme/Theme.cpp
    ../src/ui/theme/ThemeManager.cpp
    ../src/core/logging/Logger.cpp
)
target_include_directories(test_live_tick PRIVATE ../src)
target_link_libraries(test_live_tick PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test)
set_target_properties(test_live_tick PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME live_tick COMMAND test_live_tick)
set_tests_properties(live_tick PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# ── Markets › WORLD: sessions, overnight line, rates maths, row status ───────
# Session state is computed in each exchange's own zone (DST, lunch breaks,
# Globex across midnight); the overnight line is fixed rules; a vendor null
# stays absent (a 0% yield / a −488bp spread is the bug class guarded).
add_executable(test_world_markets screens/test_world_markets.cpp)
target_include_directories(test_world_markets PRIVATE ../src)
target_link_libraries(test_world_markets PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_world_markets PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME world_markets COMMAND test_world_markets)

# ── Market conditions: MAs, percentiles, RSI/ADX regime, correlation, FRED ──
# A reading the history cannot support is NaN (never a guess); correlation
# pairs only common dates; FRED keys parse strictly and YoY needs the exact
# year-ago observation.
add_executable(test_market_conditions services/test_market_conditions.cpp)
target_include_directories(test_market_conditions PRIVATE ../src)
target_link_libraries(test_market_conditions PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_market_conditions PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME market_conditions COMMAND test_market_conditions)

# ── ER Report: derived figures, rule-based findings, prompts and parsers ─────
# Every number the report prints and every rule it applies; a vendor null
# stays NaN, and the model is never asked for a figure.
add_executable(test_report_model screens/test_report_model.cpp)
target_include_directories(test_report_model PRIVATE ../src)
target_link_libraries(test_report_model PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_report_model PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME report_model COMMAND test_report_model)

# The report rendered end to end on synthetic data: every section laid out,
# every chart produced, no "nan" on the page, PDF and HTML written.
add_executable(test_report_render
    screens/test_report_render.cpp
    ../src/screens/equity_research/ReportBuilder.cpp
    ../src/screens/equity_research/ReportCharts.cpp
    ../src/ui/theme/Theme.cpp ../src/ui/theme/ThemeManager.cpp ../src/core/logging/Logger.cpp)
target_include_directories(test_report_render PRIVATE ../src)
target_link_libraries(test_report_render PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::PrintSupport Qt6::Test)
set_target_properties(test_report_render PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME report_render COMMAND test_report_render)
set_tests_properties(report_render PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# ── IPO Watch: a company that has listed leaves the pre-IPO list ─────────────
add_executable(test_pre_ipo_listing screens/test_pre_ipo_listing.cpp)
target_include_directories(test_pre_ipo_listing PRIVATE ../src)
target_link_libraries(test_pre_ipo_listing PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_pre_ipo_listing PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME pre_ipo_listing COMMAND test_pre_ipo_listing)

# ── Colour scheme (docs/COLORS.md): contrast of the theme's text colours ─────
add_executable(test_theme_colors
    ui/test_theme_colors.cpp
    ../src/ui/theme/Theme.cpp ../src/ui/theme/ThemeManager.cpp ../src/core/logging/Logger.cpp)
target_include_directories(test_theme_colors PRIVATE ../src)
target_link_libraries(test_theme_colors PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test)
set_target_properties(test_theme_colors PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME theme_colors COMMAND test_theme_colors)
set_tests_properties(theme_colors PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# A second start while the first finterm is closing starts one, not none.
add_executable(test_second_start core/test_second_start.cpp)
target_include_directories(test_second_start PRIVATE ../src)
target_link_libraries(test_second_start PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_second_start PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME second_start COMMAND test_second_start)

# ── Futures: curve shape and carry, COT summary, the trade ticket ────────────
# Every number the Futures screen derives. The contract terms are checked
# against the exchanges' published dollars-per-tick; a vendor null stays NaN.
add_executable(test_futures_math services/test_futures_math.cpp)
target_include_directories(test_futures_math PRIVATE ../src)
target_link_libraries(test_futures_math PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_futures_math PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME futures_math COMMAND test_futures_math)

# The curve and positioning charts painted on synthetic data (gaps, stale
# months, the implied-rate view).
add_executable(test_futures_charts
    screens/test_futures_charts.cpp
    ../src/screens/futures/FuturesCharts.cpp
    ../src/ui/theme/Theme.cpp ../src/ui/theme/ThemeManager.cpp ../src/core/logging/Logger.cpp)
target_include_directories(test_futures_charts PRIVATE ../src)
target_link_libraries(test_futures_charts PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test)
set_target_properties(test_futures_charts PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME futures_charts COMMAND test_futures_charts)
set_tests_properties(futures_charts PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

if(Python3_Interpreter_FOUND)
    # Futures curve + COT shaping: absent stays None, expired/foreign rows drop.
    add_test(
        NAME futures_curve
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_futures_curve.py
    )
    set_tests_properties(futures_curve PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
    add_test(
        NAME pre_ipo_listings
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_pre_ipo_listings.py
    )
    set_tests_properties(pre_ipo_listings PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
    # ER Report data shaping: filing excerpts and quarterly rows.
    add_test(
        NAME report_data
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_report_data.py
    )
    set_tests_properties(report_data PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
endif()

if(Python3_Interpreter_FOUND)
    # Treasury par curve decode: blank tenor = None, refusal = error, newest first.
    add_test(
        NAME treasury_par_curve
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_treasury_par_curve.py
    )
    set_tests_properties(treasury_par_curve PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
    # CAPE sheet (Shiller's year.month dates) and Strategy's 8-K BTC Update.
    add_test(
        NAME market_valuation_data
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_market_valuation_data.py
    )
    set_tests_properties(market_valuation_data PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
    # Economics analytics engine: each analyzer dispatches its own analyses
    # (the file was spliced out of order once; time_series_analysis crashed).
    add_test(
        NAME economics_analytics_engine
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_economics_analytics_engine.py
    )
    set_tests_properties(economics_analytics_engine PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
    # The notebook's kernel: one namespace, in order, no deadline, interruptible.
    add_test(
        NAME notebook_kernel
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_notebook_kernel.py
    )
    set_tests_properties(notebook_kernel PROPERTIES TIMEOUT 120)
    # Alpha Arena's engine: portfolios from fills, no decision is not a HOLD, each
    # model at its own endpoint, older databases.
    add_test(
        NAME alpha_arena
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_alpha_arena.py
    )
    set_tests_properties(alpha_arena PROPERTIES TIMEOUT 60)
    # Futures / FX day change: the settle BEFORE the last reopen (a Saturday
    # ES=F read +0.11% against Friday's own settle while it was down 0.42%),
    # and Columbus / Veterans Day are trading days. 77 without pandas.
    add_test(
        NAME day_change_reference
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_day_change_reference.py
    )
    set_tests_properties(day_change_reference PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
    # EDGAR's daily index: company.*.idx since form.*.idx stopped (2026-12-07),
    # and only a day EDGAR moved past is a closed one.
    add_test(
        NAME edgar_index
        COMMAND ${_APP_TEST_PY} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_edgar_index.py
    )
    set_tests_properties(edgar_index PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
    # Quote prices from 1 to 100 keep 5 decimals (EUR/USD read 1.11).
    add_test(
        NAME price_precision
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_price_precision.py
    )
    set_tests_properties(price_precision PROPERTIES TIMEOUT 60)
endif()

# ── User alerts: crossing hysteresis, once per session, once per filing ──────
# Header-only rules (AlertRules.h): fire/re-arm, the day-move session key, the
# insider-cluster dedupe, absent ≠ 0, and the persistence round-trip.
add_executable(test_alert_rules services/test_alert_rules.cpp)
target_include_directories(test_alert_rules PRIVATE ../src)
target_link_libraries(test_alert_rules PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_alert_rules PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME alert_rules COMMAND test_alert_rules)

# ── AI assistant panel size (default 2x, clamped to 60% of the window) ───────
add_executable(test_chat_panel_size ai_chat/test_chat_panel_size.cpp)
target_include_directories(test_chat_panel_size PRIVATE ../src)
target_link_libraries(test_chat_panel_size PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_chat_panel_size PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME chat_panel_size COMMAND test_chat_panel_size)

# ── News tagging: tickers on evidence, MKT on market evidence ────────────────
add_executable(test_news_tagging services/test_news_tagging.cpp)
target_include_directories(test_news_tagging PRIVATE ../src)
target_link_libraries(test_news_tagging PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_news_tagging PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME news_tagging COMMAND test_news_tagging)

# ── Macro calendar (ECONOMIC CALENDAR widget + News WHAT'S ON) ───────────────
add_executable(test_macro_calendar services/test_macro_calendar.cpp)
target_include_directories(test_macro_calendar PRIVATE ../src)
target_link_libraries(test_macro_calendar PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_macro_calendar PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME macro_calendar COMMAND test_macro_calendar)
# "Today" is a local-calendar notion; pin the zone the fixtures are written in.
set_tests_properties(macro_calendar PROPERTIES ENVIRONMENT "TZ=America/New_York")

# ── News › WHAT'S ON model (merge, filter, de-dupe, bucket) ──────────────────
add_executable(test_whats_on_model screens/test_whats_on_model.cpp)
target_include_directories(test_whats_on_model PRIVATE ../src)
target_link_libraries(test_whats_on_model PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_whats_on_model PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME whats_on_model COMMAND test_whats_on_model)
set_tests_properties(whats_on_model PROPERTIES ENVIRONMENT "TZ=America/New_York")
# The drawer's labels mix ET clocks with the viewer's local day: the same
# expectations must hold west of, far east of, and at a half-hour offset to ET.
foreach(_wo_tz IN ITEMS America/Los_Angeles Asia/Tokyo Asia/Kolkata)
    string(REPLACE "/" "_" _wo_tz_name "${_wo_tz}")
    add_test(NAME whats_on_model_${_wo_tz_name} COMMAND test_whats_on_model)
    set_tests_properties(whats_on_model_${_wo_tz_name} PROPERTIES ENVIRONMENT "TZ=${_wo_tz}")
endforeach()

# ── Market-structure dates (NYSE holidays, early closes, opex, month ends) ────
add_executable(test_market_calendar services/test_market_calendar.cpp)
target_include_directories(test_market_calendar PRIVATE ../src)
target_link_libraries(test_market_calendar PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_market_calendar PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME market_calendar COMMAND test_market_calendar)

# ── Released macro numbers (FRED) + Treasury auctions (TreasuryDirect) ───────
add_executable(test_macro_releases services/test_macro_releases.cpp)
target_include_directories(test_macro_releases PRIVATE ../src)
target_link_libraries(test_macro_releases PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_macro_releases PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME macro_releases COMMAND test_macro_releases)
set_tests_properties(macro_releases PROPERTIES ENVIRONMENT "TZ=America/New_York")

# ── SOCIAL screen model (character counting, pre-flight, history links) ─────
add_executable(test_social_model screens/test_social_model.cpp)
target_include_directories(test_social_model PRIVATE ../src)
target_link_libraries(test_social_model PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_social_model PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME social_model COMMAND test_social_model)

# ── SOCIAL backend (connect / disconnect, enabled switch, launch record) ────
# Offline: fake HTTP and an in-memory keyring. Pins that secrets never come
# from argv, that nothing is stored until the network verified it, that X's
# disconnect keeps the developer app's keys, and that only the enabled
# networks can be published to or connected.
if(Python3_Interpreter_FOUND)
    add_test(
        NAME social_backend
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_social_backend.py
    )
    set_tests_properties(social_backend PROPERTIES TIMEOUT 60)
endif()

# ── One SQLite connection per thread ─────────────────────────────────────────
# Qt opens SQLite NOMUTEX; a connection shared across threads crashed the
# Windows build in qsqlite.dll. Pins per-thread connections, concurrent
# read/write, thread-owned transactions and reopen.
add_executable(test_db_threads
    storage/test_db_threads.cpp
    ../src/storage/sqlite/Database.cpp
    ../src/storage/sqlite/CacheDatabase.cpp
    ../src/storage/sqlite/ThreadConnections.cpp
    ../src/storage/sqlite/migrations/MigrationRunner.cpp
    ../src/core/logging/Logger.cpp
)
target_include_directories(test_db_threads PRIVATE ../src)
target_link_libraries(test_db_threads PRIVATE Qt6::Core Qt6::Sql Qt6::Test)
set_target_properties(test_db_threads PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME db_threads COMMAND test_db_threads)

# ── AUTH: PIN rules, the stored hash forms, the recovery key ────────────────
add_executable(test_pin_policy
    auth/test_pin_policy.cpp
    ../src/auth/PinPolicy.cpp
    ../src/core/util/SecureRandom.cpp
)
target_include_directories(test_pin_policy PRIVATE ../src)
target_link_libraries(test_pin_policy PRIVATE Qt6::Core Qt6::Network Qt6::Test)
if(WIN32)
    target_link_libraries(test_pin_policy PRIVATE bcrypt)
endif()
set_target_properties(test_pin_policy PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME pin_policy COMMAND test_pin_policy)

# ── HOST CPU: downloads follow the hardware, not an emulated process ─────────
add_executable(test_host_cpu
    core/test_host_cpu.cpp
    ../src/core/util/HostCpu.cpp
)
target_include_directories(test_host_cpu PRIVATE ../src)
target_link_libraries(test_host_cpu PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_host_cpu PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME host_cpu COMMAND test_host_cpu)

# ── XWAYLAND SCALE: the AppImage's size on GNOME's Wayland session ───────────
add_executable(test_xwayland_scale core/test_xwayland_scale.cpp)
target_include_directories(test_xwayland_scale PRIVATE ../src)
target_link_libraries(test_xwayland_scale PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_xwayland_scale PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME xwayland_scale COMMAND test_xwayland_scale)

# ── DATA FAILURE: what a failed load tells the user ─────────────────────────
add_executable(test_data_failure
    core/test_data_failure.cpp
    ../src/core/errors/DataFailure.cpp
)
target_include_directories(test_data_failure PRIVATE ../src)
target_link_libraries(test_data_failure PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_data_failure PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME data_failure COMMAND test_data_failure)

# ── Data upgrade at startup (backup, migrate every user DB, newer data, rollback)
add_executable(test_data_upgrade
    core/test_data_upgrade.cpp
    ../src/core/setup/DataUpgrade.cpp
    ../src/storage/sqlite/migrations/MigrationRunner.cpp
    ../src/core/logging/Logger.cpp
)
target_include_directories(test_data_upgrade PRIVATE ../src)
target_link_libraries(test_data_upgrade PRIVATE Qt6::Core Qt6::Sql Qt6::Test)
set_target_properties(test_data_upgrade PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME data_upgrade COMMAND test_data_upgrade)

# ── The package installing itself (Linux: image, launcher, update, uninstall)
add_executable(test_install
    core/test_install.cpp
    ../src/core/setup/Install.cpp
    ../src/core/config/BuildInfo.cpp
    ../src/core/logging/Logger.cpp
)
target_include_directories(test_install PRIVATE ../src)
target_link_libraries(test_install PRIVATE Qt6::Core Qt6::Test)
set_target_properties(test_install PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME install COMMAND test_install)

# ── A profile's data as one file: export, import, refusals
add_executable(test_data_transfer
    core/test_data_transfer.cpp
    ../src/core/setup/DataTransfer.cpp
    ../src/core/logging/Logger.cpp
)
target_include_directories(test_data_transfer PRIVATE ../src)
target_link_libraries(test_data_transfer PRIVATE Qt6::Core Qt6::Sql Qt6::Test)
set_target_properties(test_data_transfer PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME data_transfer COMMAND test_data_transfer)

# ── Workflow executor: branch routing (an order below a skipped safety branch never runs)
add_executable(test_workflow_executor
    services/workflow/test_workflow_executor.cpp
    ../src/services/workflow/WorkflowExecutor.cpp
    ../src/services/workflow/ExecutionHooks.cpp
    ../src/services/workflow/ConfirmationService.cpp
    ../src/services/workflow/ExpressionEngine.cpp
    ../src/services/workflow/AuditLogger.h
    ../src/core/logging/Logger.cpp)
target_include_directories(test_workflow_executor PRIVATE ../src)
target_link_libraries(test_workflow_executor PRIVATE Qt6::Core Qt6::Widgets Qt6::Sql Qt6::Test)
set_target_properties(test_workflow_executor PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME workflow_executor COMMAND test_workflow_executor)
# A QtTest slot ending in "_data" is a data table, never a test: none may lack its test.
add_test(NAME qtest_data_names COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/test_qtest_data_names.py)
# The live-order question is a real dialog: headless.
set_tests_properties(workflow_executor PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# ── API Call node: a retry never repeats a request the server may have received
add_executable(test_workflow_http
    services/workflow/test_workflow_http.cpp
    ../src/services/workflow/adapters/WorkflowHttp.cpp)
target_include_directories(test_workflow_http PRIVATE ../src)
target_link_libraries(test_workflow_http PRIVATE Qt6::Core Qt6::Network Qt6::Test)
set_target_properties(test_workflow_http PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
add_test(NAME workflow_http COMMAND test_workflow_http)

# ── Backtesting tab (from FinceptTerminal, AGPL-3.0) ─────────────────────────
# QtCore-only rules of the screen: the provider protocol (progress lines; a killed,
# cancelled or envelope-less process is never an empty success), the request the
# screen sends (exact provider keys), contract-v2 parsing + export text on the
# engines' own samples (scripts/Analytics/backtesting/tests/data, made by
# make_samples.py), and the pure geometry / range rules of the charts and layouts.
function(finterm_bt_test _name)
    add_executable(${_name} ${ARGN})
    target_include_directories(${_name} PRIVATE ../src)
    target_link_libraries(${_name} PRIVATE Qt6::Core Qt6::Test)
    set_target_properties(${_name} PROPERTIES UNITY_BUILD OFF AUTOMOC ON)
    add_test(NAME ${_name} COMMAND ${_name})
endfunction()
finterm_bt_test(tst_backtest_protocol screens/backtesting/tst_backtest_protocol.cpp
    ../src/services/backtesting/BacktestRunProtocol.cpp)
finterm_bt_test(tst_backtest_request screens/backtesting/tst_backtest_request.cpp
    ../src/services/backtesting/BacktestRequest.cpp)
finterm_bt_test(tst_backtest_result_model screens/backtesting/tst_backtest_result_model.cpp
    ../src/services/backtesting/BacktestResultModel.cpp
    ../src/services/backtesting/BacktestExportText.cpp)
set_tests_properties(tst_backtest_result_model PROPERTIES ENVIRONMENT
    "FINTERM_BT_TEST_DATA=${CMAKE_CURRENT_SOURCE_DIR}/../scripts/Analytics/backtesting/tests/data")
# The backtest report: the screen's snapshot rows, warnings, synthetic banner, trade cap, chart, HTML + PDF
finterm_bt_test(tst_bt_report screens/backtesting/tst_bt_report.cpp
    ../src/screens/backtesting/BtReport.cpp
    ../src/screens/backtesting/BtOverviewRows.cpp
    ../src/screens/backtesting/BtFormat.cpp
    ../src/services/backtesting/BacktestResultModel.cpp
    ../src/ui/formatting/FormatSettings.cpp
    ../src/ui/formatting/CurrencyTable.cpp
    ../src/ui/formatting/LocaleFormat.cpp
    ../src/ui/formatting/DateFormat.cpp)
target_link_libraries(tst_bt_report PRIVATE Qt6::Gui Qt6::Widgets Qt6::PrintSupport)
set_tests_properties(tst_bt_report PROPERTIES ENVIRONMENT
    "FINTERM_BT_TEST_DATA=${CMAKE_CURRENT_SOURCE_DIR}/../scripts/Analytics/backtesting/tests/data;QT_QPA_PLATFORM=offscreen")
finterm_bt_test(tst_chart_ranges screens/backtesting/tst_chart_ranges.cpp)
# TimeSeriesChart::set_x_domain (a replay's window from its first bar)
finterm_bt_test(tst_ts_chart_domain ui/tst_ts_chart_domain.cpp
    ../src/ui/charts/TimeSeriesChart.cpp
    ../src/ui/charts/TsChartPaint.cpp
    ../src/ui/charts/ChartAxisTicks.cpp
    ../src/ui/charts/ChartKit.cpp
    ../src/ui/charts/ChartExport.cpp
    ../src/ui/theme/Theme.cpp
    ../src/ui/theme/ThemeManager.cpp
    ../src/ui/theme/ThemePalettes.cpp
    ../src/core/logging/Logger.cpp)
target_link_libraries(tst_ts_chart_domain PRIVATE Qt6::Gui Qt6::Widgets)
# The mouse wheel over a TimeSeriesChart: scrolls a page that scrolls, zooms with Ctrl
finterm_bt_test(tst_ts_chart_wheel ui/tst_ts_chart_wheel.cpp
    ../src/ui/charts/TimeSeriesChart.cpp
    ../src/ui/charts/TsChartPaint.cpp
    ../src/ui/charts/ChartAxisTicks.cpp
    ../src/ui/charts/ChartKit.cpp
    ../src/ui/charts/ChartExport.cpp
    ../src/ui/theme/Theme.cpp
    ../src/ui/theme/ThemeManager.cpp
    ../src/ui/theme/ThemePalettes.cpp
    ../src/core/logging/Logger.cpp)
target_link_libraries(tst_ts_chart_wheel PRIVATE Qt6::Gui Qt6::Widgets)
# STRATEGY › PAPER TRADE: the last final close (New York time) and the next-open action
finterm_bt_test(tst_paper_rules screens/algo_trading/tst_paper_rules.cpp
    ../src/screens/algo_trading/PaperRules.cpp)
# QUANT LAB › Indicator Ranking: the $10,000 results in words, and the list of stocks the page starts with
finterm_bt_test(tst_factor_words screens/algo_trading/tst_factor_words.cpp
    ../src/ui/formatting/FormatSettings.h
    ../src/ui/formatting/FormatSettings.cpp
    ../src/ui/formatting/CurrencyTable.cpp
    ../src/ui/formatting/LocaleFormat.cpp
    ../src/ui/formatting/DateFormat.cpp)
set_tests_properties(tst_factor_words PROPERTIES ENVIRONMENT
    "FINTERM_UNIVERSES=${CMAKE_CURRENT_SOURCE_DIR}/../scripts/ai_quant_lab/qlib_universes.json")
# STRATEGY › PAPER TRADE: the replay's charts and the account's value fit on the page (the test stands in for the services)
finterm_bt_test(tst_paper_panel screens/algo_trading/tst_paper_panel.cpp
    ../src/screens/algo_trading/PaperPanel.cpp
    ../src/screens/algo_trading/PaperRules.cpp
    ../src/screens/algo_trading/ReplayView.cpp
    ../src/services/algo_trading/AlgoTradingService.h
    ../src/services/backtesting/BacktestingService.h
    ../src/services/backtesting/BacktestRequest.cpp
    ../src/ui/formatting/FormatSettings.cpp
    ../src/ui/formatting/CurrencyTable.cpp
    ../src/ui/formatting/LocaleFormat.cpp
    ../src/ui/formatting/DateFormat.cpp
    ../src/ui/charts/TimeSeriesChart.cpp
    ../src/ui/charts/TsChartPaint.cpp
    ../src/ui/charts/ChartAxisTicks.cpp
    ../src/ui/charts/ChartKit.cpp
    ../src/ui/charts/ChartExport.cpp
    ../src/ui/theme/Theme.cpp
    ../src/ui/theme/ThemeManager.cpp
    ../src/ui/theme/ThemePalettes.cpp
    ../src/core/logging/Logger.cpp)
target_link_libraries(tst_paper_panel PRIVATE Qt6::Gui Qt6::Widgets)
finterm_bt_test(tst_ts_chart_panes screens/backtesting/tst_ts_chart_panes.cpp)
finterm_bt_test(tst_flow_layout screens/backtesting/tst_flow_layout.cpp)
finterm_bt_test(tst_sensitivity_grid screens/backtesting/tst_sensitivity_grid.cpp)
finterm_bt_test(tst_number_format screens/backtesting/tst_number_format.cpp
    ../src/ui/formatting/FormatSettings.h
    ../src/ui/formatting/FormatSettings.cpp
    ../src/ui/formatting/CurrencyTable.cpp
    ../src/ui/formatting/LocaleFormat.cpp
    ../src/ui/formatting/DateFormat.cpp)
finterm_bt_test(tst_autoload_logic screens/backtesting/tst_autoload_logic.cpp
    ../src/ui/widgets/AutoLoadPolicy.cpp
    ../src/ui/widgets/Requirements.cpp)
finterm_bt_test(tst_input_memory screens/backtesting/tst_input_memory.cpp
    ../src/ui/widgets/AutoLoadPolicy.cpp)

# ── all_tests: build every test executable without the app ───────────────────
# CI (.github/workflows/tests.yml) builds this target and runs ctest.
get_property(_finterm_test_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
add_custom_target(all_tests)
foreach(_t IN LISTS _finterm_test_targets)
    get_target_property(_type ${_t} TYPE)
    if(_type STREQUAL "EXECUTABLE")
        add_dependencies(all_tests ${_t})
    endif()
endforeach()


