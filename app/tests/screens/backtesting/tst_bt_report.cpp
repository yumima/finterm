// tests/screens/backtesting/tst_bt_report.cpp
//
// The backtest report (BtReport): it prints the OVERVIEW snapshot rows the screen shows, the engine's
// warnings, the synthetic-data banner, the trades (capped, with a note), an equity chart that is drawn,
// and escapes what it did not write; the web page inlines its chart and the PDF has pages.
#include "screens/backtesting/BtFormat.h"
#include "screens/backtesting/BtReport.h"
#include "services/backtesting/BacktestResultModel.h"

#include <QFile>
#include <QApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

using namespace finterm::services::backtest;
using namespace finterm::screens::bt;

namespace {

QJsonObject sample_data(const char* name) {
    const QString root = qEnvironmentVariable("FINTERM_BT_TEST_DATA");
    QFile f(root + QLatin1Char('/') + QLatin1String(name));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(f.readAll()).object().value(QStringLiteral("data")).toObject();
}

struct Built {
    QString html;
    QHash<QString, QImage> images;
};

Built build(const BtRun& run) {
    Built b;
    b.html = bt_report_html(run, 800, 1.0, [&b](const QString& id, const QImage& img) {
        b.images.insert(id, img);
        return QStringLiteral("report:/") + id;
    });
    return b;
}

} // namespace

class TestBtReport : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        const QJsonObject d = sample_data("sample_run_backtest.json");
        QVERIFY2(!d.isEmpty(), "sample_run_backtest.json not found (FINTERM_BT_TEST_DATA)");
        run_ = parse_backtest(d);
        QVERIFY(run_.equity.size() > 10 && !run_.trades.isEmpty());
    }

    void prints_the_screens_rows() {
        const Built b = build(run_);
        const QVector<BtKvSection> sections = bt_overview_sections(run_);
        QCOMPARE(sections.size(), 5);
        int rows = 0;
        for (const BtKvSection& s : sections) {
            QVERIFY2(b.html.contains(s.title.toHtmlEscaped()), qPrintable(s.title));
            for (const BtKv& kv : s.rows) {
                const QString pair = QStringLiteral("%1</td>").arg(kv.key.toHtmlEscaped());
                QVERIFY2(b.html.contains(pair), qPrintable(kv.key));
                QVERIFY2(b.html.contains(QStringLiteral(">%1</td>").arg(kv.value.toHtmlEscaped())),
                         qPrintable(kv.key + QStringLiteral(" = ") + kv.value));
                ++rows;
            }
        }
        QVERIFY(rows >= 25);
    }

    void draws_the_equity_chart() {
        const Built b = build(run_);
        QVERIFY(b.images.contains(QStringLiteral("equity")));
        QVERIFY(b.html.contains(QStringLiteral("src='report:/equity'")));
        const QImage img = b.images.value(QStringLiteral("equity"));
        int blue = 0; // the strategy line's colour
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x) {
                const QColor c = img.pixelColor(x, y);
                blue += (c.blue() > 150 && c.red() < 80) ? 1 : 0;
            }
        QVERIFY2(blue > 200, qPrintable(QStringLiteral("strategy line pixels: %1").arg(blue)));
    }

    void warnings_and_synthetic_banner() {
        BtRun r = run_;
        r.synthetic = false;
        r.warnings = {BtWarning{QStringLiteral("FEW_TRADES"), QStringLiteral("warn"), QStringLiteral("Only 4 trades & a <guess>"), QString()},
                      BtWarning{QStringLiteral("NOTE"), QStringLiteral("info"), QStringLiteral("informational only"), QString()}};
        Built b = build(r);
        QVERIFY(b.html.contains(QStringLiteral("Only 4 trades &amp; a &lt;guess&gt;")));
        QVERIFY(!b.html.contains(QStringLiteral("informational only"))); // info is not a warning
        QVERIFY(!b.html.contains(QStringLiteral("SYNTHETIC PRICES")));
        r.synthetic = true;
        b = build(r);
        QVERIFY(b.html.contains(QStringLiteral("SYNTHETIC PRICES")));
    }

    void trades_are_capped_with_a_note() {
        BtRun r = run_;
        const BtTrade t = r.trades.first();
        r.trades.clear();
        for (int i = 0; i < kBtReportMaxTrades + 50; ++i) {
            BtTrade x = t;
            x.entry_date = QStringLiteral("2020-01-%1").arg(1 + i % 28, 2, 10, QLatin1Char('0'));
            r.trades.append(x);
        }
        const Built b = build(r);
        QVERIFY(b.html.contains(QStringLiteral("The first %1 of %2 trades").arg(kBtReportMaxTrades).arg(kBtReportMaxTrades + 50)));
        const QString reason = QStringLiteral(">%1</td>").arg(exit_reason_text(t.exit_reason).toHtmlEscaped());
        QCOMPARE(int(b.html.count(reason)), kBtReportMaxTrades);
    }

    void escapes_the_name() {
        BtRun r = run_;
        r.provenance.strategy_name = QStringLiteral("<b>Mine</b> & co");
        const Built b = build(r);
        QVERIFY(b.html.contains(QStringLiteral("&lt;b&gt;Mine&lt;/b&gt; &amp; co")));
        QVERIFY(!b.html.contains(QStringLiteral("<b>Mine</b>")));
    }

    void writes_html_and_pdf() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString html = dir.filePath(QStringLiteral("r.html"));
        QVERIFY(bt_write_report_html(run_, html));
        QFile h(html);
        QVERIFY(h.open(QIODevice::ReadOnly));
        const QByteArray page = h.readAll();
        QVERIFY(page.startsWith("<!doctype html>"));
        QVERIFY(page.contains("data:image/png;base64,"));
        const QString pdf = dir.filePath(QStringLiteral("r.pdf"));
        const int pages = bt_write_report_pdf(run_, pdf);
        QVERIFY2(pages >= 1, qPrintable(QString::number(pages)));
        QFile p(pdf);
        QVERIFY(p.open(QIODevice::ReadOnly));
        QVERIFY(p.read(5) == "%PDF-");
        QVERIFY(bt_write_report_pdf(run_, dir.filePath(QStringLiteral("no/such/dir/r.pdf"))) == 0);
        // an older report that cannot be overwritten is not success, though the file is not empty
        const QString locked = dir.filePath(QStringLiteral("locked.pdf"));
        {
            QFile f(locked);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("old report");
        }
        QFile::setPermissions(locked, QFileDevice::ReadOwner);
        if (!QFileInfo(locked).isWritable()) { // (root ignores the permission)
            QCOMPARE(bt_write_report_pdf(run_, locked), 0);
            QFile f(locked);
            QVERIFY(f.open(QIODevice::ReadOnly));
            QCOMPARE(f.readAll(), QByteArray("old report"));
        }
        // To look at the result: FINTERM_BT_REPORT_OUT=<folder> keeps a copy of both.
        if (const QString keep = qEnvironmentVariable("FINTERM_BT_REPORT_OUT"); !keep.isEmpty()) {
            bt_write_report_html(run_, keep + QStringLiteral("/report.html"));
            bt_write_report_pdf(run_, keep + QStringLiteral("/report.pdf"));
        }
    }

  private:
    BtRun run_;
};

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv); // QPrinter (the PDF) is a widgets-module class
    TestBtReport t;
    return QTest::qExec(&t, argc, argv);
}

#include "tst_bt_report.moc"
