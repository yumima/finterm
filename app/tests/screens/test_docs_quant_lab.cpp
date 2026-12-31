// test_docs_quant_lab.cpp — the help lists the modules and models the AI Quant Lab has.
//
// The page is built for real and compared with all_quant_modules() and
// trainable_models(), the lists the screen itself uses, so no module, model or
// number is written here.

#include "screens/docs/DocsScreen.h"
#include "services/ai_quant_lab/AIQuantLabTypes.h"

#include <QLabel>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSet>
#include <QTest>

using finterm::screens::DocsScreen;
using finterm::services::quant::all_quant_modules;
using finterm::services::quant::kListedModels;
using finterm::services::quant::trainable_models;

namespace {

QLabel* modules_heading(const DocsScreen& docs) {
    for (auto* label : docs.findChildren<QLabel*>())
        if (label->text().contains("MODULES ("))
            return label;
    return nullptr;
}

QLabel* section_heading(const DocsScreen& docs, const QString& title) {
    for (auto* label : docs.findChildren<QLabel*>())
        if (label->text().contains(title))
            return label;
    return nullptr;
}

QString section_text(const QLabel* heading) {
    for (auto* label : heading->parentWidget()->findChildren<QLabel*>())
        if (label != heading)
            return label->text();
    return {};
}

} // namespace

class TestDocsQuantLab : public QObject {
    Q_OBJECT

  private slots:
    void lists_the_modules_of_the_screen() {
        DocsScreen docs;
        auto* heading = modules_heading(docs);
        QVERIFY(heading);
        const auto modules = all_quant_modules();
        QVERIFY2(heading->text().contains(QString("(%1)").arg(modules.size())), qPrintable(heading->text()));

        QLabel* body = nullptr;
        for (auto* label : heading->parentWidget()->findChildren<QLabel*>())
            if (label != heading)
                body = label;
        QVERIFY(body);

        QStringList listed;
        for (const auto& line : body->text().split('\n'))
            if (line.startsWith("■  "))
                listed << line;
        QStringList expected;
        for (const auto& mod : modules)
            expected << "■  " + mod.label + " — " + mod.description;
        QCOMPARE(listed, expected);
    }

    // QUANT LAB's rows are made from these two lists: a module whose stage is missing or misspelt
    // would be in the list and on no page.
    void every_module_is_on_a_page() {
        const auto stages = finterm::services::quant::quant_stages();
        QStringList expected, found;
        for (const auto& s : stages)
            if (s.id != "PRICING") // the QuantLib page: no modules
                expected << s.id;
        QSet<QString> ids;
        for (const auto& m : all_quant_modules()) {
            QVERIFY2(!ids.contains(m.id), qPrintable(m.id));
            ids.insert(m.id);
            if (found.isEmpty() || found.last() != m.category)
                found << m.category;
        }
        QCOMPARE(found, expected); // each stage once, in order, none empty
        // The steps come first, the toolboxes after them: one rule in the header.
        for (int i = 1; i < stages.size(); ++i)
            QVERIFY(stages[i - 1].step || !stages[i].step);
    }

    void every_number_of_modules_is_the_size_of_the_list() {
        DocsScreen docs;
        QWidget* page = modules_heading(docs);
        while (page && !qobject_cast<QScrollArea*>(page))
            page = page->parentWidget();
        QVERIFY(page);

        static const QRegularExpression number("(\\d+)[ -]module");
        int found = 0;
        for (auto* label : page->findChildren<QLabel*>()) {
            auto matches = number.globalMatch(label->text());
            while (matches.hasNext()) {
                QCOMPARE(matches.next().captured(1).toInt(), int(all_quant_modules().size()));
                ++found;
            }
        }
        QVERIFY(found > 0);
    }

    void names_the_models_you_can_train() {
        DocsScreen docs;
        auto* heading = section_heading(docs, "MODELS YOU CAN TRAIN (");
        QVERIFY(heading);
        const QStringList models = trainable_models();
        QVERIFY2(heading->text().contains(QString("(%1)").arg(models.size())), qPrintable(heading->text()));

        const QString text = section_text(heading);
        QStringList listed;
        for (const auto& line : text.split('\n'))
            if (line.startsWith("■  "))
                listed << line.mid(3);
        QCOMPARE(listed, models);
        QVERIFY2(text.contains(QRegularExpression(QString("\\b%1\\b").arg(kListedModels))), qPrintable(text));
    }

    void path_in_order() {
        DocsScreen docs;
        auto* heading = section_heading(docs, "FROM DATASET TO SIGNALS");
        QVERIFY(heading);
        const QStringList lines = section_text(heading).split('\n');
        const QStringList steps = {"1. DATASET", "2. TRAIN", "3. BACKTEST", "4. SIGNALS"};
        QCOMPARE(lines.size(), steps.size());
        for (int i = 0; i < steps.size(); ++i)
            QVERIFY2(lines[i].startsWith(steps[i]), qPrintable(lines[i]));
        // With no dataset the form is already open and no button reads BUILD FROM YAHOO.
        QVERIFY2(lines[0].contains("With no dataset yet the build form is already open; otherwise BUILD FROM YAHOO "
                                   "opens it."),
                 qPrintable(lines[0]));
        // Backtesting is a module of its own: the steps must lead to the tabs of Model Library.
        QVERIFY2(lines[1].contains("in Model Library open the Train Model tab"), qPrintable(lines[1]));
        QVERIFY2(lines[2].contains("in Model Library open the Backtest tab"), qPrintable(lines[2]));
    }

    void no_false_claims() {
        DocsScreen docs;
        QWidget* page = modules_heading(docs);
        while (page && !qobject_cast<QScrollArea*>(page))
            page = page->parentWidget();
        QVERIFY(page);

        const QStringList claims = {"30+", "Few-shot", "AutoML", "latency optimization", "Real-time"};
        for (auto* label : page->findChildren<QLabel*>())
            for (const auto& claim : claims)
                QVERIFY2(!label->text().contains(claim, Qt::CaseInsensitive), qPrintable(label->text()));
    }
};

QTEST_MAIN(TestDocsQuantLab)
#include "test_docs_quant_lab.moc"
