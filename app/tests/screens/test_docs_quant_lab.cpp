// test_docs_quant_lab.cpp — the help lists the modules the AI Quant Lab has.
//
// The page is built for real and compared with all_quant_modules(), the list
// the screen itself uses, so no module or number is written here.

#include "screens/docs/DocsScreen.h"
#include "services/ai_quant_lab/AIQuantLabTypes.h"

#include <QLabel>
#include <QRegularExpression>
#include <QScrollArea>
#include <QTest>

using finterm::screens::DocsScreen;
using finterm::services::quant::all_quant_modules;

namespace {

QLabel* modules_heading(const DocsScreen& docs) {
    for (auto* label : docs.findChildren<QLabel*>())
        if (label->text().contains("MODULES ("))
            return label;
    return nullptr;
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
};

QTEST_MAIN(TestDocsQuantLab)
#include "test_docs_quant_lab.moc"
