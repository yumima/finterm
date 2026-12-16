// test_speech_text.cpp — the brief as the voice reads it.
//
// The live failure: a "### DEFENSE" heading and its first bullet were joined
// into one run, so the voice read "...Fed holds rates defense France ordered..."
// with no break anywhere. Headings and unpunctuated bullets must come out as
// sentences of their own, and the line breaks must survive chunking so the
// engine can pause on them.

#include <QTest>

#include "services/tts/SpeechText.h"

using namespace finterm::services::speech;

class TestSpeechText : public QObject {
    Q_OBJECT
  private slots:
    void heading_and_bullets_become_sentences() {
        const QString md = QStringLiteral("- **Overall read:** Risk-off as oil spikes\n"
                                          "- **Top stories:**\n"
                                          "  - Fed holds rates\n\n"
                                          "### DEFENSE\n"
                                          "- France ordered 40 Rafale jets.\n"
                                          "- Rheinmetall raised guidance\n\n"
                                          "### AI\n"
                                          "- Chips rallied.");
        QCOMPARE(from_markdown(md), QStringLiteral("Overall read: Risk-off as oil spikes.\n"
                                                   "Top stories:\n"
                                                   "Fed holds rates.\n"
                                                   "\n"
                                                   "Defense.\n"
                                                   "France ordered 40 Rafale jets.\n"
                                                   "Rheinmetall raised guidance.\n"
                                                   "\n"
                                                   "AI.\n"
                                                   "Chips rallied."));
    }

    void end_sentence_rules() {
        QCOMPARE(end_sentence(QStringLiteral("Fed holds")), QStringLiteral("Fed holds."));
        QCOMPARE(end_sentence(QStringLiteral("Top stories:")), QStringLiteral("Top stories:"));
        QCOMPARE(end_sentence(QStringLiteral("He said \"no.\"")), QStringLiteral("He said \"no.\""));
        QCOMPARE(end_sentence(QStringLiteral("Up again?")), QStringLiteral("Up again?"));
        QCOMPARE(end_sentence(QStringLiteral("Prices rose —")), QStringLiteral("Prices rose."));
        QCOMPARE(end_sentence(QStringLiteral("  ")), QString());
        // a separator line has nothing to say: no lone stop
        QCOMPARE(end_sentence(QStringLiteral("—")), QString());
        QCOMPARE(end_sentence(QStringLiteral("\"")), QString());
    }

    void heading_case() {
        QCOMPARE(heading_words(QStringLiteral("GEOPOLITICS")), QStringLiteral("Geopolitics"));
        QCOMPARE(heading_words(QStringLiteral("AI & EV")), QStringLiteral("AI & EV"));
        QCOMPARE(heading_words(QStringLiteral("US TECH")), QStringLiteral("US Tech"));
        // said as words → title case; spelled out → left alone
        QCOMPARE(heading_words(QStringLiteral("OPEC NATO FOMC NVDA OIL")), QStringLiteral("Opec Nato FOMC NVDA Oil"));
        QCOMPARE(heading_words(QStringLiteral("EARNINGS")), QStringLiteral("Earnings"));
    }

    void dotted_initialisms_are_one_word() {
        QCOMPARE(join_initialisms("moves to close an A.I. chip loophole"), QStringLiteral("moves to close an AI chip loophole"));
        QCOMPARE(join_initialisms("U.S. chip stocks slide"), QStringLiteral("US chip stocks slide"));
        QCOMPARE(join_initialisms("J.P. Morgan and the U.S.-China deal"), QStringLiteral("JP Morgan and the US-China deal"));
        QCOMPARE(join_initialisms("opens at 9 a.m. in D.C. today"), QStringLiteral("opens at 9 AM in DC today"));
        QCOMPARE(join_initialisms("metals, e.g. copper, i.e. the red one"), QStringLiteral("metals, for example copper, that is the red one"));
        // Ending its line, the last dot was also the stop: the line still ends.
        QCOMPARE(join_initialisms("Tariffs hit the U.S.\nNext line"), QStringLiteral("Tariffs hit the US.\nNext line"));
        QCOMPARE(join_initialisms("Made in the U.S."), QStringLiteral("Made in the US."));
        // Ending its SENTENCE mid-paragraph: the stop stays where the next word
        // opens a sentence, and not where it continues a name.
        QCOMPARE(join_initialisms("Chips are made in the U.S. The company said so."),
                 QStringLiteral("Chips are made in the US. The company said so."));
        QCOMPARE(join_initialisms("U.S. Treasury yields rose"), QStringLiteral("US Treasury yields rose"));
        // Not initialisms: more than one letter between dots, numbers, a lone initial.
        QCOMPARE(join_initialisms("Apple Inc. said"), QStringLiteral("Apple Inc. said"));
        QCOMPARE(join_initialisms("a Ph.D. in physics"), QStringLiteral("a Ph.D. in physics"));
        QCOMPARE(join_initialisms("up 2.5% to 3.1"), QStringLiteral("up 2.5% to 3.1"));
        QCOMPARE(join_initialisms("J. Powell spoke"), QStringLiteral("J. Powell spoke"));
        QCOMPARE(join_initialisms("see www.a.b.com"), QStringLiteral("see www.a.b.com"));

        // The reported line is one piece for the voice — no stop inside "A.I.".
        const QStringList chunks = split_for_speech("Trump administration moves to close an A.I. chip loophole ahead of a China trip.", 4000, 4000, 4000, 4096);
        QCOMPARE(chunks, QStringList{QStringLiteral("Trump administration moves to close an AI chip loophole ahead of a China trip.")});
    }

