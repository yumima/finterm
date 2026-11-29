// The processor the downloads are chosen for: the computer's own, never
// the emulated one a Rosetta 2 process is told about.
#include "core/util/HostCpu.h"

#include <QProcess>
#include <QSysInfo>
#include <QtTest>

class TestHostCpu : public QObject {
    Q_OBJECT
  private slots:
    void names_the_hardware() {
        const QString arch = finterm::util::host_cpu_architecture();
        QVERIFY(!arch.isEmpty());
        QVERIFY2(arch != QLatin1String("aarch64"), "arm64 is spelled one way");
#ifdef Q_OS_MACOS
        // What the kernel says, asked from outside this process.
        QProcess p;
        p.start(QStringLiteral("/usr/sbin/sysctl"), {QStringLiteral("-in"), QStringLiteral("hw.optional.arm64")});
        QVERIFY(p.waitForFinished(5000));
        const bool apple_silicon = p.readAllStandardOutput().trimmed() == "1";
        QCOMPARE(arch, apple_silicon ? QStringLiteral("arm64") : QStringLiteral("x86_64"));
        QCOMPARE(finterm::util::host_cpu_label(),
                 apple_silicon ? QStringLiteral("Apple Silicon") : QStringLiteral("Intel"));
#else
        const QString qt = QSysInfo::currentCpuArchitecture();
        QCOMPARE(arch, qt == QLatin1String("aarch64") ? QStringLiteral("arm64") : qt);
#endif
    }
};

QTEST_GUILESS_MAIN(TestHostCpu)
#include "test_host_cpu.moc"
