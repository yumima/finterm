// src/services/ma_analytics/MAAnalyticsTypes.h
#pragma once
#include <QColor>
#include <QJsonObject>
#include <QString>
#include <QVector>

namespace finterm::services::ma {

// ── Module definitions ──────────────────────────────────────────────────────

enum class ModuleId { Valuation, Merger, Deals, Startup, Fairness, Industry, Advanced, Comparison };

struct ModuleInfo {
    ModuleId id;
    QString key; // string key for switch/map
    QString label;
    QString short_label;
    QString category; // CORE, SPECIALIZED, ANALYTICS
    QColor color;
};

/// The one accent of every module's tabs and buttons (ui::colors::AMBER).
inline const QColor kModuleAccent(0xd9, 0x77, 0x06);

inline QVector<ModuleInfo> all_modules() {
    return {
        {ModuleId::Valuation, "valuation", "Valuation Toolkit", "VAL", "CORE", kModuleAccent},
        {ModuleId::Merger, "merger", "Merger Analysis", "MRG", "CORE", kModuleAccent},
        {ModuleId::Deals, "deals", "Deal Database", "DDB", "CORE", kModuleAccent},
        {ModuleId::Startup, "startup", "Startup Valuation", "STV", "SPECIALIZED", kModuleAccent},
        {ModuleId::Fairness, "fairness", "Fairness Opinion", "FOP", "SPECIALIZED", kModuleAccent},
        {ModuleId::Industry, "industry", "Industry Metrics", "IND", "SPECIALIZED", kModuleAccent},
        {ModuleId::Advanced, "advanced", "Advanced Analytics", "ADV", "ANALYTICS", kModuleAccent},
        {ModuleId::Comparison, "comparison", "Deal Comparison", "CMP", "ANALYTICS", kModuleAccent},
    };
}

inline QStringList module_capabilities(ModuleId id) {
    switch (id) {
        case ModuleId::Valuation:
            return {"DCF Analysis", "LBO Modeling (Returns, Model, Debt Schedule, Sensitivity)", "Trading Comparables",
                    "Precedent Transactions"};
        case ModuleId::Merger:
            return {"Accretion / Dilution Analysis", "Revenue & Cost Synergies",
                    "Deal Structure (Payment, Earnout, Exchange, Collar, CVR)", "Pro Forma Financials"};
        case ModuleId::Deals:
            return {"Deal Database & Search", "SEC Filing Scanner (EDGAR)", "Auto-Parse Deal Indicators",
                    "Confidence Scoring"};
        case ModuleId::Startup:
            return {"Berkus Method",        "Scorecard Method",      "VC Method",
                    "First Chicago Method", "Risk Factor Summation", "Comprehensive (All Methods)"};
        case ModuleId::Fairness:
            return {"Fairness Analysis & Conclusion", "Premium Analysis (Multi-Period)", "Process Quality Assessment"};
        case ModuleId::Industry:
            return {"Technology (SaaS, Marketplace, Semi)", "Healthcare (Pharma, Biotech, Devices)",
                    "Financial Services (Banking, Insurance, AM)"};
        case ModuleId::Advanced:
            return {"Monte Carlo Simulation (1K-100K runs)", "Regression Analysis (OLS, Multiple)"};
        case ModuleId::Comparison:
            return {"Side-by-Side Deal Comparison", "Deal Rankings", "Premium Benchmarking",
                    "Payment Structure Analysis", "Industry Analysis"};
    }
    return {};
}

// ── Result types ────────────────────────────────────────────────────────────

} // namespace finterm::services::ma