    void breaks_survive_chunking() {
        const QString text = QStringLiteral("Overall read: markets slipped as oil spiked on supply fears.\n"
                                            "Fed holds rates.\n\nDefense.\nFrance ordered jets.");
        // Chunk 0 closes at its first paragraph end past 80 chars; the breaks
        // inside it stay, and the one it ends on is carried at its end.
        QCOMPARE(split_for_speech(text, 4000, 4000, 4000, 4096),
                 (QStringList{QStringLiteral("Overall read: markets slipped as oil spiked on supply fears.\n"
                                             "Fed holds rates.\n\nDefense.\n"),
                              QStringLiteral("France ordered jets.")}));
        // A chunk ending on a paragraph says '\n', on a section '\n\n'; the
        // last chunk owes no pause.
        QCOMPARE(split_for_speech(text, 70, 20, 32, 4096),
                 (QStringList{QStringLiteral("Overall read: markets slipped as oil spiked on supply fears.\n"),
                              QStringLiteral("Fed holds rates.\n\n"),
                              QStringLiteral("Defense.\nFrance ordered jets.")}));
    }

    void chunk_grows_from_the_one_before_it() {
        // The brief of 2026-12-16: chunk 1 closed at "Top stories:" short,
        // because the first bullet didn't fit, and the fixed ladder made chunk 2
        // a 526-char clip the short one couldn't cover — ~20 s of silence.
        // Each chunk is now at most kSecond/kFirst times the one ahead of it.
        const QString bullet = QStringLiteral(
            "Israel approved thousands of new homes in the West Bank and granted status to three outposts, "
            "deepening Middle East tensions that could weigh on risk appetite across energy-sensitive markets.");
        const QString text = QStringLiteral("Overall read: Mixed, as geopolitics weighs on sentiment while "
                                            "selective catalysts provide support.\nTop stories:\n") +
                             bullet + QLatin1Char('\n') + bullet + QLatin1Char('\n') + bullet;
        const QStringList chunks = split_for_speech(text, 60, 120, 700, 4096);
        QVERIFY(chunks.size() >= 4);
        QVERIFY(chunks[1].endsWith(QLatin1String("Top stories:\n")));
        for (int i = 1; i < chunks.size(); ++i)
            QVERIFY2(chunks[i].trimmed().size() <= std::max(60, 2 * int(chunks[i - 1].trimmed().size())),
                     qPrintable(QString("chunk %1: %2 after %3").arg(i).arg(chunks[i].size()).arg(chunks[i - 1].size())));
        // the text is all still there, in order
        QCOMPARE(chunks.join(QLatin1Char(' ')).simplified(), QString(text).replace(QLatin1Char('\n'), QLatin1Char(' ')).simplified());
    }

