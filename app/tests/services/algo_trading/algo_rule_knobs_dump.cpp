// Prints algo_rule_knobs() of every strategy in the ALGO library (argv[1]) as JSON, for
// tests/scripts/test_algo_rule_knobs.py to compare with rules.py knobs().
#include "services/algo_trading/AlgoTradingTypes.h"

#include <QFile>
#include <QJsonDocument>
#include <cstdio>

using namespace finterm::services::algo;

int main(int argc, char** argv) {
    if (argc < 2)
        return 2;
    QFile f(QString::fromLocal8Bit(argv[1]));
    if (!f.open(QIODevice::ReadOnly))
        return 2;
    QJsonObject out;
    for (const QJsonValue& v : QJsonDocument::fromJson(f.readAll()).object().value("strategies").toArray()) {
        const QJsonObject s = v.toObject();
        QJsonArray knobs;
        for (const AlgoRuleKnob& k : algo_rule_knobs(QJsonObject{{"entry", s.value("entry")}, {"exit", s.value("exit")}}))
            knobs.append(QJsonObject{{"id", k.id}, {"label", k.label}, {"type", k.whole ? "int" : "float"},
                                     {"default", k.value}, {"min", k.min}, {"max", k.max}, {"step", k.step}});
        out.insert(s.value("id").toString(), knobs);
    }
    std::fputs(QJsonDocument(out).toJson(QJsonDocument::Compact).constData(), stdout);
    return 0;
}
