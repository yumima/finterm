// src/services/ai_quant_lab/AIQuantLabTypes.h
#pragma once
#include <QColor>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

namespace finterm::services::quant {

// ── Module definitions ──────────────────────────────────────────────────────

struct QuantModule {
    QString id;
    QString label;
    QString short_label;
    QString category; // the id of its stage: quant_stages()
    // Identity colour, written for the dark theme: draw it through
    // ui::colors::legible() (text, lines) or ui::colors::tint() (fills).
    QColor color;
    QString script; // Python script to call
    QString description;
};

/// The one accent of every module's tabs and buttons (ui::colors::AMBER).
inline const QColor kModuleAccent(0xd9, 0x77, 0x06);

// The number of models list_models in qlib_service.py returns; kept true by test_quant_lab_defaults.py.
inline constexpr int kListedModels = 16;

inline QStringList trainable_models();

// In the order QUANT LAB shows them: by stage, then along the stage.
inline QVector<QuantModule> all_quant_modules() {
    return {
        // DATA
        {"data_processors", "Data Processors", "PROC", "DATA", kModuleAccent,
         "ai_quant_lab/qlib_data_processors.py", "Clean and scale columns: zscore, winsorize, cs_rank, tanh, fillna"},
        {"feature_engineering", "Feature Engineering", "FEAT", "DATA", kModuleAccent,
         "ai_quant_lab/qlib_feature_engineering.py", "Technical indicators, factor selection, expression engine"},

        // FACTORS
        {"factor_discovery", "Factor Discovery", "FACTOR", "FACTORS", kModuleAccent, "ai_quant_lab/qlib_service.py",
         "Discover alpha factors using Qlib framework"},
        {"indicator_ranking", "Indicator Ranking", "RANK", "FACTORS", kModuleAccent,
         "algo_trading/factor_research.py", "Does an indicator rank stocks by their next returns? Measured after costs"},
        {"factor_evaluation", "Factor Evaluation", "EVAL", "FACTORS", kModuleAccent,
         "ai_quant_lab/qlib_evaluation.py", "IC metrics, factor returns, risk metrics, factor scoring"},
        {"deep_agent", "Deep Agent", "DAGENT", "FACTORS", kModuleAccent, "agents/rdagents/cli.py",
         "Autonomous AI research agent (RD-Agent)"},

        // MODELS
        {"model_library", "Model Library", "MODEL", "MODELS", kModuleAccent, "ai_quant_lab/qlib_service.py",
         QString("%1 models listed, %2 to train: %3")
             .arg(kListedModels)
             .arg(trainable_models().size())
             .arg(trainable_models().join(", "))},
        {"advanced_models", "Advanced Models", "ADV", "MODELS", kModuleAccent,
         "ai_quant_lab/qlib_advanced_models.py", "LSTM, GRU and Transformer sequence models (PyTorch)"},
        {"rolling_retraining", "Rolling Retraining", "ROLL", "MODELS", kModuleAccent,
         "ai_quant_lab/qlib_rolling_retraining.py", "Retrain a model on moving windows, when you start it"},
        {"online_learning", "Online Learning", "ONLINE", "MODELS", kModuleAccent,
         "ai_quant_lab/qlib_online_learning.py", "Incremental learning with concept drift detection"},
        {"meta_learning", "Meta Learning", "META", "MODELS", kModuleAccent, "ai_quant_lab/qlib_meta_learning.py",
         "Compare models, combine them and tune their settings"},
        {"rl_trading", "RL Trading", "RL", "MODELS", kModuleAccent, "ai_quant_lab/qlib_rl.py",
         "Reinforcement learning: PPO, DQN, A2C, SAC, TD3"},

        // PORTFOLIO
        {"strategy_builder", "Strategy Builder", "STRAT", "PORTFOLIO", kModuleAccent,
         "ai_quant_lab/qlib_strategy.py", "TopK-Dropout, Risk Parity, portfolio metrics"},
        {"portfolio_opt", "Portfolio Optimization", "PORTOPT", "PORTFOLIO", kModuleAccent,
         "ai_quant_lab/qlib_portfolio_opt.py", "Black-Litterman, HRP, Min-Variance, Max-Sharpe, EF"},
        {"backtesting", "Backtesting", "BTEST", "PORTFOLIO", kModuleAccent, "ai_quant_lab/qlib_advanced_backtest.py",
         "Backtests of momentum and equal-weight strategies on daily prices"},
        {"quant_reporting", "Quant Reporting", "REPORT", "PORTFOLIO", kModuleAccent,
         "ai_quant_lab/qlib_reporting.py", "IC reports, cumulative returns, risk analysis, model performance"},

        // SIGNALS
        {"live_signals", "Live Signals", "SIGNAL", "SIGNALS", kModuleAccent, "ai_quant_lab/qlib_service.py",
         "Scores and ranks stocks with a trained model, from daily prices"},
        {"hft", "High Frequency Trading", "HFT", "SIGNALS", kModuleAccent, "ai_quant_lab/qlib_high_frequency.py",
         "Live crypto order book, market-making quotes, slippage, toxic flow"},

        // STATISTICS
        {"cfa_quant", "CFA Quant", "CFA", "STATISTICS", kModuleAccent, "Analytics/quant_analytics_cli.py",
         "Trend, ARIMA, ML prediction, PCA, bootstrap"},
        {"gs_quant", "GS Quant", "GS", "STATISTICS", kModuleAccent, "Analytics/gs_quant_wrapper/gs_quant_service.py",
         "Risk metrics, portfolio analytics, options Greeks, VaR, component VaR"},
        {"statsmodels", "Statsmodels", "STATS", "STATISTICS", kModuleAccent,
         "Analytics/statsmodels_wrapper/statsmodels_service.py",
         "OLS, ARIMA, stationarity, ACF/PACF, Granger, cointegration, rolling beta, regimes, PCA, STL"},
        {"functime", "Functime", "FUNC", "STATISTICS", kModuleAccent,
         "Analytics/functime_wrapper/functime_service.py",
         "Forecasting, anomaly detection, seasonality, intervals, stationarity"},
        {"fortitudo", "Fortitudo", "FORT", "STATISTICS", kModuleAccent,
         "Analytics/fortitudo_tech_wrapper/fortitudo_service.py",
         "Portfolio metrics, MV/CVaR optimization, efficient frontier, exp-decay weights"},
        {"gluonts", "GluonTS", "GLUON", "STATISTICS", kModuleAccent, "Analytics/gluonts_wrapper/gluonts_service.py",
         "Probabilistic + quantile forecasts, distribution fits, forecast evaluation, baselines"},

        // REMOVED: {"pattern_intelligence", …, "Analytics/technical_indicators.py"}
        //
        // The module was registered — so it appeared in the AI Quant Lab
        // and could be opened and run — but it could not work, in two
        // independent ways:
        //
        //   1. No panel or result display is wired for it (see the note at the
        //      top of QuantModulePanel_AIMLDisplays.cpp), so it fell through to
        //      build_generic_panel().
        //   2. Its target, scripts/Analytics/technical_indicators.py, is a
        //      LIBRARY. Its main() accepts exactly one command — "test" — which
        //      fabricates prices with np.random.seed(42) and returns indicators
        //      computed over that synthetic series. Every other command returns
        //      {"error": "Unknown command: …"}.
        //
        // So the module either errored or, on the one command it accepts,
        // returned indicators derived from random numbers with no indication
        // they were synthetic. Removed rather than left shipping.
        //
        // To restore it properly: give technical_indicators.py a real command
        // surface over user-supplied OHLCV (the uniform
        // `python <script> <command> [args…] → JSON` ABI the other 21 modules
        // use), then add a panel + display and re-register here.
    };
}

// The models Train Model offers, in the order of its combo box (QuantModulePanel_Misc.cpp).
// Defined after the module table: tests read the table as text and would take this list for a module.
inline QStringList trainable_models() {
    return {"lightgbm", "xgboost", "catboost", "linear", "lstm", "gru", "transformer"};
}

/// A page of QUANT LAB: a step of the path from data to signals, or a toolbox beside it.
struct QuantStage {
    QString id; // QuantModule::category; the label too
    QString description;
    bool step; // on the path
};

inline QVector<QuantStage> quant_stages() {
    return {
        {"DATA", "Clean the columns and make the inputs a model learns from", true},
        {"FACTORS", "Find what ranks stocks by their next returns, and measure it", true},
        {"MODELS", "Train models on the factors and keep them current", true},
        {"PORTFOLIO", "Turn scores into weights, backtest them and report", true},
        {"SIGNALS", "What the models and the order book say now", true},
        {"STATISTICS", "Forecasts, risk and tests on any series", false},
        {"PRICING", "Options, bonds, swaps and curves on the QuantLib library", false}, // QuantLibScreen: no modules
    };
}

} // namespace finterm::services::quant