    void colon_is_no_seam_and_long_pieces_cut_at_a_clause() {
        // A chunk is synthesised on its own: a seam after "Overall read:"
        // read the label as a sentence ("Overall read." then a stop).
        QCOMPARE(split_for_speech("Overall read: Mixed, equities rose sharply on the day.", 30, 4000, 4000, 4096),
                 (QStringList{QStringLiteral("Overall read: Mixed,"),
                              QStringLiteral("equities rose sharply on the day.")}));
        // at an em dash the dash is the seam: neither chunk keeps it
        QCOMPARE(split_for_speech("Overall read is Mixed — equities found footing after a session.", 30, 4000, 4000,
                                  4096),
                 (QStringList{QStringLiteral("Overall read is Mixed"),
                              QStringLiteral("equities found footing after a session.")}));
        // a spaced en dash or hyphen may be a range: never a seam
        QCOMPARE(split_for_speech("Oil traded at 80 – 85 dollars after OPEC met.", 30, 4000, 4000, 4096).first(),
                 QStringLiteral("Oil traded at 80 – 85"));
        // no clause in the latter half of the room: the last space, as before
        QCOMPARE(split_for_speech("Stocks rose broadly across every sector today.", 30, 4000, 4000, 4096).first(),
                 QStringLiteral("Stocks rose broadly across"));
    }

    void piper_fallback_voice_is_english() {
        const QStringList installed = {"/v/de_DE-thorsten-medium.onnx", "/v/en_GB-alan-medium.onnx",
                                       "/v/en_US-amy-low.onnx", "/v/en_US-amy-medium.onnx", "/v/zh_CN-huayan-medium.onnx"};
        QCOMPARE(preferred_piper_voice(installed), QStringLiteral("/v/en_US-amy-medium.onnx"));
        // across folders: an English voice in a later one beats the first's German
        QCOMPARE(preferred_piper_voice({"/hearth/de_DE-thorsten-medium.onnx", "/old/en_US-amy-medium.onnx"}),
                 QStringLiteral("/old/en_US-amy-medium.onnx"));
        QCOMPARE(preferred_piper_voice({"/a/en_US-amy-medium.onnx", "/b/en_US-amy-medium.onnx"}),
                 QStringLiteral("/a/en_US-amy-medium.onnx"));
        QCOMPARE(preferred_piper_voice({"de_DE-thorsten-medium.onnx", "en_GB-alan-medium.onnx"}),
                 QStringLiteral("en_GB-alan-medium.onnx"));
        // no English voice: the first found (folders in order, names sorted)
        QCOMPARE(preferred_piper_voice({"de_DE-thorsten-medium.onnx", "fr_FR-siwis-medium.onnx"}),
                 QStringLiteral("de_DE-thorsten-medium.onnx"));
        QCOMPARE(preferred_piper_voice({}), QString());
    }

    void cap_is_hard_with_multichar_breaks() {
        const QString text = QStringLiteral("aaaaaaaaa.\n\nbbbbbbbbbbbb.\n\nc.\n\ndddddddddddddddddddd eeeeeeeeeeeeeeeeeeee.");
        for (int cap : {12, 16, 24, 30}) {
            const QStringList chunks = split_for_speech(text, cap, cap, cap, cap);
            QVERIFY(!chunks.isEmpty());
            for (const QString& c : chunks)
                QVERIFY2(c.size() <= cap, qPrintable(QStringLiteral("cap %1: %2 chars").arg(cap).arg(c.size())));
        }
    }

    void prewarm_prefix_keeps_chunk0() {
        // The prewarm speaks the brief's top half before the breakdown exists;
        // the click must ask for the identical chunk 0 or the warm clip is lost.
        const QString top = QStringLiteral("- **Overall read:** Risk-off as oil spikes on supply fears across the Gulf.\n"
                                           "- **Top stories:** Nvidia beat estimates.");
        const QString full = top + QStringLiteral("\n\n### DEFENSE\n- France ordered jets.");
        QCOMPARE(split_for_speech(from_markdown(top), 130, 350, 700, 4096).first(),
                 split_for_speech(from_markdown(full), 130, 350, 700, 4096).first());
    }

    void table_row_is_one_line() {
        QCOMPARE(from_markdown(QStringLiteral("| Ticker | Move |\n|---|---|\n| NVDA | up 3% |\n")),
                 QStringLiteral("Ticker, Move.\nNVDA, up 3%."));
    }

    void article_paragraphs() {
        QCOMPARE(from_paragraphs(QStringLiteral("Fed holds rates"), QString(),
                                 QStringLiteral("Powell spoke.\n\n—\nMarkets rose")),
                 QStringLiteral("Fed holds rates.\nPowell spoke.\nMarkets rose."));
    }
};

QTEST_MAIN(TestSpeechText)
#include "test_speech_text.moc"
