#include "screens/dashboard/widgets/VideoPlayerWidget.h"

#include "auth/InactivityGuard.h"
#include "core/config/AppIdentity.h"
#include "core/diagnostics/SlowOpTimer.h"
#include "core/logging/Logger.h"
#include "services/tts/TtsService.h"
#include "services/video/LiveHlsProxy.h"
#include "services/video/VideoBackend.h"
#include "services/video/YtDlp.h"
#include "storage/repositories/SettingsRepository.h"
#include "ui/theme/Theme.h"
#include "ui/web/MediaWebProfile.h"

#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QRadioButton>
#include <QRect>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSettings>
#include <QShortcut>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>

namespace finterm::screens::widgets {

// ── VideoRenderWidget ─────────────────────────────────────────────────────────
// Plain QWidget + QPainter. Decoded frames arrive from QVideoSink and are
// stored as QImage; paintEvent() draws the cached image letter-boxed in the
// widget. Transient toImage() failures simply skip the present() call and
// the previous image stays on screen — no black flash, no flicker.

#ifdef HAS_QT_MULTIMEDIA

VideoRenderWidget::VideoRenderWidget(QWidget* parent) : QWidget(parent) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setAttribute(Qt::WA_OpaquePaintEvent); // we paint the entire surface ourselves
    setAutoFillBackground(false);
    QPalette pal = palette();
    pal.setColor(QPalette::Window, Qt::black);
    setPalette(pal);
    // Pointer cursor on hover signals "this surface is interactive"
    // — same affordance as YouTube's player.  The owner connects
    // the `clicked` signal to the play/pause toggle.
    setCursor(Qt::PointingHandCursor);
}

void VideoRenderWidget::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        // A click that brings the terminal to the front is a click at the
        // window manager, not at the video. Both X11 and Wayland deliver that
        // activating press through to the widget under the cursor, so with a
        // browser or an editor overlapping the tile, clicking finterm to use
        // it paused whatever was playing — indistinguishable from the stream
        // stopping on its own, and it leaves the button reading PLAY.
        //
        // Two tests, because neither alone is reliable: the window may not
        // read as active yet, or the compositor may have delivered the
        // focus-in first and made it read active already.
        const bool inactive = !window() || !window()->isActiveWindow();
        const bool just_activated =
            window_activated_at_.isValid() && window_activated_at_.elapsed() < kActivationGraceMs;
        if (inactive || just_activated) {
            event->accept();
            return;
        }
        emit clicked();
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void VideoRenderWidget::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    // window() is only meaningful once the widget is in a shown hierarchy.
    if (QWidget* top = window())
        top->installEventFilter(this);
}

bool VideoRenderWidget::eventFilter(QObject* obj, QEvent* event) {
    if (event->type() == QEvent::WindowActivate)
        window_activated_at_.restart();
    return QWidget::eventFilter(obj, event);
}

void VideoRenderWidget::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        emit doubleClicked();
        event->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}

void VideoRenderWidget::clear_frame() {
    last_image_ = QImage();
    scaled_image_ = QImage();
    last_frame_ = QVideoFrame();
    paint_pending_ = false;
    update();
}

void VideoRenderWidget::present(const QVideoFrame& frame) {
    if (!frame.isValid())
        return;

    // Backpressure guard: if the previous frame's paintEvent hasn't run yet,
    // the main thread is behind. Drop this frame instead of queueing another
    // paint behind whatever is keeping the event loop busy (typing, clicks,
    // other widget updates). Live tiles trade frame completeness for input
    // responsiveness — a dropped frame is invisible; queued frames stack
    // up as visible UI lag.
    if (paint_pending_)
        return;

    // Surface a warning if a single frame's worth of conversion + rescale
    // ever crosses 25 ms — that's already chewing through a 40 ms 25 fps
    // budget and would explain stutter on the calling thread.
    FT_TIME_SLOT("VideoRenderWidget.present", 25);

    last_frame_ = frame;

    // GPU fast path: NV12 frames go through the offscreen GL scaler, which
    // does YUV→RGB conversion + scaling in a single shader pass and returns
    // a widget-sized RGB QImage. ~10-15 ms/frame at 1080p vs ~25-40 ms CPU.
    QImage gpu_out = scaler_.process(frame, size(), devicePixelRatioF());
    if (!gpu_out.isNull()) {
        scaled_image_ = std::move(gpu_out);
        const qreal dpr = scaled_image_.devicePixelRatio();
        const QSize logical(int(scaled_image_.width() / dpr), int(scaled_image_.height() / dpr));
        scaled_origin_ = QPoint((width() - logical.width()) / 2, (height() - logical.height()) / 2);
        paint_pending_ = true;
        update();
        return;
    }

    // CPU fallback: non-NV12 frames (most software-decoded paths) or any GL
    // failure. Identical to the prior all-CPU implementation — keep showing
    // the previous frame on transient toImage() failure (no flash).
    QImage img = frame.toImage();
    if (img.isNull())
        return;
    last_image_ = std::move(img);
    rescale_for_widget();
    paint_pending_ = true;
    update(); // schedule a repaint only when we have a new valid frame
}

void VideoRenderWidget::rescale_for_widget() {
    if (last_image_.isNull() || size().isEmpty()) {
        scaled_image_ = QImage();
        scaled_origin_ = QPoint();
        return;
    }
    // DPR-aware: scale to the *device* pixel size of the letterbox region,
    // then tag the image with the matching devicePixelRatio. drawImage(QPoint,
    // QImage) will lay it down 1:1 in device pixels at the logical origin —
    // crisp on hi-DPI, no additional scaling at paint time. We do this work
    // once per frame instead of once per paint.
    const qreal dpr = devicePixelRatioF();
    const QSize target_logical = last_image_.size().scaled(size(), Qt::KeepAspectRatio);
    const QSize target_device(qMax(1, static_cast<int>(target_logical.width() * dpr)),
                              qMax(1, static_cast<int>(target_logical.height() * dpr)));
    scaled_image_ = last_image_.scaled(target_device, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    scaled_image_.setDevicePixelRatio(dpr);
    scaled_origin_ = QPoint((width() - target_logical.width()) / 2, (height() - target_logical.height()) / 2);
}

void VideoRenderWidget::resizeEvent(QResizeEvent* event) {
    // Re-process the last frame at the new size. With live playback the next
    // frame arrives within ~33 ms and would correct the scale anyway, but
    // paused playback would leave the image at the old size otherwise.
    if (last_frame_.isValid()) {
        QImage gpu_out = scaler_.process(last_frame_, size(), devicePixelRatioF());
        if (!gpu_out.isNull()) {
            scaled_image_ = std::move(gpu_out);
            const qreal dpr = scaled_image_.devicePixelRatio();
            const QSize logical(int(scaled_image_.width() / dpr), int(scaled_image_.height() / dpr));
            scaled_origin_ = QPoint((width() - logical.width()) / 2, (height() - logical.height()) / 2);
            QWidget::resizeEvent(event);
            return;
        }
    }
    rescale_for_widget();
    QWidget::resizeEvent(event);
}

void VideoRenderWidget::paintEvent(QPaintEvent* /*event*/) {
    paint_pending_ = false;
    QPainter p(this);
    p.fillRect(rect(), Qt::black);
    if (scaled_image_.isNull())
        return;
    // Direct blit — no scaling in the paint path, just memcpy-ish. This is
    // why the present() call did the SmoothTransformation work upstream.
    p.drawImage(scaled_origin_, scaled_image_);
}

void VideoRenderWidget::changeEvent(QEvent* event) {
    if (event->type() == QEvent::ParentChange) {
        // The native window backing this widget was just destroyed
        // (setParent(nullptr) for fullscreen, or insertWidget()
        // back into the layout). Any paint event we previously
        // scheduled via update() from present() was tied to that
        // dead window and will never fire on the new one. Without
        // resetting the flag, present()'s backpressure guard would
        // drop every subsequent frame indefinitely — the user sees
        // "video stuck on the last paused frame after fullscreen
        // and back" even though the decoder is happily producing
        // frames and videoFrameChanged is firing.
        paint_pending_ = false;
        // Force a fresh paint at the new size — scaled_image_ is
        // still the pre-reparent letterbox, which would otherwise
        // sit unchanged until the next live frame arrives. Matters
        // most for paused playback where there IS no next live
        // frame.
        update();
    }
    QWidget::changeEvent(event);
}
#endif

// ── Channel storage ─────────────────────────────────────────────────────────
//
// Channels live in SettingsRepository as a JSON array of {name, url} objects
// under key "video.channels" (category "video"). On first launch the key is
// absent: we write the small default seed below so the widget is useful out of
// the box, then immediately treat the persisted copy as authoritative. Once
// the user edits the list, the seed never reasserts itself — including when
// the user has deliberately deleted every channel (an empty array is still a
// valid user choice).

namespace {
constexpr const char* kSettingsKey = "video.channels";
constexpr const char* kEngineKey = "video.engine";        // "gl" | "web"
constexpr const char* kMaxHeightKey = "video.max_height"; // "480" | "720" | "1080"
constexpr const char* kSettingsCategory = "video";

// Color palette assigned round-robin to channels. Users pick name/URL only;
// we own the accent so the list stays visually coherent regardless of order.
const QStringList kAccentPalette = {
    "#2563eb", // blue
    "#16a34a", // green
    "#9D4EDD", // purple
    "#f59e0b", // amber
    "#0891b2", // cyan
    "#dc2626", // red
};
} // namespace

QVector<VideoPlayerWidget::ChannelDef> VideoPlayerWidget::default_channels() {
    return {
        {"Bloomberg Live", "https://www.youtube.com/live/QB5BNdBFujE", {}},
        {"Yahoo Finance", "https://www.youtube.com/@YahooFinance/live", {}},
        {"CNBC Live", "https://www.youtube.com/@CNBC/live", {}},
        {"Schwab News", "https://www.youtube.com/@SchwabNetwork/live", {}},
        {"Euronews", "https://www.youtube.com/@euronews/live", {}},
    };
}

void VideoPlayerWidget::assign_colors(QVector<ChannelDef>& channels) {
    for (int i = 0; i < channels.size(); ++i)
        channels[i].color = kAccentPalette[i % kAccentPalette.size()];
}

void VideoPlayerWidget::load_channels() {
    auto& repo = finterm::SettingsRepository::instance();
    auto r = repo.get(kSettingsKey);
    QString raw = r.is_ok() ? r.value() : QString();

    if (raw.isEmpty()) {
        // First launch — seed defaults and persist so subsequent boots take
        // the user-owned path even if they never open the editor.
        channels_ = default_channels();
        save_channels(channels_);
        assign_colors(channels_);
        return;
    }

    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(raw.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isArray()) {
        LOG_ERROR("VideoPlayer", "video.channels JSON unparseable, falling back to defaults: " + err.errorString());
        channels_ = default_channels();
        assign_colors(channels_);
        return;
    }

    channels_.clear();
    for (const auto& v : doc.array()) {
        const QJsonObject o = v.toObject();
        const QString name = o.value("name").toString().trimmed();
        const QString url = o.value("url").toString().trimmed();
        if (name.isEmpty() || url.isEmpty())
            continue; // skip malformed entries silently — the editor enforces this on save
        channels_.append({name, url, {}});
    }
    assign_colors(channels_);
}

void VideoPlayerWidget::save_channels(const QVector<ChannelDef>& channels) {
    QJsonArray arr;
    for (const auto& ch : channels) {
        QJsonObject o;
        o.insert("name", ch.name);
        o.insert("url", ch.url);
        arr.append(o);
    }
    const QString json = QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
    auto r = finterm::SettingsRepository::instance().set(kSettingsKey, json, kSettingsCategory);
    if (r.is_err())
        LOG_ERROR("VideoPlayer", "failed to persist video.channels: " + QString::fromStdString(r.error()));
}

void VideoPlayerWidget::load_engine() {
    auto r = finterm::SettingsRepository::instance().get(kEngineKey);
    const QString raw = r.is_ok() ? r.value().trimmed().toLower() : QString();
    // Default to GL when unset — the WebEngine path fails for several major
    // news channels that block /embed/VIDEO_ID. GL works for any public stream.
    use_web_engine_ = (raw == QStringLiteral("web"));
}

void VideoPlayerWidget::save_engine(bool web) {
    auto r = finterm::SettingsRepository::instance().set(kEngineKey, web ? "web" : "gl", kSettingsCategory);
    if (r.is_err())
        LOG_ERROR("VideoPlayer", "failed to persist video.engine: " + QString::fromStdString(r.error()));
}

void VideoPlayerWidget::load_max_height() {
    auto r = finterm::SettingsRepository::instance().get(kMaxHeightKey);
    bool ok = false;
    const int raw = r.is_ok() ? r.value().toInt(&ok) : 0;
    // Clamp to the allowed set. Anything else (including the unset case
    // where toInt returns 0) falls through to the 1080 default.
    if (ok && (raw == 480 || raw == 720 || raw == 1080))
        max_height_ = raw;
    else
        max_height_ = 1080;
}

void VideoPlayerWidget::save_max_height(int height) {
    auto r = finterm::SettingsRepository::instance().set(kMaxHeightKey, QString::number(height), kSettingsCategory);
    if (r.is_err())
        LOG_ERROR("VideoPlayer", "failed to persist video.max_height: " + QString::fromStdString(r.error()));
}

static bool is_youtube_url(const QString& url) {
    return url.contains("youtube.com/watch") || url.contains("youtu.be/") || url.contains("youtube.com/live") ||
           url.contains("youtube.com/@");
}

// YouTube *live* (vs. VOD). Live HLS streams use sliding-window playlists
// that Qt 6.8.3's in-process libavformat HLS demuxer can't keep drained
// smoothly — it stalls intermittently and the whole audio+video pipeline
// freezes (Bloomberg/CNBC/Yahoo all reproduce). VOD HLS plays fine through
// the same demuxer because the playlist is static. We route live through
// the local trimming proxy; this predicate decides which path to take.
//   - /live/{11-char-id}                — direct live video URL
//   - /@channel/live, /c/.../live, etc. — channel's current broadcast
static bool is_youtube_live_url(const QString& url) {
    if (url.contains(QStringLiteral("/live/")))
        return true;
    static const QRegularExpression re(QStringLiteral(R"(youtube\.com/(?:@[^/]+|c/[^/]+|user/[^/]+)/live(?:[/?]|$))"));
    return re.match(url).hasMatch();
}

// Extract YouTube video ID from any standard YouTube URL format.
[[maybe_unused]] static QString extract_youtube_id(const QString& url) { // WebEngine paths only
    QUrl u(url);
    if (u.host().contains("youtu.be"))
        return u.path().mid(1).section('?', 0, 0);
    QString v = QUrlQuery(u).queryItemValue("v");
    if (!v.isEmpty())
        return v;
    QRegularExpression re(R"(/(?:embed|live|shorts)/([A-Za-z0-9_-]{11}))");
    auto m = re.match(u.path());
    return m.hasMatch() ? m.captured(1) : QString();
}

// Parse a Spotify public URL into a (type, id) pair if it looks like one of the
// embeddable resource forms (show / episode / playlist / track / album). The id
// is a 22-character base62 string assigned by Spotify; the regex is intentionally
// loose on length so a future format bump doesn't silently drop matches — the
// embed iframe itself is the source of truth for whether the id resolves.
//
// Returns {} if the URL is not a Spotify resource we can embed (including the
// already-/embed/ form, which we leave alone so we don't re-wrap it). The host
// check accepts both "open.spotify.com" and the rare "play.spotify.com" alias.
[[maybe_unused]] static std::pair<QString, QString> spotify_resource(const QString& url) { // WebEngine only
    const QUrl u(url);
    const QString host = u.host().toLower();
    if (host != QStringLiteral("open.spotify.com") && host != QStringLiteral("play.spotify.com"))
        return {};
    // Match /<type>/<id>, where <type> is one of the embeddable kinds.
    // The path may have a trailing slash or further segments (Spotify
    // appends a locale prefix like /intl-en/ for some routes — strip it).
    QString path = u.path();
    static const QRegularExpression locale_re(QStringLiteral(R"(^/intl-[a-z]{2,3}/)"));
    path.replace(locale_re, QStringLiteral("/"));
    static const QRegularExpression re(QStringLiteral(R"(^/(show|episode|playlist|track|album)/([A-Za-z0-9]+))"));
    auto m = re.match(path);
    if (!m.hasMatch())
        return {};
    return {m.captured(1), m.captured(2)};
}

// ─────────────────────────────────────────────────────────────────────────────

VideoPlayerWidget::VideoPlayerWidget(QWidget* parent) : BaseWidget("LIVE TV / STREAMS", parent, ui::colors::AMBER()) {

    load_channels(); // populates channels_ from SettingsRepository (or seeds defaults)
    load_engine();   // GL by default; WEB persists across sessions if user picks it
    load_max_height();

    stack_ = new QStackedWidget;
    stack_->setStyleSheet("background: transparent;");
    content_layout()->addWidget(stack_, 1);

    build_channel_list(); // page 0
    build_player_view();  // page 1

    set_configurable(true); // enable the gear icon in the title bar

    // Controls bar lives outside the QStackedWidget so it remains visible
    // regardless of whether page 1 (GL) or page 2 (WebEngine) is shown.
    // Hidden while on the channel list (page 0); shown when any player is active.
    {
        controls_ = new QWidget(this);
        controls_->setFixedHeight(28);
        auto* cl = new QHBoxLayout(controls_);
        cl->setContentsMargins(8, 0, 8, 0);
        cl->setSpacing(8);

        // The now-playing name, as plain text. The channel picker is the
        // widget's TITLE at the top-left ("LIVE TV — CNBC LIVE ▾"): one place
        // to switch, where the name already is (eventFilter opens the menu).
        now_playing_ = new QLabel("—");
        now_playing_->setFixedHeight(20);
        channel_menu_ = new QMenu(this);
        connect(channel_menu_, &QMenu::aboutToShow, this, &VideoPlayerWidget::rebuild_channel_menu);
        if (QLabel* t = title_label()) {
            t->installEventFilter(this);
            t->setToolTip(QStringLiteral("Click to switch channel"));
        }
        cl->addWidget(now_playing_);
        // Shown while read-aloud holds the stream muted, so the silence reads
        // as deliberate rather than as a dead stream.
        // Short + Fixed: the bar is crowded on a narrow tile and a squeezed
        // label clips mid-word ("MUTED –"); the tooltip carries the why.
        tts_muted_label_ = new QLabel(QString::fromUcs4(U"\U0001F507") + QStringLiteral(" MUTED"));
        tts_muted_label_->setFixedHeight(20);
        tts_muted_label_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        tts_muted_label_->setToolTip(QStringLiteral("Muted while read-aloud plays"));
        tts_muted_label_->hide();
        cl->addWidget(tts_muted_label_);
        cl->addStretch(1);

#ifdef HAS_QT_MULTIMEDIA
        // Audio output-device selector. Item 0 ("System default") follows the
        // system default sink; picking a specific device pins playback to it.
        // Restore the persisted choice first so populate_audio_devices() can
        // select it (per-user QSettings; empty pinned id → follow default).
        {
            QSettings s(finterm::AppIdentity::kOrg, finterm::AppIdentity::kApp);
            follow_system_default_ = s.value(QStringLiteral("video/audio_follow_default"), true).toBool();
            pinned_audio_id_ = s.value(QStringLiteral("video/audio_pinned_id")).toByteArray();
            if (pinned_audio_id_.isEmpty())
                follow_system_default_ = true;
        }
        audio_device_combo_ = new QComboBox;
        audio_device_combo_->setFixedHeight(20);
        audio_device_combo_->setMaximumWidth(220);
        audio_device_combo_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        audio_device_combo_->setToolTip("Audio output device (defaults to the system default sink)");
        connect(audio_device_combo_, &QComboBox::currentIndexChanged, this, [this](int idx) {
            if (idx < 0)
                return;
            // Empty itemData == "System default" → follow the default
            // sink; otherwise pin to the selected device's id.
            const QByteArray id = audio_device_combo_->currentData().toByteArray();
            LOG_INFO("VideoPlayer", QStringLiteral("Audio device picked: %1 [%2] (was [%3])")
                                        .arg(audio_device_combo_->currentText(), QString::fromUtf8(id),
                                             QString::fromUtf8(pinned_audio_id_)));
            follow_system_default_ = id.isEmpty();
            pinned_audio_id_ = id;
            QSettings s(finterm::AppIdentity::kOrg, finterm::AppIdentity::kApp);
            s.setValue(QStringLiteral("video/audio_follow_default"), follow_system_default_);
            s.setValue(QStringLiteral("video/audio_pinned_id"), pinned_audio_id_);
            refresh_audio_output();
        });
        // Filter the combo directly (NOT via the app-wide filter, which is only
        // installed during fullscreen) so a click rebuilds the device list right
        // before the popup opens — see eventFilter().
        audio_device_combo_->installEventFilter(this);
        populate_audio_devices();
        cl->addWidget(audio_device_combo_);
#endif

        // Pause/resume — GL pipeline only. WEB engine's iframe is
        // cross-origin so JS pause is unreliable; we hide the button in WEB
        // mode. Visibility is set immediately below this controls_ block
        // (initial) and re-applied in the config dialog's accept handler
        // when the user switches engines.
        play_pause_btn_ = new QPushButton(QString(QChar(0x23F8)) + " PAUSE");
        play_pause_btn_->setCursor(Qt::PointingHandCursor);
        play_pause_btn_->setFixedHeight(20);
        play_pause_btn_->setToolTip("Pause / resume the current stream");
        connect(play_pause_btn_, &QPushButton::clicked, this, [this]() {
#ifdef HAS_QT_MULTIMEDIA
            if (!player_)
                return;
            // User explicitly pressed the button — handle each state.
            // resume_playback() applies the Qt6 FFmpeg audio-detach
            // workaround on the Paused→Playing edge; Stopped is handled
            // below, where "press PLAY and nothing happens" was living.
            // A deliberate press is a fresh start for the reconnect budget:
            // "press PLAY to try again" has to mean something after the
            // automatic attempts are spent. Do it before dispatching so the
            // recovery below runs on a full budget — but remember whether we
            // had given up, because a stream we abandoned is never "ready to
            // play" no matter what its media status still claims.
            const bool gave_up = reconnect_attempts_ >= kMaxReconnects;
            reconnect_attempts_ = 0;
            if (stall_timer_)
                stall_timer_->stop();
            switch (player_->playbackState()) {
                case QMediaPlayer::PlayingState:
                    player_->pause();
                    set_playback_intent(false);
                    break;
                case QMediaPlayer::PausedState:
                    set_playback_intent(true);
                    resume_playback();
                    break;
                case QMediaPlayer::StoppedState: {
                    // play() moves nothing unless the media is actually
                    // loaded. Only these three statuses mean "ready, just not
                    // running"; every other stop is a stream that never
                    // opened or has run dry, where play() is a silent no-op
                    // forever — which is exactly how this reads to the user:
                    // the button says PLAY, they press it, nothing happens.
                    const QMediaPlayer::MediaStatus st = player_->mediaStatus();
                    const bool ready = !gave_up && player_->error() == QMediaPlayer::NoError &&
                                       (st == QMediaPlayer::LoadedMedia || st == QMediaPlayer::BufferedMedia ||
                                        st == QMediaPlayer::BufferingMedia);
                    if (play_in_progress_) {
                        // A resolve is already running — its callback will
                        // start playback. Starting another would put two
                        // relays and two setSource() calls in flight against
                        // one player, which is the double-open this file goes
                        // out of its way to avoid everywhere else.
                        status_label_->setText(QStringLiteral("Still opening the stream…"));
                        status_label_->show();
                    } else if (ready) {
                        set_playback_intent(true);
                        player_->play();
                    } else {
                        // Re-resolve rather than re-open. Re-opening the same
                        // source is what the automatic path has already tried
                        // by the time a user reaches for the button, and it
                        // cannot revive a retired live session.
                        re_resolve_source(QStringLiteral("PLAY pressed on a stopped stream"),
                                          /*user_initiated=*/true);
                    }
                    break;
                }
            }
            // User pressed the button → not an auto-pause, so clear the
            // latch even if a subsequent unlock fires.
            auto_paused_on_lock_ = false;
#endif
        });
        cl->addWidget(play_pause_btn_);

        // Fullscreen toggle. Works for both GL (reparents
        // video_widget_) and WEB (reparents web_view_). Exit via
        // clicking the button again, pressing Esc, or — in WEB mode —
        // using YouTube's own fullscreen control.
        fullscreen_btn_ = new QPushButton(QString(QChar(0x26F6)) + " FULLSCREEN");
        fullscreen_btn_->setCursor(Qt::PointingHandCursor);
        fullscreen_btn_->setFixedHeight(20);
        fullscreen_btn_->setToolTip("Toggle fullscreen (Esc to exit)");
        connect(fullscreen_btn_, &QPushButton::clicked, this, &VideoPlayerWidget::toggle_fullscreen);
        cl->addWidget(fullscreen_btn_);

        stop_btn_ = new QPushButton(QString(QChar(0x25A0)) + " BACK");
        stop_btn_->setCursor(Qt::PointingHandCursor);
        stop_btn_->setFixedHeight(20);
        connect(stop_btn_, &QPushButton::clicked, this, &VideoPlayerWidget::stop_playback);
        cl->addWidget(stop_btn_);

        content_layout()->addWidget(controls_);
        controls_->hide();
#ifdef HAS_QT_WEBENGINE
        // Pause/play has no effect on the WEB engine (cross-origin iframe);
        // hide it in that mode so the control bar reflects what actually
        // works. Re-toggled by the config dialog's accept handler when the
        // user switches engines.
        // Pause/play and the GL device picker apply only to the native player;
        // the WEB engine owns its own transport + audio. Keep both in lockstep.
        sync_web_mode_controls();
#endif
    }

    connect(this, &BaseWidget::refresh_requested, this, &VideoPlayerWidget::refresh_data);

    // Auto-pause GL playback when the terminal locks; auto-resume on unlock
    // — only if we'd been the ones to pause it, so a user-initiated pause
    // before lock is not undone. WEB engine is unaffected (cross-origin JS
    // can't reliably pause an embedded YouTube iframe).
    connect(&auth::InactivityGuard::instance(), &auth::InactivityGuard::terminal_locked_changed, this,
            [this](bool locked) {
#ifdef HAS_QT_WEBENGINE
                // Spotify-embed branch. The embed iframe is cross-origin, so
                // we can't poke at its DOM directly; the contract is
                // postMessage to https://open.spotify.com. The embed
                // controller accepts {command: 'pause'} and {command: 'resume'}
                // as distinct verbs, so we can mirror the GL pipeline's
                // "pause iff playing" contract: only set the latch when we
                // pause, only resume what we paused. Best-effort: if the
                // embed isn't yet hooked up (still loading), the message is
                // dropped silently — the worst case is the embed keeps
                // playing while the lock screen is up, no harder failure.
                if (web_is_spotify_ && web_view_) {
                    auto post = [this](const char* cmd) {
                        // QStringLiteral wants a literal; build the snippet
                        // with a single arg() so the verb is the only thing
                        // that varies between the two call sites.
                        const QString js = QStringLiteral("(function(){var f=document.querySelector('iframe');"
                                                          "if(!f||!f.contentWindow)return;"
                                                          "f.contentWindow.postMessage({command:'%1'},"
                                                          "'https://open.spotify.com');})();")
                                               .arg(QLatin1String(cmd));
                        web_view_->page()->runJavaScript(js);
                    };
                    if (locked) {
                        post("pause");
                        spotify_auto_paused_on_lock_ = true;
                    } else if (spotify_auto_paused_on_lock_) {
                        spotify_auto_paused_on_lock_ = false;
                        post("resume");
                    }
                }
#endif
#ifdef HAS_QT_MULTIMEDIA
                if (!player_)
                    return;
                if (locked) {
                    if (player_->playbackState() == QMediaPlayer::PlayingState) {
                        player_->pause();
                        auto_paused_on_lock_ = true;
                        // Nothing should be arriving while locked; stand the
                        // watchdog down so it doesn't call the lock a stall.
                        set_playback_intent(false);
                    }
                } else if (auto_paused_on_lock_) {
                    auto_paused_on_lock_ = false;
                    set_playback_intent(true);
                    if (player_->playbackState() == QMediaPlayer::PausedState) {
                        resume_playback();
                    } else if (is_live_source() || current_is_live_) {
                        // It did not survive the lock. resume_playback() only
                        // handles the Paused→Playing edge, so before this the
                        // unlock did nothing at all and the button sat on PLAY
                        // with no way back — the reported regression. A live
                        // stream that is no longer even paused has lost its
                        // session; re-resolve it. A VOD is left alone: it has
                        // a position worth keeping, and re-resolving would
                        // restart a half-watched video from the beginning.
                        re_resolve_source(QStringLiteral("stream did not survive the lock"));
                    } else {
                        set_playback_intent(false);
                    }
                }
#else
                Q_UNUSED(locked);
#endif
            });

    apply_styles();
    stack_->setCurrentIndex(0);

    // Mute the stream while read-aloud reads (news brief / article, chat).
    // The user's own volume is untouched — only the mute flag flips. Needs
    // controls_ (the muted cue), so it runs after the controls bar is built.
    auto& tts = finterm::services::TtsService::instance();
    connect(&tts, &finterm::services::TtsService::reading_changed, this, [this](bool reading) {
        LOG_INFO("VideoPlayer", reading ? "read-aloud started — stream muted" : "read-aloud ended — stream unmuted");
        apply_read_aloud_mute(reading);
    });
    apply_read_aloud_mute(tts.is_reading());
}

// ── Page 0: Channel list ─────────────────────────────────────────────────────

void VideoPlayerWidget::apply_read_aloud_mute(bool reading) {
#ifdef HAS_QT_MULTIMEDIA
    if (audio_output_)
        audio_output_->setMuted(reading);
#endif
#ifdef HAS_QT_WEBENGINE
    if (web_view_)
        web_view_->page()->setAudioMuted(reading);
#endif
    if (tts_muted_label_)
        tts_muted_label_->setVisible(reading);
}

void VideoPlayerWidget::build_channel_list() {
    list_page_ = new QWidget(this);
    scroll_ = new QScrollArea;
    scroll_->setWidgetResizable(true);

    auto* container = new QWidget(this);
    auto* vl = new QVBoxLayout(container);
    vl->setContentsMargins(6, 6, 6, 6);
    vl->setSpacing(3);

    // Sub-layout for just the preset rows so the config dialog can rebuild
    // them without disturbing the custom-URL section / engine toggle below.
    channel_rows_layout_ = new QVBoxLayout();
    channel_rows_layout_->setContentsMargins(0, 0, 0, 0);
    channel_rows_layout_->setSpacing(3);
    vl->addLayout(channel_rows_layout_);

    populate_channel_rows();

    // Separator
    channel_sep_ = new QLabel;
    channel_sep_->setFixedHeight(1);
    vl->addSpacing(4);
    vl->addWidget(channel_sep_);
    vl->addSpacing(4);

    // Custom URL
    custom_header_ = new QLabel("CUSTOM STREAM");
    vl->addWidget(custom_header_);

    auto* input_row = new QWidget(this);
    input_row->setStyleSheet("background: transparent;");
    auto* irl = new QHBoxLayout(input_row);
    irl->setContentsMargins(0, 2, 0, 0);
    irl->setSpacing(4);

    url_input_ = new QLineEdit;
    url_input_->setPlaceholderText("YouTube / Spotify / HLS (.m3u8) / MP4 URL...");
    connect(url_input_, &QLineEdit::returnPressed, this, &VideoPlayerWidget::play_custom_url);
    irl->addWidget(url_input_, 1);

    play_btn_ = new QPushButton("PLAY");
    play_btn_->setFixedWidth(50);
    play_btn_->setCursor(Qt::PointingHandCursor);
    connect(play_btn_, &QPushButton::clicked, this, &VideoPlayerWidget::play_custom_url);
    irl->addWidget(play_btn_);

    vl->addWidget(input_row);

    helper_label_ = new QLabel("YouTube via yt-dlp; Spotify shows / episodes / playlists via embed iframe.");
    vl->addWidget(helper_label_);

    vl->addStretch();

    scroll_->setWidget(container);

    auto* page_layout = new QVBoxLayout(list_page_);
    page_layout->setContentsMargins(0, 0, 0, 0);
    page_layout->addWidget(scroll_);

    stack_->addWidget(list_page_);
}

// Build (or rebuild) one QPushButton row per entry in channels_. Called once
// during construction and again whenever the config dialog accepts a change.
// Clears channel_rows_layout_ first; widget pointers held in
// channel_rows_/channel_name_labels_/channel_desc_labels_ are owned by the
// layout, so deleteLater() runs through the layout teardown.
void VideoPlayerWidget::populate_channel_rows() {
    // Tear down previous row widgets. The buttons own their children (dot/play
    // glyph/name/desc) so deleting the button drops the whole row.
    while (QLayoutItem* it = channel_rows_layout_->takeAt(0)) {
        if (auto* w = it->widget())
            w->deleteLater();
        delete it;
    }
    channel_rows_.clear();
    channel_name_labels_.clear();
    channel_desc_labels_.clear();

    for (int i = 0; i < channels_.size(); ++i) {
        const auto& ch = channels_[i];

        auto* row = new QPushButton;
        row->setCursor(Qt::PointingHandCursor);
        row->setFixedHeight(32);
        channel_rows_.append(row);

        auto* rl = new QHBoxLayout(row);
        rl->setContentsMargins(8, 0, 8, 0);
        rl->setSpacing(8);

        auto* dot = new QLabel;
        dot->setFixedSize(6, 6);
        dot->setStyleSheet(QString("background: %1; border-radius: 3px;").arg(ch.color));
        rl->addWidget(dot);

        auto* play = new QLabel(QChar(0x25B6));
        play->setStyleSheet(QString("color: %1; font-size: 10px; background: transparent;").arg(ch.color));
        rl->addWidget(play);

        auto* name = new QLabel(ch.name);
        channel_name_labels_.append(name);
        rl->addWidget(name);

        // Description column is now derived from the URL host — keeps the
        // row visually balanced without forcing the user to author copy.
        auto* desc = new QLabel(QUrl(ch.url).host());
        channel_desc_labels_.append(desc);
        rl->addWidget(desc, 1);

        connect(row, &QPushButton::clicked, this, [this, i]() { play_preset(i); });
        channel_rows_layout_->addWidget(row);
    }
}

// ── Page 1: Player view ──────────────────────────────────────────────────────

void VideoPlayerWidget::build_player_view() {
    player_page_ = new QWidget(this);
    auto* vl = new QVBoxLayout(player_page_);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->setSpacing(0);

#ifdef HAS_QT_MULTIMEDIA
    // VideoRenderWidget is a plain QWidget — no native Wayland surface.
    // Mouse events reach the tile's resize grip without any platform tricks.
    video_widget_ = new VideoRenderWidget(this);
    vl->addWidget(video_widget_, 1);

    // YouTube-style click-to-toggle: route the surface click through the
    // existing pause button click handler so both paths share one source
    // of truth.  The button is hidden in WebEngine mode (cross-origin
    // iframe), but it still exists — clicking it programmatically is a
    // no-op when player_ is null, which is the only state where this
    // would fire wrong.
    connect(video_widget_, &VideoRenderWidget::clicked, this, [this]() {
        if (play_pause_btn_)
            play_pause_btn_->click();
    });
    // YouTube-style double-click → fullscreen. Qt's event sequence
    // delivers a mousePressEvent before mouseDoubleClickEvent on a
    // dblclick, so the first click already fired `clicked` above and
    // toggled play/pause. Reverse that toggle here so the user's
    // pre-dblclick state survives the fullscreen entry — without
    // this, dblclicking a playing video drops into fullscreen
    // *paused* and the controls bar (where PAUSE/PLAY lives) is
    // hidden behind the fullscreen window, forcing the user to Esc
    // out just to resume.
    //
    // We bypass resume_playback() / play_pause_btn_->click(): the
    // player was running (or just paused) a frame ago, so no audio
    // re-attach or decoder rebuild is needed — a plain play()/pause()
    // pair suffices and is synchronous, so the state matches reality
    // by the time toggle_fullscreen() runs.
    connect(video_widget_, &VideoRenderWidget::doubleClicked, this, [this]() {
#    ifdef HAS_QT_MULTIMEDIA
        if (player_) {
            // StoppedState is left alone on purpose — it only occurs
            // after EOF or error, in which case the first click of
            // the dblclick already called player_->play() to restart
            // and there's nothing to reverse.
            if (player_->playbackState() == QMediaPlayer::PausedState)
                player_->play();
            else if (player_->playbackState() == QMediaPlayer::PlayingState)
                player_->pause();
        }
#    endif
        toggle_fullscreen();
    });

    player_ = new QMediaPlayer(this);
    audio_output_ = new QAudioOutput(this);
    audio_output_->setVolume(0.5f);
    // Pin to the *current* system default sink. Without an explicit
    // setDevice() Qt's PulseAudio/PipeWire backend creates the stream
    // without specifying a target sink, which lets PA's
    // stream-restore module reroute it to whichever sink finterm
    // most recently used by application-name — switching the system
    // default from speakers to a headset moves Chrome/YouTube but
    // leaves finterm pinned to the speakers. Naming the target sink
    // up-front bypasses stream-restore because PA only consults it
    // when no target is named.
    refresh_audio_output();

    // Re-route + rebuild the picker when the device LIST changes — headset
    // plug/unplug, Bluetooth connect/disconnect. Note audioOutputsChanged does
    // NOT fire on a pure default-sink swap (both devices still present); that
    // case is caught by the default_sink_poll_ timer set up just below, plus
    // re-pinning at the start of every fresh stream (see play_direct).
    media_devices_ = new QMediaDevices(this);
    connect(media_devices_, &QMediaDevices::audioOutputsChanged, this, [this]() {
        populate_audio_devices(); // refresh the combo list + selection
        refresh_audio_output();   // re-route to the (possibly new) target sink
    });

    // audioOutputsChanged covers device add/remove, but Qt emits *nothing* for
    // a pure default-sink swap — the device list is unchanged and only which
    // sink is the system default flips. That's the tail of every Bluetooth
    // reconnect: the headset's sink reappears in the list (one event, handled
    // above, but the default is still the speakers at that instant), then a
    // separate metadata event promotes it to default with no list change and
    // no signal. The result is exactly the reported bug — a stream that
    // started on the speakers never migrates to the headset that just became
    // default. setDevice() on the live QAudioOutput *does* re-route mid-stream
    // (verified), so all we lack is the trigger. defaultAudioOutput() reads a
    // cached singleton, so poll it on a slow timer and re-route the moment the
    // default moves out from under us. Follow-default mode only — an explicit
    // user pick (follow_system_default_ == false) is never overridden.
    default_sink_poll_ = new QTimer(this);
    default_sink_poll_->setInterval(2000);
    connect(default_sink_poll_, &QTimer::timeout, this, [this]() {
        if (!follow_system_default_ || !audio_output_)
            return;
        const QAudioDevice def = QMediaDevices::defaultAudioOutput();
        if (!def.isNull() && def.id() != audio_output_->device().id())
            refresh_audio_output();
    });
    // Started/stopped by the playbackStateChanged handler below — runs only
    // while a stream is playing.

    // QVideoSink is the frame delivery pipe: it receives decoded frames from
    // the multimedia engine and emits videoFrameChanged. The queued connection
    // crosses from the decode thread to the main thread cleanly.
    video_sink_ = new QVideoSink(this);
    player_->setVideoOutput(video_sink_);
    connect(video_sink_, &QVideoSink::videoFrameChanged, video_widget_, &VideoRenderWidget::present,
            Qt::QueuedConnection);

    // Count frames on the GUI thread (the sink emits from a backend thread, so
    // `this` as the context object makes the connection queued). This counter
    // is the watchdog's ground truth: media status can sit still and lie, a
    // frame arriving cannot.
    connect(video_sink_, &QVideoSink::videoFrameChanged, this, [this](const QVideoFrame&) { ++frames_seen_; });

    connect(player_, &QMediaPlayer::errorOccurred, this, &VideoPlayerWidget::on_player_error);

    // Nothing watched media status before this, which is why a live stream
    // that ran out of segments stayed "playing" forever with a frozen picture:
    // EndOfMedia and StalledMedia are reported HERE, not through
    // playbackStateChanged, so neither was ever seen.
    stall_timer_ = new QTimer(this);
    stall_timer_->setSingleShot(true);
    // Long enough that an ordinary rebuffer recovers on its own — reconnecting
    // on every hiccup would interrupt more playback than it restores.
    stall_timer_->setInterval(6000);
    connect(stall_timer_, &QTimer::timeout, this, [this]() { auto_reconnect(QStringLiteral("stalled")); });

    // The stall timer above only ever runs when the backend says StalledMedia.
    // It never says it when the segments themselves stop being fetchable: the
    // FFmpeg backend then parks at StoppedState + LoadingMedia and emits
    // nothing more, so a stream can die with every signal silent (reproduced
    // offscreen, 2026-08-19). The watchdog is what notices that, by watching
    // pictures rather than status.
    watchdog_ = new QTimer(this);
    watchdog_->setInterval(kWatchdogIntervalMs);
    connect(watchdog_, &QTimer::timeout, this, &VideoPlayerWidget::on_watchdog_tick);

    connect(player_, &QMediaPlayer::mediaStatusChanged, this, [this](QMediaPlayer::MediaStatus st) {
        switch (st) {
            case QMediaPlayer::StalledMedia:
                // Give it a chance to refill before intervening.
                if (player_->playbackState() == QMediaPlayer::PlayingState)
                    stall_timer_->start();
                break;
            case QMediaPlayer::BufferedMedia:
                // Buffered again: cancel any pending reconnect. The
                // attempt count is NOT refunded here — only pictures
                // do that, in on_watchdog_tick(). A dead stream can
                // still cycle its status, and refunding on status
                // alone gives it an endless reconnect budget.
                stall_timer_->stop();
                break;
            case QMediaPlayer::EndOfMedia:
                stall_timer_->stop();
                auto_reconnect(QStringLiteral("end of stream"));
                break;
            default:
                break;
        }
    });
    connect(player_, &QMediaPlayer::playbackStateChanged, this, [this](QMediaPlayer::PlaybackState s) {
        if (s == QMediaPlayer::PlayingState)
            play_in_progress_ = false;
        // Only watch the default sink while a stream is actually
        // playing — a default swap matters nowhere else (paused streams
        // re-route on resume via resume_playback(); stopped ones via
        // the per-stream re-pin in play_direct). Keeps the dashboard
        // idle when the user is just browsing the channel list.
        if (default_sink_poll_) {
            if (s == QMediaPlayer::PlayingState)
                default_sink_poll_->start();
            else
                default_sink_poll_->stop();
        }
        // Record the pause moment so resume_playback() can pick
        // between the cheap and the heavy recovery — both manual
        // pause and lock-auto-pause flow through this signal.
        if (s == QMediaPlayer::PausedState)
            paused_at_ = QDateTime::currentDateTime();
        // Reflect state on the pause/play button. StoppedState used to
        // fall through on the assumption that stopping always meant
        // stop_playback(), which hides the bar — but a stream that
        // ends or errors on its own stops with the bar still visible,
        // leaving the button reading PAUSE while nothing was playing.
        if (play_pause_btn_) {
            play_pause_btn_->setText(s == QMediaPlayer::PlayingState ? QString(QChar(0x23F8)) + " PAUSE"
                                                                     : QString(QChar(0x25B6)) + " PLAY");
        }
    });
#else
    status_label_placeholder_ =
        new QLabel("Qt Multimedia not available.\nBuild with Qt6 Multimedia for inline playback.");
    status_label_placeholder_->setAlignment(Qt::AlignCenter);
    vl->addWidget(status_label_placeholder_, 1);
#endif

    // Status overlay (loading / error)
    status_label_ = new QLabel;
    status_label_->setAlignment(Qt::AlignCenter);
    // One line; show_native_video_unavailable() alone lets its message wrap.
    status_label_->setFixedHeight(20);
    status_label_->hide();
    vl->addWidget(status_label_);

    stack_->addWidget(player_page_); // page 1

#ifdef HAS_QT_MULTIMEDIA
    // Space-bar pause/resume on the GL player. QShortcut scoped to
    // player_page_ with WidgetWithChildrenShortcut so it only fires
    // when the player page (not the channel list) has focus and
    // doesn't steal Space from any QLineEdit / QTextEdit elsewhere
    // in the app. Routes through play_pause_btn_->click() so the
    // existing state machine (PausedState → resume_playback,
    // PlayingState → pause, StoppedState → play, auto-pause-lock
    // latch clear) stays the single source of truth.
    auto* space_sc = new QShortcut(QKeySequence(Qt::Key_Space), player_page_);
    space_sc->setContext(Qt::WidgetWithChildrenShortcut);
    connect(space_sc, &QShortcut::activated, this, [this]() {
        if (play_pause_btn_ && play_pause_btn_->isVisible())
            play_pause_btn_->click();
    });
#endif
}

#ifdef HAS_QT_MULTIMEDIA
void VideoPlayerWidget::refresh_audio_output() {
    if (!player_ || !audio_output_)
        return;
    // Resolve the target sink: the live system default when following it,
    // otherwise the user-pinned device. Naming the sink explicitly also
    // bypasses PA's stream-restore module, which would otherwise re-pin
    // finterm by application-name to whichever sink it last used.
    QAudioDevice want;
    if (follow_system_default_) {
        want = QMediaDevices::defaultAudioOutput();
    } else {
        for (const QAudioDevice& d : QMediaDevices::audioOutputs()) {
            if (d.id() == pinned_audio_id_) {
                want = d;
                break;
            }
        }
        if (want.isNull()) {
            // Pinned device vanished (unplugged / removed) — fall back to the
            // system default and reflect that in the combo.
            want = QMediaDevices::defaultAudioOutput();
            follow_system_default_ = true;
            pinned_audio_id_.clear();
            // Persist the revert: otherwise the stale pinned id reloads on the
            // next launch and re-triggers this fallback forever, so the player
            // never simply follows the system default like the user expects.
            QSettings s(finterm::AppIdentity::kOrg, finterm::AppIdentity::kApp);
            s.setValue(QStringLiteral("video/audio_follow_default"), true);
            s.setValue(QStringLiteral("video/audio_pinned_id"), QByteArray());
            if (audio_device_combo_) {
                QSignalBlocker block(audio_device_combo_);
                audio_device_combo_->setCurrentIndex(0);
            }
        }
    }
    if (!want.isNull() && audio_output_->device().id() != want.id()) {
        // Log only on an actual switch (keeps it quiet). If the user reports
        // audio on the wrong sink, this line reveals which device Qt routed to.
        LOG_INFO("VideoPlayer", "Routing audio to sink: " + want.description());
    }
    audio_output_->setDevice(want);
    // Re-attach so a player_ that quietly dropped its output across
    // a source reset (Qt6 FFmpeg backend, 07737672) picks it back
    // up. No-op when already attached.
    player_->setAudioOutput(audio_output_);
}

void VideoPlayerWidget::populate_audio_devices() {
    if (!audio_device_combo_)
        return;
    // Rebuild without firing currentIndexChanged (which would re-route audio);
    // we restore the user's selection ourselves below.
    QSignalBlocker block(audio_device_combo_);
    audio_device_combo_->clear();

    const QAudioDevice def = QMediaDevices::defaultAudioOutput();
    audio_device_combo_->addItem(def.isNull() ? QStringLiteral("System default")
                                              : QStringLiteral("System default · %1").arg(def.description()),
                                 QByteArray()); // empty itemData == follow the system default

    int select = 0; // default to "System default"
    for (const QAudioDevice& d : QMediaDevices::audioOutputs()) {
        audio_device_combo_->addItem(d.description(), d.id());
        if (!follow_system_default_ && d.id() == pinned_audio_id_)
            select = audio_device_combo_->count() - 1;
    }
    audio_device_combo_->setCurrentIndex(select);
}
#endif

void VideoPlayerWidget::sync_web_mode_controls() {
    // Native-pipeline-only controls track the active engine. Each guarded by
    // its own existence so this compiles in any multimedia/webengine combo.
    if (play_pause_btn_)
        play_pause_btn_->setVisible(!use_web_engine_);
#ifdef HAS_QT_MULTIMEDIA
    if (audio_device_combo_)
        audio_device_combo_->setVisible(!use_web_engine_);
#endif
}

// Resume from a paused stream by picking the lightest correct
// recovery for the situation:
//
//   • Short pauses (<= kPauseLiveResetThresholdSec) and VOD sources
//     use a setSource(same) workaround — rebuilds the decoder chain
//     (fixes Qt6 FFmpeg's audio-sink detach on pause→play) without
//     losing the buffered position or paying the ~1 s playlist
//     re-fetch.
//
//   • Long pauses on the local trimming-proxy URL trigger a full
//     reset (stop → clear source → re-set source → defensively
//     re-attach outputs → play).  This is the only path that
//     escapes the freeze where Qt tries to resume from a segment
//     that has fallen out of the proxy's ~6-segment window — and
//     it matches live-TV semantics ("rejoin the broadcast now"
//     rather than "play back the gap").
//
// The threshold is conservative: HLS segments are typically 5–10s,
// the proxy keeps ~6, so the cursor can stay valid for ~30s in
// theory.  In practice we go full-reset after 5s of pause on the
// proxy URL — small enough that the user rarely runs into the
// freeze, large enough that genuine "click PAUSE then immediately
// click PLAY" stays on the cheap path.
//
// Contract: this helper *only* handles the Paused→Playing edge.  It
// is a no-op on Stopped or Playing.  Callers that want different
// behavior on Stopped (e.g. PLAY-after-STOP restart) handle that
// themselves — keeping this helper single-purpose lets the unlock
// auto-resume be a one-liner with the right safety semantics
// (auto_paused_on_lock_ contract: "we paused it; resume only if
// it's still paused; otherwise leave alone").
bool VideoPlayerWidget::is_live_source() const {
#ifdef HAS_QT_MULTIMEDIA
    if (!player_)
        return false;
    // LiveHlsProxy binds 127.0.0.1, but the player URL is built with either
    // the literal or the hostname depending on the call site.
    const QString host = player_->source().host();
    return host == QLatin1String("127.0.0.1") || host == QLatin1String("localhost");
#else
    return false;
#endif
}

bool VideoPlayerWidget::recovery_suppressed() const {
    return QDateTime::currentMSecsSinceEpoch() < suppress_recovery_until_ms_;
}

void VideoPlayerWidget::suppress_recovery_briefly() {
    // A window, not a flag. QMediaPlayer::errorOccurred arrives from the
    // demuxer's own thread, so an error caused by a teardown can land several
    // event-loop turns after the teardown returned — a flag cleared at the end
    // of the synchronous block would already be down by then.
    suppress_recovery_until_ms_ = QDateTime::currentMSecsSinceEpoch() + kRecoverySuppressMs;
}

void VideoPlayerWidget::set_playback_intent(bool want_playing) {
#ifdef HAS_QT_MULTIMEDIA
    want_playing_ = want_playing;
    if (!watchdog_)
        return;
    if (want_playing) {
        // Restart the count from here so the seconds spent paused, resolving
        // or reloading are never charged against the stream.
        frames_at_check_ = frames_seen_;
        position_at_check_ = player_ ? player_->position() : -1;
        starved_ticks_ = 0;
        good_ticks_ = 0;
        watchdog_->start();
    } else {
        watchdog_->stop();
        starved_ticks_ = 0;
    }
#else
    Q_UNUSED(want_playing);
#endif
}

void VideoPlayerWidget::on_watchdog_tick() {
#ifdef HAS_QT_MULTIMEDIA
    if (!player_ || !want_playing_ || auto_paused_on_lock_)
        return;
    // Someone paused without going through the button (nothing does today,
    // but a pause is never a fault).
    if (player_->playbackState() == QMediaPlayer::PausedState)
        return;

    const quint64 frames = frames_seen_;
    const qint64 pos = player_->position();
    // Position covers an audio-only source, which delivers no frames at all.
    const bool progressed = frames != frames_at_check_ || (pos > 0 && pos != position_at_check_);
    frames_at_check_ = frames;
    position_at_check_ = pos;

    if (progressed) {
        // Real pictures are the only thing that refunds the reconnect budget,
        // so a stream that hiccups hourly never runs out and a dead one stops
        // retrying. The refund needs SUSTAINED progress, not one good tick: a
        // stream that plays two seconds after each reconnect and dies again
        // would otherwise top its budget back up every round and retry until
        // the app is closed.
        starved_ticks_ = 0;
        if (++good_ticks_ >= kGoodTicksToRefund)
            reconnect_attempts_ = 0;
        if (status_label_ && !status_label_->isHidden() &&
            (status_label_->text().startsWith(QLatin1String("Reconnecting")) ||
             status_label_->text().startsWith(QLatin1String("Reloading"))))
            status_label_->hide();
        return;
    }

    good_ticks_ = 0;
    if (++starved_ticks_ < kStarvedTicksToRecover)
        return;
    starved_ticks_ = 0;
    auto_reconnect(QStringLiteral("no picture for %1s").arg(kStarvedTicksToRecover * kWatchdogIntervalMs / 1000));
#endif
}

void VideoPlayerWidget::auto_reconnect(const QString& why) {
#ifdef HAS_QT_MULTIMEDIA
    if (!player_ || auto_paused_on_lock_ || recovery_suppressed())
        return;
    // Nothing to recover: the user pressed BACK (stop_playback() clears both)
    // or never started anything. Without this an error arriving late from that
    // teardown would put the stream back on top of the channel list.
    if (current_url_.isEmpty() && url_before_error_.isEmpty())
        return;
    if (stack_ && stack_->currentIndex() != 1) {
        set_playback_intent(false); // not on the player page: nothing to watch
        return;
    }
    // No backend: there is no stream to recover, only a machine that cannot
    // decode one. Reconnecting would re-run yt-dlp five times and then blame
    // the stream.
    if (!player_->isAvailable()) {
        show_native_video_unavailable();
        return;
    }
    // A live stream does not end and does not stall for good: the segment
    // window rolled past the buffered position, the transport hiccuped, or the
    // session behind it was retired. All transport conditions, and the only
    // correct response is to get back to the live edge. A VOD genuinely ends
    // and a finished clip must not be dragged back to its first frame, so
    // recovery is limited to sources we know are live.
    if (!is_live_source() && !current_is_live_) {
        set_playback_intent(false); // and stop asking about it every tick
        return;
    }
    if (reconnect_attempts_ >= kMaxReconnects) {
        give_up_on_stream(why);
        return;
    }

    // ESCALATION. The first attempt re-opens the same source: that is the
    // cheap, correct fix for a transport hiccup or a rolled segment window,
    // and it keeps the relay and its resolved URL. Every attempt after it
    // re-resolves, because a source that did not come back on a re-open is
    // not a source with a hiccup — it is a dead session, and re-opening a
    // dead session is what left the player stuck with a PLAY button that
    // did nothing.
    if (reconnect_attempts_ == 0) {
        reconnect_attempts_ = 1;
        LOG_INFO("VideoPlayer", QString("Live stream %1 — reloading source (1/%2)").arg(why).arg(kMaxReconnects));
        status_label_->setText(QStringLiteral("Reloading stream… (%1)").arg(why));
        status_label_->show();
        hard_reload_source();
        return;
    }
    // Two failed recoveries is enough evidence that the direct path cannot
    // hold this stream — a fresh resolve did not help, so the next one will
    // not either. Switch transports rather than spending the whole budget
    // proving it five times over. One stall is a transient and still gets the
    // cheap reload; this only fires on the second.
    if (reconnect_attempts_ >= kAttemptsBeforeWebFallback && fall_back_to_web(why))
        return;
    // re_resolve_source() does its own budget accounting, so it is safe to
    // reach directly — which the unlock path does.
    re_resolve_source(why);
#else
    Q_UNUSED(why);
#endif
}

// Hand this stream to the embedded player, which is a browser and therefore
// does not depend on a yt-dlp URL at all.
//
// The direct path fetches segments with credentials yt-dlp obtained without a
// proof-of-origin token, and googlevideo stops honouring those about 35
// seconds later — measured with plain ffmpeg, no finterm in the loop:
// 34.6 seconds decoded, then 403 on every segment, on every client (web,
// android_vr), every rendition (1080/720/480/360) and either User-Agent.
// Chromium runs YouTube's own JS, mints the token, and plays the same stream
// indefinitely — which is exactly what the browser next to us is doing.
//
// So when the direct path has proved it cannot hold the stream, stop retrying
// it and use the transport that works.
bool VideoPlayerWidget::fall_back_to_web(const QString& why) {
#if defined(HAS_QT_WEBENGINE) && defined(HAS_QT_MULTIMEDIA)
    const QString url = !current_url_.isEmpty() ? current_url_ : url_before_error_;
    if (url.isEmpty() || !is_youtube_url(url) || web_fallback_done_)
        return false;
    const QString vid = extract_youtube_id(url);
    if (vid.isEmpty())
        return false; // a channel URL needs a resolve, which is the thing failing

    LOG_INFO("VideoPlayer", QString("direct stream unusable (%1) — switching to the embedded player").arg(why));
    web_fallback_done_ = true; // one switch per stream, never a loop
    set_playback_intent(false);
    suppress_recovery_briefly();
    player_->stop();
    release_source_then([] {}); // counted: a GL pick right after waits for it
    stop_hls_proxy();
    status_label_->setText(QStringLiteral("The direct stream kept expiring — switched to the embedded player."));
    status_label_->show();
    play_web_video_id(vid, current_title_.isEmpty() ? QStringLiteral("Live Stream") : current_title_, url);
    return true;
#else
    Q_UNUSED(why);
    return false;
#endif
}

void VideoPlayerWidget::give_up_on_stream(const QString& why) {
#ifdef HAS_QT_MULTIMEDIA
    // Before telling the user to press PLAY on something that will fail the
    // same way, try the transport that does not depend on a yt-dlp URL.
    if (fall_back_to_web(why))
        return;
    set_loading(false);
    set_playback_intent(false); // stop retrying; the user's PLAY restarts it
    play_in_progress_ = false;
    // STOP the player. The failure this exists for leaves it in PlayingState
    // with a frozen picture, so playbackStateChanged never fires and the
    // button still reads PAUSE — pressing it would pause a stream that is not
    // running instead of retrying, and the message below could not be obeyed
    // in one press.
    if (player_ && player_->playbackState() != QMediaPlayer::StoppedState) {
        suppress_recovery_briefly();
        player_->stop();
    }
    status_label_->setText(QStringLiteral("Stream stopped after %1 reconnect attempts (%2). Press PLAY to try "
                                          "again.")
                               .arg(kMaxReconnects)
                               .arg(why));
    status_label_->show();
    LOG_WARN("VideoPlayer", QString("Live stream gave up after %1 attempts (%2)").arg(kMaxReconnects).arg(why));
#else
    Q_UNUSED(why);
#endif
}

void VideoPlayerWidget::show_native_video_unavailable() {
#ifdef HAS_QT_MULTIMEDIA
    namespace video = finterm::services::video;
    const auto why = video::classify_native_video(false, video::media_foundation_present());
    set_loading(false);
    set_playback_intent(false); // no watchdog, no reconnects: nothing can fix it from here
    play_in_progress_ = false;
    if (stall_timer_)
        stall_timer_->stop();
    // The page is the caller's to choose: play_url() shows the player page,
    // the recovery paths are already on it.
    // This message alone may take several lines (and carries a link). Other
    // status text keeps the one fixed line: they appear only with a backend,
    // and a missing backend stays missing for the whole session.
    status_label_->setWordWrap(true);
    status_label_->setOpenExternalLinks(true);
    status_label_->setMinimumHeight(20);
    status_label_->setMaximumHeight(QWIDGETSIZE_MAX);
    status_label_->setText(video::native_video_unavailable_message(why));
    status_label_->show();
    if (!native_unavailable_logged_) {
        native_unavailable_logged_ = true;
        LOG_WARN("VideoPlayer", why == video::NativeVideoUnavailable::MediaFoundationMissing
                                    ? QStringLiteral("no multimedia backend: Media Foundation (mfplat.dll) is missing "
                                                     "— Windows N/KN without the Media Feature Pack")
                                    : QStringLiteral("no multimedia backend loaded — video playback unavailable"));
    }
#endif
}

void VideoPlayerWidget::re_resolve_source(const QString& why, bool user_initiated) {
#ifdef HAS_QT_MULTIMEDIA
    // The suppression window exists to ignore errors OUR teardown caused. A
    // person pressing PLAY is not that — and give_up_on_stream() stops the
    // player inside the window, so gating here meant "press PLAY to try
    // again" did nothing for the 1.5 s right after the message appeared.
    if (!player_ || (!user_initiated && recovery_suppressed()))
        return;
    if (user_initiated)
        suppress_recovery_until_ms_ = 0;
    // on_player_error() clears current_url_ so refresh_data() stops retrying a
    // broken stream; url_before_error_ is where it went.
    const QString url = !current_url_.isEmpty() ? current_url_ : url_before_error_;
    if (url.isEmpty()) {
        set_playback_intent(false);
        return;
    }
    // No backend: a re-resolve can only end in the same blank picture. Only
    // on the player page (PLAY, the unlock path) — never pulled on top.
    if (!player_->isAvailable()) {
        if (stack_ && stack_->currentIndex() == 1)
            show_native_video_unavailable();
        else
            set_playback_intent(false);
        return;
    }
    // Counted here rather than by the caller, because the unlock path reaches
    // this directly and must not be able to retry past the cap.
    if (reconnect_attempts_ >= kMaxReconnects) {
        give_up_on_stream(why);
        return;
    }
    ++reconnect_attempts_;

    LOG_INFO(
        "VideoPlayer",
        QString("Re-resolving live stream (%1) — attempt %2/%3").arg(why).arg(reconnect_attempts_).arg(kMaxReconnects));
    // Drop everything the dead session owns before asking for a new one: the
    // player's hold on the old relay URL, and the relay itself. play_url()
    // resolves from the channel URL again, which is the only thing that gets
    // fetchable segments back.
    const QString title = current_title_;
    pending_reload_src_.clear();
    if (stall_timer_)
        stall_timer_->stop();
    // Closing the relay under a demuxer that has not finished releasing can
    // itself raise a playback error. That error is a consequence of this
    // teardown, not a stream that needs rescuing — without the latch it
    // re-enters here and starts a second concurrent resolve, each tearing
    // down the other's relay.
    suppress_recovery_briefly();
    player_->stop();
    url_before_error_.clear();
    errored_source_.clear();
    status_label_->setText(QStringLiteral("Reconnecting… (%1)").arg(why));
    status_label_->show();
    set_playback_intent(false); // re-armed when the new source starts playing

    // Let the teardown above finish before anything opens a new source. The
    // YouTube path takes a yt-dlp round trip and would never have raced it,
    // but a direct URL re-sets the source synchronously inside play_url() —
    // and a new open racing an old teardown is what wedges the FFmpeg backend
    // for good (see hard_reload_source(), same 250 ms).
    const QString resolved_title = title.isEmpty() ? QStringLiteral("Live Stream") : title;
    // Own the stream for the length of the wait: current_url_ identifies it
    // (on_player_error may have cleared it) and play_in_progress_ keeps a
    // refresh tick from starting a second attempt in the gap.
    current_url_ = url;
    play_in_progress_ = true;
    // The shared helper empties the source and is the ONLY setSource here: a
    // second, earlier one let its NoMedia arrive after the guard connected and
    // fire the reopen at once. Counted, so other opens wait on it too.
    release_source_then([this, url, resolved_title, gen = switch_token_]() {
        // The user picked another channel while we waited — theirs wins. The
        // generation catches a re-pick of the SAME channel, which the URL
        // cannot: that pick already opened it, and this would open it twice.
        if (gen != switch_token_ || current_url_ != url)
            return;
        play_url(url, resolved_title);
    });
    // Relay closed after the source is emptied, as before.
    stop_hls_proxy();
#else
    Q_UNUSED(why);
#endif
}

void VideoPlayerWidget::hard_reload_source() {
#ifdef HAS_QT_MULTIMEDIA
    if (!player_)
        return;
    // errorOccurred clears current_url_, but the player keeps the source it
    // failed on, so that is the reliable place to read it back from.
    const QUrl src = pending_reload_src_.isValid() ? pending_reload_src_ : player_->source();
    if (!src.isValid())
        return;

    pending_reload_src_ = src;
    const quint64 rgen = ++reload_gen_; // a newer reload supersedes this one
    // Close the door on refresh_data() for the duration. Between the teardown
    // and the deferred play() the player is Stopped with a non-empty
    // current_url_, which is precisely the state a refresh tick turns into a
    // second setSource() on a half-torn-down player — the double-open that
    // wedges the backend for good. Cleared on PlayingState or on error.
    play_in_progress_ = true;
    // The teardown below can raise an error of its own. It is noise from a
    // reload we asked for, not a stream to rescue — without this it escalates
    // the ladder and aborts the very reload that caused it.
    suppress_recovery_briefly();
    player_->stop();
    release_source_then([this, gen = switch_token_, rgen]() {
        // teardown_playback() (BACK / a switch) bumps switch_token_ and
        // clears pending_reload_src_; a newer reload bumps reload_gen_. Any
        // of them cancels this reopen — it must not reopen a LATER reload's
        // source before that reload's own release is done.
        if (gen != switch_token_ || rgen != reload_gen_)
            return;
        if (!player_ || !pending_reload_src_.isValid())
            return;
        const QUrl s = pending_reload_src_;
        pending_reload_src_.clear();
        player_->setSource(s);
        // Re-attach after the source is set: the Qt6 FFmpeg backend has been
        // observed dropping outputs across a source reset.
        refresh_audio_output();
        if (video_sink_)
            player_->setVideoOutput(video_sink_);
        if (status_label_)
            status_label_->hide(); // clear any error left from the dead load
        // Recovering the stream also recovers its refresh: without this the
        // stream plays but refresh_data() stays disabled from the error.
        // Only when the player is still on the source that errored — if the
        // user has since chosen another stream whose own load failed, the
        // remembered URL belongs to the old one and restoring it would play
        // and then keep refreshing something they did not select.
        if (current_url_.isEmpty() && !url_before_error_.isEmpty() && s == errored_source_) {
            current_url_ = url_before_error_;
        }
        url_before_error_.clear();
        errored_source_.clear();
        // Arm the watchdog on the re-open. If the source is dead the player
        // parks silently here, and this is what notices and escalates.
        set_playback_intent(true);
        player_->play();
    });
#endif
}

void VideoPlayerWidget::release_source_then(std::function<void()> next) {
#ifdef HAS_QT_MULTIMEDIA
    // WAIT FOR THE OLD MEDIA TO ACTUALLY BE RELEASED before opening the new
    // one. Re-setting in the same turn makes the new demuxer open race the old
    // one's teardown, and FFmpeg aborts it through its interrupt callback with
    // "Immediate exit requested" — which is unrecoverable: the player is left
    // holding a source it will never load, so every play() after it returns
    // silently. Pause still works (it needs no media) and play does nothing.
    //
    // NoMedia is the backend saying the teardown is done. It is not safe to
    // assume that happens within one event-loop turn: the demuxer runs on its
    // own thread. So this waits for the signal, with a timer as a backstop in
    // case a backend never emits it, or emitted it synchronously from
    // setSource() — a late reopen is recoverable, a wedged player is not.
    //
    // ORDER MATTERS: setSource() BEFORE connecting. A NoMedia the backend
    // emits synchronously from setSource() must be missed — heard, it would
    // run `next` inside this call, which is the same-turn reopen this exists
    // to prevent. The backstop covers that case.
    ++releases_pending_;
    player_->setSource(QUrl{});
    auto* guard = new QObject(this);
    auto fired = std::make_shared<bool>(false);
    auto fire = [this, guard, fired, next]() {
        // Whichever of the signal and the backstop arrives first does the
        // work; deleting the guard disconnects the other.
        if (*fired)
            return;
        *fired = true;
        guard->deleteLater();
        --releases_pending_;
        next();
    };
    connect(player_, &QMediaPlayer::mediaStatusChanged, guard, [fire](QMediaPlayer::MediaStatus st) {
        if (st == QMediaPlayer::NoMedia)
            fire();
    });
    QTimer::singleShot(250, guard, fire);
#else
    next();
#endif
}

void VideoPlayerWidget::resume_playback() {
#ifdef HAS_QT_MULTIMEDIA
    if (!player_ || player_->playbackState() != QMediaPlayer::PausedState)
        return;
    set_playback_intent(true);
    const QUrl src = player_->source();
    if (!src.isValid()) {
        player_->play();
        return;
    }

    constexpr qint64 kPauseLiveResetThresholdSec = 5;
    // LiveHlsProxy binds 127.0.0.1 but the player URL may be constructed
    // with either the literal or the hostname depending on call site —
    // accept both so we don't silently fall onto the heavy path for a
    // local-proxy URL and risk the long-pause freeze.
    const QString host = src.host();
    const bool is_live_proxy = host == QLatin1String("127.0.0.1") || host == QLatin1String("localhost");
    const qint64 elapsed_sec = paused_at_.isValid() ? paused_at_.secsTo(QDateTime::currentDateTime()) : 0;
    const bool needs_full_reset = is_live_proxy && elapsed_sec > kPauseLiveResetThresholdSec;

    if (needs_full_reset) {
        // Live HLS, paused long enough that the proxy's 6-segment
        // window has rolled past our buffered position. Only path
        // where setSource() is justified: we MUST re-fetch a fresh
        // playlist to land at the live edge.
        //
        // Order matters — without the explicit empty setSource()
        // between stop() and setSource(src), Qt may treat the re-set
        // as a seek and reuse the stale cursor.
        // Re-opens the playlist a turn later so the new open cannot race the
        // teardown; it re-attaches the outputs and plays.
        //
        // Charge it to the reconnect budget. A re-open is exactly what the
        // ladder's first attempt is, so if the watchdog finds no picture after
        // this one it escalates straight to a re-resolve instead of spending
        // another twelve seconds re-opening the same dead session — which is
        // the wait the user sat through on unlock.
        if (reconnect_attempts_ < 1)
            reconnect_attempts_ = 1;
        hard_reload_source();
        return;
    }

    // Cheap path — short pauses (VOD always, and live ≤5s). DO NOT
    // call setSource(same) here: it tears down the decoder chain and
    // races with the immediate play() below, leaving the player in a
    // half-loaded state where playbackState transitions to Playing
    // (the button text flips correctly) but the new decoder has not
    // yet emitted frames. On a live stream the playlist re-fetch can
    // take seconds — "paused for long time" — and intermittently
    // fails entirely if the stream is mid-rollover.
    //
    // The original setSource(same) workaround (07737672) was intended
    // to fix a Qt6 FFmpeg audio-sink detach across pause→play.
    // refresh_audio_output() achieves the same re-attach without the
    // source reload — it's a documented API call to (re)bind the
    // audio chain, completes synchronously, no race — and as a bonus
    // picks up any system-default sink change that happened while
    // paused. setVideoOutput is symmetric insurance.
    refresh_audio_output();
    if (video_sink_)
        player_->setVideoOutput(video_sink_);
    player_->play();
#endif
}

// ── Page 2: WebEngine player ─────────────────────────────────────────────────
#ifdef HAS_QT_WEBENGINE
void VideoPlayerWidget::build_web_view() {
    auto* profile = new QWebEngineProfile(QStringLiteral("finterm_tv"), this);
    // Autoplay, JS and the Chromium user agent (YouTube refuses the default
    // "QtWebEngine/x" agent) — shared with the earnings-call player.
    finterm::ui::configure_media_profile(profile);
    profile->settings()->setAttribute(QWebEngineSettings::FullScreenSupportEnabled, true);

    web_view_ = new QWebEngineView(profile, this);
    web_view_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    // Auto-grant media permissions (Qt 6.8+ API).
    connect(web_view_->page(), &QWebEnginePage::permissionRequested, this, [](QWebEnginePermission permission) {
        using PT = QWebEnginePermission::PermissionType;
        const auto t = permission.permissionType();
        if (t == PT::MediaAudioCapture || t == PT::MediaVideoCapture || t == PT::MediaAudioVideoCapture ||
            t == PT::DesktopVideoCapture || t == PT::DesktopAudioVideoCapture)
            permission.grant();
    });

    // Honor HTML5 fullscreen requests from the YouTube iframe (the ⛶
    // button inside its own player chrome). Without accept() the
    // request is denied by default and the iframe stays embedded. We
    // mirror the toggle into our own reparent path so the QWebEngineView
    // also fills the screen — accepting alone only sizes the <video>
    // to the view's bounds, not the display.
    connect(web_view_->page(), &QWebEnginePage::fullScreenRequested, this, [this](QWebEngineFullScreenRequest request) {
        request.accept();
        if (request.toggleOn() && !fullscreen_target_) {
            fullscreen_via_web_request_ = true;
            enter_fullscreen();
        } else if (!request.toggleOn() && fullscreen_target_) {
            exit_fullscreen();
        }
    });

    stack_->addWidget(web_view_); // page 2
    apply_read_aloud_mute(finterm::services::TtsService::instance().is_reading());
}

// Embed a YouTube video by ID — the path that already works smoothly for
// custom URLs. Channel-level embed restrictions (CNBC error 152) DO NOT apply
// at the individual video level, only at the `live_stream?channel=` endpoint.
void VideoPlayerWidget::play_web_video_id(const QString& video_id, const QString& title, const QString& source_url) {
    if (!web_view_)
        build_web_view();
    // Clear Spotify-mode latches in case the user switched from a Spotify
    // embed straight to a YouTube URL without hitting BACK. Without this the
    // lock handler would keep posting Spotify-targeted messages to a YouTube
    // iframe (harmless — wrong origin — but the visibility latch on
    // play_pause_btn_ would also stay stuck off).
    web_is_spotify_ = false;
    spotify_auto_paused_on_lock_ = false;
    sync_web_mode_controls();

    const QString embed_url = QString("https://www.youtube-nocookie.com/embed/%1"
                                      "?autoplay=1&controls=1&rel=0"
                                      "&origin=https://www.youtube-nocookie.com")
                                  .arg(video_id);

    const QString html =
        QStringLiteral("<!DOCTYPE html><html><head><style>"
                       "*{margin:0;padding:0;box-sizing:border-box;background:#000}"
                       "iframe{border:none;width:100vw;height:100vh}"
                       "</style></head><body>"
                       "<iframe src='%1' allow='autoplay;fullscreen;encrypted-media' allowfullscreen></iframe>"
                       "</body></html>")
            .arg(embed_url);

    web_view_->setHtml(html, QUrl("https://www.youtube-nocookie.com"));

    play_in_progress_ = false;
    current_url_ = source_url;
    current_title_ = title;
    now_playing_->setText(QChar(0x25B6) + QString(" ") + title);
    set_channel_title(title);
    status_label_->hide();
    controls_->show();
    stack_->setCurrentIndex(2);
}

// Run yt-dlp to extract the *current* live video ID from a channel URL,
// then embed that single video — same code path as custom URLs. Fast because
// we only ask for the ID, not the HLS manifest.
void VideoPlayerWidget::resolve_live_id_and_play_web(const QString& channel_url, const QString& title) {
    const QString ytdlp = resolve_ytdlp_program();
    if (ytdlp.isEmpty()) {
        // No yt-dlp available — show an error directly in the web view.
        if (!web_view_)
            build_web_view();
        web_view_->setHtml(QStringLiteral("<html><body style='background:#000;color:#999;font:14px sans-serif;"
                                          "display:flex;align-items:center;justify-content:center;height:100vh'>"
                                          "<div>The live stream can't be found.<br>%1</div></body></html>")
                               .arg(finterm::services::video::ytdlp_missing_message().toHtmlEscaped()));
        controls_->show();
        stack_->setCurrentIndex(2);
        return;
    }

    // Loading placeholder while yt-dlp runs (~2-3 s).
    if (!web_view_)
        build_web_view();
    web_view_->setHtml(QStringLiteral("<html><body style='background:#000;color:#888;font:14px sans-serif;"
                                      "display:flex;align-items:center;justify-content:center;height:100vh'>"
                                      "Resolving live stream…</body></html>"));
    current_url_ = channel_url;
    current_title_ = title;
    now_playing_->setText(QChar(0x25B6) + QString(" ") + title + " (resolving…)");
    set_channel_title(title);
    controls_->show();
    stack_->setCurrentIndex(2);

    kill_resolve(); // a new request supersedes any resolve still running
    // The web path never holds play_in_progress_; take it over from a native
    // resolve just killed, or a failed web resolve leaves it stuck forever
    // (REFRESH dead, PLAY "still opening").
    play_in_progress_ = false;
    auto* proc = new QProcess(this);
    resolve_proc_ = proc; // QPointer: nulls itself when the finished proc is deleted
    proc->setProperty("requested_url", channel_url);
    proc->setProperty("requested_title", title);
    connect(proc, &QProcess::finished, this, [this, proc](int code, QProcess::ExitStatus) {
        const QString req_url = proc->property("requested_url").toString();
        const QString req_title = proc->property("requested_title").toString();
        proc->deleteLater();

        // Drop result if the user switched channels in the meantime.
        if (req_url != current_url_)
            return;

        if (code != 0) {
            LOG_ERROR("VideoPlayer", "yt-dlp --print id failed: " + proc->readAllStandardError().left(250));
            return;
        }
        const QString video_id = QString::fromLatin1(proc->readAllStandardOutput()).trimmed().section('\n', 0, 0);
        if (video_id.size() != 11) {
            LOG_ERROR("VideoPlayer", "yt-dlp returned unexpected ID: " + video_id);
            return;
        }
        play_web_video_id(video_id, req_title, req_url);
    });

    // --print id alone is fast: yt-dlp resolves the channel's current live video
    // ID without touching the HLS manifest. --js-runtimes node bypasses yt-dlp's
    // PoToken / signature deciphering issues on recent YouTube changes.
    proc->start(ytdlp, {"--print", "id", "--no-download", "--no-playlist", "--quiet", "--no-warnings", "--js-runtimes",
                        "node", channel_url});
}

void VideoPlayerWidget::play_web(const QString& channel_url, const QString& title) {
    // Direct video ID (custom URL): embed immediately. No network round-trip.
    const QString vid = extract_youtube_id(channel_url);
    if (!vid.isEmpty()) {
        play_web_video_id(vid, title, channel_url);
        return;
    }
    // Channel /live URL (preset): yt-dlp resolves the current live video ID,
    // then embeds that specific video. Bypasses channel-level embed restriction
    // (error 152) because the restriction applies to live_stream?channel=, not
    // to /embed/VIDEO_ID itself.
    resolve_live_id_and_play_web(channel_url, title);
}

void VideoPlayerWidget::stop_web() {
    if (web_view_)
        web_view_->setUrl(QUrl("about:blank"));
    // Clear Spotify-specific latches so a subsequent unlock or refresh doesn't
    // try to resume something we already tore down.
    web_is_spotify_ = false;
    spotify_auto_paused_on_lock_ = false;
}

// Render a Spotify resource via the official embed iframe.
//
// We load https://open.spotify.com/embed/<type>/<id>?utm_source=generator
// directly into QWebEngineView. No HTML wrapper — Spotify's embed page is
// already a chromeless player, and loading it as the top-level document means
// the page's own origin (open.spotify.com) hosts the iframe-API JS. That
// matters because some of the embed's internal navigation (Premium upsell,
// "Listen in app") only renders when the page origin matches the embed's
// expectations.
//
// Hard-strip any query the user pasted (typically `?si=…` share tokens). The
// embed only needs `utm_source=generator` for analytics; passing through
// arbitrary query state has occasionally surfaced inconsistent embed UI.
void VideoPlayerWidget::play_spotify_embed(const QString& type, const QString& id, const QString& title,
                                           const QString& source_url) {
    if (!web_view_)
        build_web_view();

        // Tear down any GL pipeline that was running — otherwise the user would
        // hear the previous stream alongside the Spotify embed with no obvious
        // way to silence it (the GL pause button gets hidden below). Symmetric
        // with play_via_proxy() / play_direct(), which stop their own pipelines
        // before swapping pages.
#    ifdef HAS_QT_MULTIMEDIA
    if (player_) {
        player_->stop();
        if (video_widget_)
            video_widget_->clear_frame();
    }
    stop_hls_proxy();
    current_is_live_ = false;
    auto_paused_on_lock_ = false;
#    endif

    const QString embed_url = QStringLiteral("https://open.spotify.com/embed/%1/%2?utm_source=generator").arg(type, id);
    web_view_->setUrl(QUrl(embed_url));

    web_is_spotify_ = true;
    spotify_auto_paused_on_lock_ = false;
    play_in_progress_ = false;
    current_url_ = source_url;
    current_title_ = title;
    now_playing_->setText(QChar(0x25B6) + QString(" ") + title);
    set_channel_title(title);
    status_label_->hide();
    controls_->show();
    // Spotify's iframe owns the transport UI — its play/pause is reachable
    // inside the embed. Hide our pause button so users don't expect it to
    // drive the embed (cross-origin postMessage is best-effort; the visible
    // controls live inside the iframe).
    if (play_pause_btn_)
        play_pause_btn_->setVisible(false);
#    ifdef HAS_QT_MULTIMEDIA
    // The embed owns its own audio too — hide the GL device picker here.
    if (audio_device_combo_)
        audio_device_combo_->setVisible(false);
#    endif
    stack_->setCurrentIndex(2);
}
#endif

VideoPlayerWidget::~VideoPlayerWidget() {
#ifdef HAS_QT_MULTIMEDIA
    // A pending release_source_then() guard is a child that outlives this
    // body; player_ (an earlier child) dies first and may emit NoMedia on the
    // way out, which would run the guard against destroyed members.
    if (player_)
        player_->disconnect();
#endif
    // If we're being destroyed mid-fullscreen, the reparented surface
    // is no longer in Qt's parent-child chain (setParent(nullptr) ran
    // in enter_fullscreen). Without explicit cleanup it leaks; worse,
    // the qApp event filter we installed still points at this dying
    // QObject and the next key press anywhere in the app would
    // dispatch into freed memory.
    //
    // Order matters: remove the filter first so no event can reach a
    // half-destroyed `this`, then delete the orphan. The player_ /
    // video_sink_ are still children of `this` and will be torn down
    // by Qt's normal child-destruction immediately after this body
    // returns — any in-flight queued frames whose receiver
    // (video_widget_) we just deleted are discarded by Qt's
    // dead-receiver check on QueuedConnection delivery.
    if (fullscreen_target_) {
        QCoreApplication::instance()->removeEventFilter(this);
        delete fullscreen_target_;
        fullscreen_target_ = nullptr;
    }
}

// ── Actions ──────────────────────────────────────────────────────────────────

void VideoPlayerWidget::play_preset(int index) {
    if (index < 0 || index >= channels_.size())
        return;
    // A pick supersedes every deferred open (a play_url() waiting out a
    // release, a reconnect's re-resolve, a hard reload's reopen).
    ++switch_token_;
    // A deliberate choice starts the reconnect budget over — play_url() no
    // longer does it, because play_url() is also the recovery path.
    reconnect_attempts_ = 0;
    const auto& ch = channels_[index];
#ifdef HAS_QT_WEBENGINE
    // Spotify presets ride the iframe path regardless of the GL/WEB engine
    // toggle — there is no GL pipeline for Spotify (no public stream URL,
    // DRM'd audio). The toggle only chooses between yt-dlp+QPainter and the
    // YouTube iframe for *YouTube* URLs.
    if (auto [type, id] = spotify_resource(ch.url); !type.isEmpty()) {
        play_spotify_embed(type, id, ch.name, ch.url);
        return;
    }
    if (use_web_engine_) {
        play_web(ch.url, ch.name);
        return;
    }
#endif
    play_url(ch.url, ch.name);
}

void VideoPlayerWidget::set_channel_title(const QString& channel) {
    // the ▾ says the title is the channel picker
    set_title(QStringLiteral("LIVE TV — ") + channel.toUpper() + QStringLiteral("  ▾"));
    if (QLabel* t = title_label())
        t->setCursor(Qt::PointingHandCursor);
}

void VideoPlayerWidget::rebuild_channel_menu() {
    channel_menu_->clear();
    // url_before_error_: a stream that errored cleared current_url_ but is
    // still the channel on screen.
    const QString on_air = current_url_.isEmpty() ? url_before_error_ : current_url_;
    for (int i = 0; i < channels_.size(); ++i) {
        const auto& ch = channels_[i];
        QPixmap dot(10, 10);
        dot.fill(Qt::transparent);
        {
            QPainter p(&dot);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(ch.color));
            p.drawEllipse(1, 1, 8, 8);
        }
        // Marked in the text, not with setCheckable(): with an icon present the
        // style draws no check mark at all (seen live), so it read as unmarked.
        const bool current = !on_air.isEmpty() && ch.url == on_air;
        QAction* a = channel_menu_->addAction(QIcon(dot), current ? ch.name + QStringLiteral("  ✓") : ch.name);
        if (current) {
            QFont f = a->font();
            f.setBold(true);
            a->setFont(f);
        }
        connect(a, &QAction::triggered, this, [this, i]() { switch_channel(i); });
    }
    if (!channels_.isEmpty())
        channel_menu_->addSeparator();
    connect(channel_menu_->addAction(QStringLiteral("All channels / custom URL…")), &QAction::triggered, this,
            &VideoPlayerWidget::stop_playback);
}

void VideoPlayerWidget::switch_channel(int index) {
    if (index < 0 || index >= channels_.size())
        return;
#ifdef HAS_QT_WEBENGINE
    // An iframe does not freeze silently the way the native pipeline can, so
    // re-picking the WEB channel on screen keeps it rather than blanking a
    // healthy stream for a 2-3 s re-resolve.
    if (stack_->currentIndex() == 2 && !current_url_.isEmpty() && channels_[index].url == current_url_)
        return;
#endif
    // Exactly BACK + a pick from the list, minus the list: re-picking the
    // channel on screen restarts it, as that always did — a live stream can
    // die without any signal and leave a frozen frame still reporting
    // PlayingState, so "already playing" cannot be trusted. teardown_playback()
    // releases the native source; play_url() waits for that release itself,
    // so this needs no wait of its own (and BACK + pick gets the same safety).
    teardown_playback();
    controls_->show();
    now_playing_->setText(QString(QChar(0x25B6)) + " " + channels_[index].name + QStringLiteral(" (switching…)"));
    set_channel_title(channels_[index].name);
    play_preset(index);
}

void VideoPlayerWidget::play_custom_url() {
    QString url = url_input_->text().trimmed();
    if (url.isEmpty())
        return;
    reconnect_attempts_ = 0; // deliberate choice — see play_preset()
    ++switch_token_;         // and it supersedes deferred opens, likewise
    if (!url.startsWith("http://") && !url.startsWith("https://"))
        url.prepend("https://");

#ifdef HAS_QT_WEBENGINE
    // Spotify URLs (show / episode / playlist / track / album) bypass GL
    // entirely — there is no public stream we can hand to QMediaPlayer, only
    // the official embed iframe. Detect first so it wins regardless of the
    // GL/WEB toggle.
    if (auto [type, id] = spotify_resource(url); !type.isEmpty()) {
        // Title format mirrors the YouTube "Custom: <id>" pattern so the
        // status bar stays consistent across custom-URL embed kinds.
        play_spotify_embed(type, id, QStringLiteral("Spotify %1: %2").arg(type, id), url);
        return;
    }
    // For YouTube URLs, extract the video ID and embed via WebEngine iframe.
    // This avoids the GL render-loop flashing and works for any public video.
    if (use_web_engine_ && is_youtube_url(url)) {
        const QString vid = extract_youtube_id(url);
        if (!vid.isEmpty()) {
            play_web(url, "Custom: " + vid);
            return;
        }
    }
#endif
    play_url(url, "Custom Stream");
}

void VideoPlayerWidget::play_url(const QString& url, const QString& title) {
#ifdef HAS_QT_MULTIMEDIA
    // BACK inside a switch's release, then a pick from the list, lands here
    // while the old demuxer is still letting go. Opening now is the double-
    // open that wedges the backend; try again once the release has had its
    // 250 ms. A teardown in between (another BACK) cancels the retry.
    if (releases_pending_ > 0) {
        // Own the stream for the wait: PLAY reads "still opening", a refresh
        // tick stays out, the channel menu checks it. Teardown clears both.
        current_url_ = url;
        current_title_ = title;
        play_in_progress_ = true;
        QTimer::singleShot(260, this, [this, url, title, gen = switch_token_]() {
            if (gen == switch_token_)
                play_url(url, title);
        });
        return;
    }
#endif
    // A new selection retires any recovery pending from the previous stream,
    // and re-arms the one-shot fallback to the embedded player.
    url_before_error_.clear();
    errored_source_.clear();
    web_fallback_done_ = false;
    if (stall_timer_)
        stall_timer_->stop();
    // NOT reconnect_attempts_ = 0 — this is also the recovery path, and
    // refunding the budget here would let a dead stream re-resolve forever.
    // User-initiated entry points (a preset, a typed URL, the PLAY button)
    // reset it themselves.
    current_url_ = url;
    current_title_ = title;
    play_in_progress_ = true; // held until PlayingState or error/stop
    now_playing_->setText(QString(QChar(0x25B6)) + " " + title);
    set_channel_title(title);

#ifdef HAS_QT_MULTIMEDIA
    // Sticky flag — read by on_ytdlp_finished() to decide whether to route
    // the resolved URL through the local trimming proxy (live, needed to
    // avoid Qt 6.8.3's broken sliding-window HLS demuxer) or play_direct()
    // (VOD, fine through Qt's normal path).
    current_is_live_ = is_youtube_live_url(url);

    // No multimedia backend loaded (its plugin missing, or Qt's stock one on
    // Windows N without Media Foundation): the native path could resolve and
    // buffer but never decode a frame. YouTube still has the embedded
    // player where this build has one (it needs no QMediaPlayer); anything
    // else is told why, instead of reconnecting.
    if (!player_->isAvailable()) {
#    ifdef HAS_QT_WEBENGINE
        if (is_youtube_url(url)) {
            LOG_INFO("VideoPlayer", "no multimedia backend — playing in the embedded player");
            play_in_progress_ = false;
            play_web(url, title);
            return;
        }
#    endif
        stack_->setCurrentIndex(1);
        show_native_video_unavailable();
        return;
    }

    if (is_youtube_url(url)) {
        resolve_youtube_and_play(url, title);
    } else {
        play_direct(url);
    }
#else
    QDesktopServices::openUrl(QUrl(url));
    // No player to signal PlayingState — clear immediately so refresh_data()
    // doesn't stay blocked after the one-shot openUrl() call.
    play_in_progress_ = false;
#endif
}

void VideoPlayerWidget::refresh_data() {
    if (current_url_.isEmpty())
        return;
    // play_in_progress_: set from first play_url() call until the player
    // reaches PlayingState (or errors). The multimedia engine takes time to
    // open a stream; re-entering play_url() before the pipeline is stable
    // would call setSource() on a mid-transition player.
    if (play_in_progress_)
        return;
#ifdef HAS_QT_MULTIMEDIA
    // The only thing that reaches here is the tile's REFRESH button, which is
    // as deliberate as picking a channel — so it restarts the reconnect budget
    // rather than being blocked by it. Gating on the budget instead would make
    // REFRESH do nothing at all after five failures: the same "press it and
    // nothing happens" this change exists to remove.
    reconnect_attempts_ = 0;
#endif
#ifdef HAS_QT_WEBENGINE
    // Spotify embeds keep playing in the iframe; refresh is a no-op there.
    // Routing through play_url() would hand a Spotify URL to yt-dlp and
    // surface a confusing "yt-dlp error" status, so short-circuit here.
    if (web_is_spotify_)
        return;
    // The WEB engine plays YouTube in an iframe; play_url() is the native
    // pipeline and would switch engines behind the user's choice.
    if (use_web_engine_ && stack_->currentIndex() == 2 && is_youtube_url(current_url_)) {
        play_web(current_url_, current_title_);
        return;
    }
#endif
#ifdef HAS_QT_MULTIMEDIA
    // Live streams play continuously — nothing to refresh while playing.
    if (player_ && player_->playbackState() == QMediaPlayer::PlayingState)
        return;
#endif
    play_url(current_url_, current_title_.isEmpty() ? "Custom Stream" : current_title_);
}

QString VideoPlayerWidget::resolve_ytdlp_program() const {
    return finterm::services::video::ytdlp_program();
}

void VideoPlayerWidget::resolve_youtube_and_play(const QString& youtube_url, const QString& title) {
    Q_UNUSED(title)
    set_loading(true);
    controls_->show();
    stack_->setCurrentIndex(1);

    const QString ytdlp_program = resolve_ytdlp_program();
    if (ytdlp_program.isEmpty()) {
        set_loading(false);
        status_label_->setText(finterm::services::video::ytdlp_missing_message());
        status_label_->show();
        LOG_ERROR("VideoPlayer", "yt-dlp not found (app directory, Python environment, PATH)");
        return;
    }

    // Tag the process with the requested URL so the finished callback can detect
    // if the user stopped or switched channels before yt-dlp returned.
    kill_resolve(); // a new request supersedes any resolve still running
    auto* proc = new QProcess(this);
    resolve_proc_ = proc; // QPointer: nulls itself when the finished proc is deleted
    proc->setProperty("requested_url", youtube_url);
    connect(proc, &QProcess::finished, this, &VideoPlayerWidget::on_ytdlp_finished);
    connect(proc, &QProcess::finished, proc, &QProcess::deleteLater);
    connect(proc, &QProcess::errorOccurred, this, &VideoPlayerWidget::on_ytdlp_error);

    // Force HLS (m3u8_native) protocol — critical for memory safety.
    //
    // HLS rolling-window buffering keeps only 3-10 segments (a few MB) resident
    // regardless of resolution, so we can target the user's chosen ceiling
    // without the DASH-style OOM that bestvideo+bestaudio formats triggered.
    //
    // Format chain: ceiling HLS → (one explicit step-down HLS if the ceiling
    // is above 720, e.g. 1080→720) → any HLS → ceiling-capped best → best.
    // YouTube live formats: 91(144p) 92(240p) 93(360p) 94(480p) 95(720p) 96(1080p).
    // --js-runtimes node: yt-dlp 2025+ needs a JS runtime for YouTube extraction.
    const int ceiling = max_height_;
    QString fmt = QString("best[protocol=m3u8_native][height<=%1]").arg(ceiling);
    // Only add the explicit step-down term when it would be lower than the
    // ceiling — otherwise it'd be a duplicate of the first term and yt-dlp
    // would burn parse cycles retrying the same filter.
    if (ceiling > 720)
        fmt += QStringLiteral("/best[protocol=m3u8_native][height<=720]");
    fmt += QString("/best[protocol=m3u8_native]/best[height<=%1]/best").arg(ceiling);
    proc->start(ytdlp_program, finterm::services::video::ytdlp_resolve_args(fmt, youtube_url));
}

// yt-dlp's stderr opens with boilerplate — a version-age nag, an update hint,
// a JS-runtime notice — and the ACTUAL failure is underneath it. Showing the
// first 120 characters therefore showed the user
// "yt-dlp error: WARNING: Your yt-dlp version (2026.03.17) is older than 90
// days!", which names a real annoyance and hides the real error.
QString VideoPlayerWidget::ytdlp_real_error(const QByteArray& stderr_bytes) {
    return finterm::services::video::ytdlp_error(stderr_bytes);
}

void VideoPlayerWidget::on_ytdlp_finished(int exit_code, QProcess::ExitStatus /*status*/) {
    auto* proc = qobject_cast<QProcess*>(sender());
    if (!proc)
        return;

    // Discard if the user stopped or switched channels before yt-dlp returned.
    const QString requested = proc->property("requested_url").toString();
    if (requested != current_url_) {
        // NOT play_in_progress_ = false: the flag now belongs to whatever
        // replaced this request (a switch's resolve, or nothing after BACK,
        // which already cleared it). Clearing it here re-opened the door to
        // a second play_url() while the new channel was still resolving.
        return;
    }

    if (exit_code != 0) {
        const QString err = ytdlp_real_error(proc->readAllStandardError());
        play_in_progress_ = false;
        // Remember what failed. current_url_ has to go so refresh_data() stops
        // retrying, but PLAY re-resolves from one of the two — and clearing
        // both is what made PLAY do nothing at all after a yt-dlp failure.
        url_before_error_ = current_url_;
        current_url_.clear(); // stop refresh_data() from retrying
        set_loading(false);
        // One short line (the label is one line high): the error; its tooltip
        // the whole error and where yt-dlp is updated.
        const QString why = err.isEmpty() ? QStringLiteral("yt-dlp failed") : err;
        // (Not for "not live yet": an update doesn't change that.)
        const QString hint =
            finterm::services::video::ytdlp_not_live(why) ? QString() : finterm::services::video::ytdlp_update_hint();
        // The cue whenever the tooltip has more than the line shows.
        status_label_->setText(hint.isEmpty() && why.size() <= 90
                                   ? QStringLiteral("yt-dlp: ") + why
                                   : QStringLiteral("(hover for more) yt-dlp: ") + why.left(72));
        status_label_->setToolTip(hint.isEmpty() ? why : why + QStringLiteral("\n\n") + hint);
        status_label_->show();
        LOG_ERROR("VideoPlayer", "yt-dlp failed: " + err.left(250));
        return;
    }

    // yt-dlp may return two lines when bestvideo+bestaudio are separate tracks
    // Qt Multimedia can only handle one URL, so take the first (video) line
    const QString output = proc->readAllStandardOutput().trimmed();
    const QString stream_url = output.split('\n').first().trimmed();

    if (stream_url.isEmpty()) {
        // Same contract as the two failure paths above: release the guard so
        // REFRESH works again, and keep the URL so PLAY can retry.
        play_in_progress_ = false;
        url_before_error_ = current_url_;
        set_loading(false);
        status_label_->setText("Could not extract stream URL.");
        status_label_->show();
        return;
    }

    // Live HLS goes through the local trimming proxy — Qt 6.8.3's in-process
    // HLS demuxer stalls on YouTube's 3.5 MB DVR playlists. The proxy hands
    // it a 7 KB trimmed playlist instead. VOD HLS plays fine via Qt's normal
    // path so we skip the proxy for those.
    if (current_is_live_)
        play_via_proxy(stream_url);
    else
        play_direct(stream_url);
}

void VideoPlayerWidget::on_ytdlp_error(QProcess::ProcessError /*error*/) {
    auto* proc = qobject_cast<QProcess*>(sender());
    if (!proc)
        return;

    // Discard if the user stopped or switched channels before yt-dlp failed.
    const QString requested = proc->property("requested_url").toString();
    if (requested != current_url_) {
        proc->deleteLater(); // flag untouched — see on_ytdlp_finished()
        return;
    }

    const QString err = proc->errorString();
    play_in_progress_ = false;
    url_before_error_ = current_url_; // so PLAY can try again — see on_ytdlp_finished
    current_url_.clear();             // stop refresh_data() from retrying indefinitely
    set_loading(false);
    status_label_->setText("Failed to start yt-dlp: " + (err.isEmpty() ? QString("Unknown error") : err.left(90)));
    status_label_->show();
    LOG_ERROR("VideoPlayer", "yt-dlp process error: " + err);
    proc->deleteLater();
}

void VideoPlayerWidget::play_direct(const QString& stream_url) {
#ifdef HAS_QT_MULTIMEDIA
    // If a prior live playback left the local relay proxy around (e.g.
    // user switched from a live preset to a VOD URL), tear it down before
    // attaching the player to a new source.
    stop_hls_proxy();
    set_loading(false);
    status_label_->hide();
    controls_->show();
    stack_->setCurrentIndex(1);
    // Re-pin to the CURRENT system-default sink before every fresh stream.
    // QMediaDevices::audioOutputsChanged does NOT fire on a pure default-sink
    // swap (both devices still present), so a stream started after the user
    // switched the default (e.g. to a headset) would otherwise inherit the
    // stale device captured at construction and play on the old sink. Rebuild
    // the picker too so its "System default · …" label tracks the swap.
    populate_audio_devices();
    refresh_audio_output();
    player_->setSource(QUrl(stream_url));
    set_playback_intent(true);
    player_->play();
#else
    Q_UNUSED(stream_url)
#endif
}

// Play a live HLS stream through a local trimming proxy. The proxy
// fetches the YouTube DVR playlist (3.5 MB / 2800 segments), keeps just
// the last 6 segments, and serves the resulting 7 KB playlist over
// loopback HTTP. QMediaPlayer uses its existing libavformat HLS demuxer
// — but now on a tiny playlist that refreshes in milliseconds instead
// of seconds. The actual segment downloads still go direct from
// QMediaPlayer to YouTube's CDN (segment URLs are unchanged in the
// trimmed playlist), so no video bytes flow through us.
//
// This is the root-cause fix: Qt's HLS demuxer was choking on the
// 14-second-per-refresh upstream playlist, not on the segments. Now
// it refreshes a 7 KB playlist from RAM in microseconds and stays
// ahead of the live edge with bandwidth to spare.
void VideoPlayerWidget::play_via_proxy(const QString& hls_url) {
#ifdef HAS_QT_MULTIMEDIA
    // Stop the player and any prior proxy FIRST so QMediaPlayer releases
    // its hold on the old source before we hook up a new one.
    player_->stop();
    stop_hls_proxy();

    hls_proxy_ = new finterm::services::video::LiveHlsProxy(this);

    // Wait for the proxy's first successful fetch before pointing
    // QMediaPlayer at it. Otherwise QMediaPlayer's first GET hits a
    // 503 "not ready yet" and Qt's HLS demuxer typically gives up
    // immediately rather than retrying.
    connect(hls_proxy_, &finterm::services::video::LiveHlsProxy::ready, this, [this]() {
        if (!hls_proxy_)
            return; // user stopped between fetch start and ready
        status_label_->hide();
        controls_->show();
        stack_->setCurrentIndex(1);
        populate_audio_devices(); // refresh the picker (see play_direct)
        refresh_audio_output();   // re-pin to the current default sink
        player_->setSource(hls_proxy_->local_url());
        set_playback_intent(true);
        player_->play();
    });
    // The relay asks for a new playback session before the current one's
    // segments go 403. Answer with a fresh yt-dlp resolve and hand the URL
    // back — the player keeps reading the same local URL throughout, so this
    // is invisible: no source reset, no stop, no re-buffer.
    connect(hls_proxy_, &finterm::services::video::LiveHlsProxy::refresh_upstream_requested, this,
            &VideoPlayerWidget::refresh_live_session);
    connect(hls_proxy_, &finterm::services::video::LiveHlsProxy::upstream_error, this, [this](const QString& msg) {
        set_loading(false);
        status_label_->setText("Live stream relay failed: " + msg.left(200));
        status_label_->show();
        play_in_progress_ = false;
    });

    if (!hls_proxy_->start(QUrl(hls_url))) {
        const QString err = hls_proxy_->last_error();
        stop_hls_proxy();
        set_loading(false);
        status_label_->setText("Could not start local relay: " + err.left(200));
        status_label_->show();
        play_in_progress_ = false;
        LOG_ERROR("VideoPlayer", "LiveHlsProxy::start failed: " + err);
        return;
    }

    set_loading(false);
    status_label_->setText("Starting live relay…");
    status_label_->show();
    controls_->show();
    stack_->setCurrentIndex(1);
#else
    Q_UNUSED(hls_url)
#endif
}

// Re-resolve the live stream and hand the new upstream to the running relay.
//
// This is what keeps a live stream playing. A YouTube playback session serves
// its segments for roughly 25-50 seconds and then 403s for good, while its
// manifest carries on answering 200 — so without this the relay serves a
// playlist of dead URLs, the picture freezes, and the only recovery is the
// watchdog tearing the player down and building it again. That recovery works
// (which is why the stream came back) but it is a visible stop every minute.
// Rotating the session underneath a stable local URL is the version the
// viewer never sees.
void VideoPlayerWidget::refresh_live_session() {
#ifdef HAS_QT_MULTIMEDIA
    if (!hls_proxy_ || current_url_.isEmpty() || !current_is_live_)
        return;
    if (session_refresh_proc_)
        return; // one resolve in flight is enough
    const QString program = resolve_ytdlp_program();
    if (program.isEmpty())
        return;

    auto* proc = new QProcess(this);
    session_refresh_proc_ = proc;
    proc->setProperty("requested_url", current_url_);
    // Bound it. A resolve that never returns (no network, wedged JS runtime)
    // would leave session_refresh_proc_ set forever, and every later request
    // to rotate the session would be dropped — rotation silently off, and the
    // viewer back to a visible stop every forty seconds.
    QTimer::singleShot(kSessionResolveTimeoutMs, proc, [proc]() {
        if (proc->state() != QProcess::NotRunning) {
            LOG_WARN("VideoPlayer", "live session refresh timed out — killing yt-dlp");
            proc->kill();
        }
    });
    connect(proc, &QProcess::finished, this, [this, proc](int code, QProcess::ExitStatus) {
        proc->deleteLater();
        if (session_refresh_proc_ == proc)
            session_refresh_proc_ = nullptr;
        // The user moved on while we were resolving.
        if (!hls_proxy_ || proc->property("requested_url").toString() != current_url_)
            return;
        if (code != 0) {
            // Not fatal: the current session still has a few seconds, and the
            // next tick asks again. The watchdog is the backstop.
            LOG_WARN("VideoPlayer",
                     "live session refresh failed: " + ytdlp_real_error(proc->readAllStandardError()).left(200));
            return;
        }
        const QString url = QString::fromUtf8(proc->readAllStandardOutput()).trimmed().split('\n').value(0).trimmed();
        if (url.isEmpty())
            return;
        hls_proxy_->set_upstream(QUrl(url));
    });
    connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError) {
        if (session_refresh_proc_ == proc)
            session_refresh_proc_ = nullptr;
        proc->deleteLater();
    });

    // Same format chain as the first resolve, so the rotation cannot land on a
    // different rendition mid-stream.
    const int ceiling = max_height_;
    QString fmt = QString("best[protocol=m3u8_native][height<=%1]").arg(ceiling);
    if (ceiling > 720)
        fmt += QStringLiteral("/best[protocol=m3u8_native][height<=720]");
    fmt += QString("/best[protocol=m3u8_native]/best[height<=%1]/best").arg(ceiling);
    proc->start(program, finterm::services::video::ytdlp_resolve_args(fmt, current_url_));
#endif
}

void VideoPlayerWidget::stop_hls_proxy() {
#ifdef HAS_QT_MULTIMEDIA
    if (session_refresh_proc_) {
        // A resolve for the stream being torn down must not come back and
        // point the next stream's relay at the old channel.
        disconnect(session_refresh_proc_, nullptr, this, nullptr);
        session_refresh_proc_->kill();
        session_refresh_proc_->deleteLater();
        session_refresh_proc_ = nullptr;
    }
    if (!hls_proxy_)
        return;
    // Disconnect signals before delete so the late-arriving `ready` /
    // `upstream_error` from an in-flight upstream fetch doesn't touch a
    // widget mid-teardown.
    disconnect(hls_proxy_, nullptr, this, nullptr);
    hls_proxy_->stop();
    hls_proxy_->deleteLater();
    hls_proxy_ = nullptr;
#endif
}

// ── Fullscreen ───────────────────────────────────────────────────────────────
//
// Entry points:
//   • FULLSCREEN button on the controls bar (both engines)
//   • Double-click on the GL video surface
//   • YouTube iframe's own ⛶ button (WEB engine, via
//     QWebEnginePage::fullScreenRequested)
//
// Exit points:
//   • FULLSCREEN button again
//   • Esc (handled by the qApp event filter we install only while
//     fullscreen is active)
//   • YouTube iframe's exit-fullscreen (WEB only, same signal as entry)
//   • stop_playback() — exits fullscreen first so the surface is back
//     inside the tile before we hide the controls bar
//
// We reparent the *surface* (VideoRenderWidget or QWebEngineView) to
// top-level, not the whole VideoPlayerWidget. The media stack
// (QMediaPlayer, QVideoSink, QWebEnginePage) is unchanged, so playback
// continues without a source reset.

void VideoPlayerWidget::toggle_fullscreen() {
    if (fullscreen_target_)
        exit_fullscreen();
    else
        enter_fullscreen();
}

void VideoPlayerWidget::enter_fullscreen() {
    if (fullscreen_target_)
        return;
    QWidget* target = nullptr;
#ifdef HAS_QT_WEBENGINE
    if (stack_->currentIndex() == 2 && web_view_) {
        target = web_view_;
    } else
#endif
#ifdef HAS_QT_MULTIMEDIA
        if (stack_->currentIndex() == 1 && video_widget_) {
        target = video_widget_;
    }
#endif
    if (!target)
        return;

    fullscreen_target_ = target;
    // setParent(nullptr) reparents out of the layout and implicitly
    // makes the widget a top-level window. setWindowTitle gives it a
    // sensible window-list entry in case the compositor shows one.
    target->setParent(nullptr);
    target->setWindowTitle(current_title_.isEmpty() ? QStringLiteral("finterm — Video") : current_title_);
    target->showFullScreen();
    target->setFocus();
    // App-wide filter so Esc fires no matter which descendant of
    // target_ owns focus — QWebEngineView routes keys to its
    // RenderWidgetHostViewQtDelegateWidget child, which doesn't
    // forward to filters installed on the QWebEngineView itself.
    QCoreApplication::instance()->installEventFilter(this);
    // We intentionally don't flip the FULLSCREEN button text to
    // something like "EXIT FULL" — once the surface fills the screen
    // it covers the controls bar entirely, so a state-toggle label
    // would never be visible to the user. Esc is the documented exit.
}

void VideoPlayerWidget::exit_fullscreen() {
    if (!fullscreen_target_)
        return;
    QCoreApplication::instance()->removeEventFilter(this);
    QWidget* target = fullscreen_target_;
    fullscreen_target_ = nullptr;
    fullscreen_via_web_request_ = false;

#ifdef HAS_QT_WEBENGINE
    if (target == web_view_) {
        // Re-insert at the same stack slot (page 2). insertWidget
        // reparents internally; explicit setParent is redundant.
        stack_->insertWidget(2, web_view_);
        stack_->setCurrentIndex(2);
        web_view_->showNormal();
        return;
    }
#endif
#ifdef HAS_QT_MULTIMEDIA
    if (target == video_widget_) {
        // video_widget_ was the first child of player_page_'s
        // QVBoxLayout (status_label_ is the second). Insert at 0 with
        // stretch 1 to match build_player_view(). player_page_ is
        // unconditionally created in build_player_view() so we don't
        // null-check it here.
        if (auto* vl = qobject_cast<QVBoxLayout*>(player_page_->layout()))
            vl->insertWidget(0, video_widget_, 1);
        stack_->setCurrentIndex(1);
        video_widget_->showNormal();
    }
#endif
}

bool VideoPlayerWidget::eventFilter(QObject* obj, QEvent* event) {
#ifdef HAS_QT_MULTIMEDIA
    // Rebuild the device list the instant the user opens the picker, so a
    // headset / Bluetooth sink connected since construction is listed even when
    // QMediaDevices::audioOutputsChanged never fired (it misses pure default-
    // sink swaps, and is flaky on some PipeWire setups). Signal-blocked inside,
    // so it only refreshes the list — it doesn't re-route or clobber the pick.
    if (obj == audio_device_combo_ && event->type() == QEvent::MouseButtonPress)
        populate_audio_devices();
    // A closed combo box steps to the next item on a wheel notch, and here the
    // next item is another sound device: scrolling the dashboard with the
    // pointer passing over this 20-pixel picker silently pinned the stream to
    // an HDMI output with nothing on it (2026-11-16 — picture, no sound, on
    // every channel, because the pick is kept). A device is chosen from the
    // open list, never by rolling past the closed one.
    if (obj == audio_device_combo_ && event->type() == QEvent::Wheel) {
        event->ignore();
        return true;
    }
    // Nor by the keyboard with the list closed: an arrow, Home/End or a letter
    // would step the device the same way. Space, F4 and Alt+Down still open
    // the list, so the picker stays reachable without a mouse.
    if (obj == audio_device_combo_ && event->type() == QEvent::KeyPress) {
        const auto* ke = static_cast<QKeyEvent*>(event);
        const bool opens = ke->key() == Qt::Key_Space || ke->key() == Qt::Key_F4 ||
                           (ke->key() == Qt::Key_Down && (ke->modifiers() & Qt::AltModifier));
        if (!opens && ke->key() != Qt::Key_Tab && ke->key() != Qt::Key_Backtab)
            return true;
    }
#endif
    // The title is the channel picker while a channel is on (not on the list).
    // It is also the tile's drag handle: open only for a CLICK — press and
    // release in the same place — never at the end of a drag.
    if (obj == title_label() &&
        (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease)) {
        auto* me = static_cast<QMouseEvent*>(event);
        if (me->button() == Qt::LeftButton) {
            if (event->type() == QEvent::MouseButtonPress) {
                title_press_ = me->globalPosition().toPoint();
            } else if (controls_ && controls_->isVisible() && !title_press_.isNull() &&
                       (me->globalPosition().toPoint() - title_press_).manhattanLength() <
                           QApplication::startDragDistance()) {
                title_press_ = {};
                channel_menu_->popup(title_label()->mapToGlobal(QPoint(0, title_label()->height() + 2)));
                return true;
            }
        }
    }
    if (fullscreen_target_ && event->type() == QEvent::KeyPress) {
        auto* ke = static_cast<QKeyEvent*>(event);
        if (ke->key() == Qt::Key_Escape) {
            // If WEB fullscreen was started by the iframe's own
            // requestFullscreen(), let Chromium handle Esc — it'll
            // emit fullScreenRequested(toggleOn=false) which routes
            // back through our signal handler and calls exit_fullscreen
            // cleanly. Intercepting here would leave the page stuck in
            // HTML5 fullscreen state with the view reparented out.
            if (fullscreen_via_web_request_)
                return false;
            exit_fullscreen();
            return true;
        }
    }
    return BaseWidget::eventFilter(obj, event);
}

void VideoPlayerWidget::stop_playback() {
    teardown_playback();
    controls_->hide();
    stack_->setCurrentIndex(0);
    set_title("LIVE TV / STREAMS");
    if (QLabel* t = title_label())
        t->unsetCursor(); // back to the tile's inherited (drag) cursor: nothing to switch from the list
}

void VideoPlayerWidget::kill_resolve() {
    if (QProcess* proc = resolve_proc_.data()) {
        resolve_proc_.clear();
        proc->disconnect(this);
        // Delete once it has actually exited: deleting a still-running
        // QProcess blocks the GUI thread in waitForFinished(). (yt-dlp's
        // node child is not killed with it; it exits on its own.)
        if (proc->state() == QProcess::NotRunning) {
            proc->deleteLater(); // never started / already reaped: no finished() coming
        } else {
            connect(proc, &QProcess::finished, proc, &QObject::deleteLater);
            proc->kill();
        }
    }
}

void VideoPlayerWidget::teardown_playback() {
    ++switch_token_; // cancels a pending switch_channel() / re_resolve_source() open
    // Kill the yt-dlp resolve in flight. Its reply is matched to the request
    // by URL, which cannot tell two requests for the same channel apart: left
    // running, a re-pick of that channel got two replies and opened it twice
    // (the double-open that wedges the FFmpeg backend), and a fast flip through
    // channels left one yt-dlp + node extraction running per channel.
    kill_resolve();
    url_before_error_.clear();
    errored_source_.clear();
    // Leaving the channel must not leave a reconnect armed against the stream
    // the user just walked away from.
    if (stall_timer_)
        stall_timer_->stop();
    set_playback_intent(false);
    reconnect_attempts_ = 0;
    // Bring the surface back into the tile before tearing playback
    // down — otherwise the user gets a momentarily-visible fullscreen
    // window with a stopped (black) frame.
    if (fullscreen_target_)
        exit_fullscreen();

    // Clear current_url_ FIRST so any in-flight yt-dlp resolver (web ID lookup
    // or HLS extraction) sees the mismatch in its finished callback and bails
    // out before it can re-show the player after the user clicked BACK.
    current_url_.clear();
    current_title_.clear();
    play_in_progress_ = false;
#ifdef HAS_QT_MULTIMEDIA
    // A hard_reload_source() waiting for NoMedia would otherwise reopen the
    // stream being left: its backstop only checks pending_reload_src_.
    pending_reload_src_.clear();
#endif

#ifdef HAS_QT_WEBENGINE
    stop_web();
    // stop_web() cleared web_is_spotify_; restore the native-pipeline controls
    // to match the currently selected engine so the next GL playback gets them
    // back (Spotify-mode hides them because the embed owns its own transport).
    sync_web_mode_controls();
#endif
#ifdef HAS_QT_MULTIMEDIA
    // Anything the teardown raises belongs to the stream the user just left.
    // Without the latch, an error here reaches auto_reconnect() while the
    // player still holds the relay URL and the budget has just been reset —
    // and BACK would put the stream back on top of the channel list.
    suppress_recovery_briefly();
    player_->stop();
    // Release the source, counted, so the next open — a switch's, or a pick
    // right after BACK — waits for the backend to let go (play_url()).
    // Leaving a stopped player holding its source let a fast pick open on top
    // of a demuxer still tearing down.
    if (player_->source().isValid() || hls_proxy_)
        release_source_then([] {});
    // Tear down the relay proxy AFTER player_->stop() so QMediaPlayer is
    // no longer pulling from it when we close the listening socket.
    stop_hls_proxy();
    current_is_live_ = false;
    if (video_widget_)
        video_widget_->clear_frame();
#endif
    set_loading(false);
    status_label_->hide();
}

void VideoPlayerWidget::on_player_error() {
#ifdef HAS_QT_MULTIMEDIA
    if (recovery_suppressed()) {
        // Raised by our own teardown — the stream is already going away, and
        // the label would announce a failure the user did not have.
        //
        // play_in_progress_ is deliberately NOT cleared: re_resolve_source()
        // holds it across the 250 ms teardown gap precisely so a refresh tick
        // cannot open a second source on a half-torn-down player, and this
        // error lands inside that gap. It is cleared when playback starts or
        // when the reload gives up.
        LOG_INFO("VideoPlayer", "Player error during teardown (ignored): " + player_->errorString().left(120));
        return;
    }
    const QString err = player_->errorString();
    play_in_progress_ = false;
    url_before_error_ = current_url_; // restored if the user recovers the stream
    errored_source_ = player_->source();
    current_url_.clear(); // stops refresh_data() from retrying
    // Stop the render loop — without this, frameSwapped keeps firing 60fps
    // rendering the last frozen frame behind the error label indefinitely.
    if (video_widget_)
        video_widget_->clear_frame();
    set_loading(false);
    status_label_->setText("Playback error: " + (err.isEmpty() ? "Unknown" : err.left(120)));
    status_label_->show();
    LOG_ERROR("VideoPlayer", "QMediaPlayer error: " + err.left(250));
    // A reported error is the one failure the app used to be told about, and
    // it still only painted a label. Put it on the same recovery ladder as a
    // silent death — the budget bounds it.
    set_playback_intent(false);
    auto_reconnect(QStringLiteral("playback error"));
#endif
}

void VideoPlayerWidget::set_loading(bool loading) {
    // An earlier failure's detail no longer applies, whatever comes next.
    status_label_->setToolTip(QString());
    if (loading) {
        status_label_->setText("Resolving stream via yt-dlp...");
        status_label_->show();
    } else {
        status_label_->hide();
    }
}

void VideoPlayerWidget::apply_styles() {
    // Channel list page
    scroll_->setStyleSheet(QString("QScrollArea { border: none; background: transparent; }"
                                   "QScrollBar:vertical { width: 5px; background: transparent; }"
                                   "QScrollBar::handle:vertical { background: %1; border-radius: 2px; }"
                                   "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }")
                               .arg(ui::colors::BORDER_MED()));

    for (int i = 0; i < channel_rows_.size() && i < channels_.size(); ++i) {
        const auto& ch = channels_[i];
        channel_rows_[i]->setStyleSheet(
            QString("QPushButton { background: %1; border: 1px solid %2; border-radius: 2px; "
                    "text-align: left; padding: 0 8px; }"
                    "QPushButton:hover { background: %3; border-color: %4; }")
                .arg(ui::colors::BG_RAISED(), ui::colors::BORDER_ACTION(), ui::colors::BG_HOVER(), ch.color));
    }
    for (auto* lbl : channel_name_labels_) {
        lbl->setStyleSheet(QString("color: %1; font-size: 10px; font-weight: bold; background: transparent;")
                               .arg(ui::colors::TEXT_PRIMARY()));
    }
    for (auto* lbl : channel_desc_labels_) {
        lbl->setStyleSheet(
            QString("color: %1; font-size: 9px; background: transparent;").arg(ui::colors::TEXT_SECONDARY()));
    }

    channel_sep_->setStyleSheet(QString("background: %1;").arg(ui::colors::BORDER_DIM()));

    custom_header_->setStyleSheet(QString("color: %1; font-size: 9px; font-weight: bold; letter-spacing: 0.5px; "
                                          "background: transparent;")
                                      .arg(ui::colors::TEXT_SECONDARY()));

    url_input_->setStyleSheet(
        QString("QLineEdit { background: %1; color: %2; border: 1px solid %3; "
                "border-radius: 2px; padding: 4px 8px; font-size: 10px; }"
                "QLineEdit:focus { border-color: %4; }")
            .arg(ui::colors::BG_BASE(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_DIM(), ui::colors::AMBER()));

    play_btn_->setStyleSheet(QString("QPushButton { background: %1; color: %2; border: none; border-radius: 2px; "
                                     "font-size: 9px; font-weight: bold; padding: 5px; }"
                                     "QPushButton:hover { background: %3; }")
                                 .arg(ui::colors::AMBER(), ui::colors::TEXT_ON_ACCENT())
                                 .arg(finterm::ui::colors::AMBER_HOVER()));

    helper_label_->setStyleSheet(
        QString("color: %1; font-size: 8px; background: transparent;").arg(ui::colors::TEXT_SECONDARY()));

#ifndef HAS_QT_MULTIMEDIA
    if (status_label_placeholder_)
        status_label_placeholder_->setStyleSheet(QString("color: %1; font-size: 12px; background: %2;")
                                                     .arg(ui::colors::TEXT_SECONDARY(), ui::colors::BG_BASE()));
#endif

    status_label_->setStyleSheet(QString("color: %1; font-size: 9px; background: %2; padding: 0 8px;")
                                     .arg(ui::colors::TEXT_SECONDARY(), ui::colors::BG_RAISED()));

    controls_->setStyleSheet(
        QString("background: %1; border-top: 1px solid %2;").arg(ui::colors::BG_RAISED(), ui::colors::BORDER_DIM()));

    now_playing_->setStyleSheet(
        QString("color: %1; font-size: 9px; font-weight: bold; background: transparent; padding: 0 6px;")
            .arg(ui::colors::AMBER()));
    tts_muted_label_->setStyleSheet(
        QString("color: %1; font-size: 9px; font-weight: bold; background: transparent; padding: 0 6px;")
            .arg(ui::colors::TEXT_SECONDARY()));
    channel_menu_->setStyleSheet(
        QString("QMenu { background: %1; color: %2; border: 1px solid %3; font-size: 10px; padding: 2px; }"
                "QMenu::item { padding: 4px 18px 4px 6px; }"
                "QMenu::item:selected { background: %4; }"
                "QMenu::separator { height: 1px; background: %3; margin: 2px 4px; }")
            .arg(ui::colors::BG_SURFACE(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_DIM(),
                 ui::colors::BG_HOVER()));

    // Three control-bar buttons (PAUSE/PLAY, FULLSCREEN, BACK) share
    // one base look — same font size, weight, padding, border, radius —
    // so they don't visually disagree on the same toolbar. Hover color
    // is the only knob we vary, and only to encode meaning:
    //   • BACK  → NEGATIVE (red): destructive, exits playback
    //   • PAUSE / FULLSCREEN → TEXT_PRIMARY: neutral, non-destructive
    const QString btn_base = QStringLiteral("QPushButton { background: %1; border: 1px solid %2; color: %3; "
                                            "font-size: 9px; font-weight: bold; padding: 0 10px; border-radius: 2px; }"
                                            "QPushButton:hover { background: %4; color: %5; }");
    if (play_pause_btn_) {
        play_pause_btn_->setStyleSheet(btn_base.arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_BRIGHT(),
                                                    ui::colors::TEXT_ACTION(), ui::colors::BG_HOVER(),
                                                    ui::colors::TEXT_PRIMARY()));
    }
    if (fullscreen_btn_) {
        fullscreen_btn_->setStyleSheet(btn_base.arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_BRIGHT(),
                                                    ui::colors::TEXT_ACTION(), ui::colors::BG_HOVER(),
                                                    ui::colors::TEXT_PRIMARY()));
    }
    stop_btn_->setStyleSheet(btn_base.arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_BRIGHT(),
                                          ui::colors::TEXT_ACTION(), ui::colors::NEGATIVE(),
                                          ui::colors::TEXT_PRIMARY()));
}

void VideoPlayerWidget::on_theme_changed() {
    apply_styles();
}

// ── Config dialog ────────────────────────────────────────────────────────────
//
// Modal editor for the channel list. Two columns (Name, URL) over a
// QTableWidget; row-level toolbar for Add / Remove / Move Up / Move Down /
// Reset. The dialog returns its changes via the standard QDialog accept/reject
// flow: on OK we persist via SettingsRepository, reload the in-memory list,
// and repopulate the channel rows. Rejection leaves channels_ untouched.

QDialog* VideoPlayerWidget::make_config_dialog(QWidget* parent) {
    auto* dlg = new QDialog(parent);
    dlg->setWindowTitle("Configure — Live TV");
    dlg->resize(560, 420);

    auto* root = new QVBoxLayout(dlg);

    auto* hint = new QLabel("Channels appear on the LIVE TV tile in the order shown. "
                            "YouTube channel /live URLs, HLS .m3u8, or any direct stream URL.",
                            dlg);
    hint->setWordWrap(true);
    root->addWidget(hint);

    // Engine selector. The choice is global to the widget; it applies to
    // both preset channels and custom URLs and persists across sessions.
#ifdef HAS_QT_WEBENGINE
    auto* engine_group = new QGroupBox("Streaming engine", dlg);
    auto* engine_h = new QHBoxLayout(engine_group);
    auto* gl_radio = new QRadioButton("GL — yt-dlp + QPainter (HLS)", engine_group);
    auto* web_radio = new QRadioButton("WEB — YouTube iframe (Chromium)", engine_group);
    gl_radio->setToolTip("Works for any public stream (default)");
    web_radio->setToolTip("Smoother for plain YouTube videos");
    (use_web_engine_ ? web_radio : gl_radio)->setChecked(true);
    engine_h->addWidget(gl_radio);
    engine_h->addWidget(web_radio);
    engine_h->addStretch();
    root->addWidget(engine_group);
#endif

    // Maximum resolution. Only affects the GL pipeline (yt-dlp -f selector);
    // the WEB iframe path picks its own resolution. Higher ceilings deliver
    // a sharper picture at the cost of CPU/GPU decode load — drop to 720p
    // or 480p on weaker hardware. The format chain falls back gracefully if
    // the source doesn't offer the chosen height.
    auto* res_group = new QGroupBox("Maximum resolution (GL pipeline)", dlg);
    auto* res_h = new QHBoxLayout(res_group);
    auto* res_combo = new QComboBox(res_group);
    res_combo->addItem("1080p — Sharper, more decode load", 1080);
    res_combo->addItem("720p — Balanced", 720);
    res_combo->addItem("480p — Lowest CPU load", 480);
    {
        const int idx = res_combo->findData(max_height_);
        res_combo->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    res_h->addWidget(res_combo);
    res_h->addStretch();
    root->addWidget(res_group);

    auto* table = new QTableWidget(0, 2, dlg);
    table->setHorizontalHeaderLabels({"Name", "URL"});
    table->verticalHeader()->setVisible(false);
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    root->addWidget(table, 1);

    auto fill_table = [table](const QVector<ChannelDef>& src) {
        table->setRowCount(src.size());
        for (int i = 0; i < src.size(); ++i) {
            table->setItem(i, 0, new QTableWidgetItem(src[i].name));
            table->setItem(i, 1, new QTableWidgetItem(src[i].url));
        }
    };
    fill_table(channels_);

    // Row controls
    auto* row_bar = new QHBoxLayout();
    auto* add_btn = new QPushButton("Add", dlg);
    auto* remove_btn = new QPushButton("Remove", dlg);
    auto* up_btn = new QPushButton(QChar(0x2191), dlg);   // ↑
    auto* down_btn = new QPushButton(QChar(0x2193), dlg); // ↓
    auto* reset_btn = new QPushButton("Reset to Defaults", dlg);
    row_bar->addWidget(add_btn);
    row_bar->addWidget(remove_btn);
    row_bar->addWidget(up_btn);
    row_bar->addWidget(down_btn);
    row_bar->addStretch();
    row_bar->addWidget(reset_btn);
    root->addLayout(row_bar);

    connect(add_btn, &QPushButton::clicked, dlg, [table]() {
        const int r = table->rowCount();
        table->insertRow(r);
        table->setItem(r, 0, new QTableWidgetItem(""));
        table->setItem(r, 1, new QTableWidgetItem(""));
        table->setCurrentCell(r, 0);
        table->editItem(table->item(r, 0));
    });

    connect(remove_btn, &QPushButton::clicked, dlg, [table]() {
        const int r = table->currentRow();
        if (r >= 0)
            table->removeRow(r);
    });

    auto move_row = [table](int delta) {
        const int r = table->currentRow();
        const int target = r + delta;
        if (r < 0 || target < 0 || target >= table->rowCount())
            return;
        // Swap the two rows item-by-item; QTableWidget has no native move.
        for (int c = 0; c < table->columnCount(); ++c) {
            QTableWidgetItem* a = table->takeItem(r, c);
            QTableWidgetItem* b = table->takeItem(target, c);
            table->setItem(r, c, b);
            table->setItem(target, c, a);
        }
        table->setCurrentCell(target, table->currentColumn());
    };
    connect(up_btn, &QPushButton::clicked, dlg, [move_row]() { move_row(-1); });
    connect(down_btn, &QPushButton::clicked, dlg, [move_row]() { move_row(+1); });

    connect(reset_btn, &QPushButton::clicked, dlg, [dlg, fill_table]() {
        const auto ok = QMessageBox::question(
            dlg, "Reset Channels", "Replace the list with the default channels?");
        if (ok == QMessageBox::Yes)
            fill_table(default_channels());
    });

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dlg);
    root->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::accepted, dlg,
            [this, dlg, table, res_combo
#ifdef HAS_QT_WEBENGINE
             ,
             web_radio
#endif
    ]() {
                // Commit any in-progress cell edit before we read the table.
                table->setCurrentCell(-1, -1);

                QVector<ChannelDef> next;
                next.reserve(table->rowCount());
                for (int i = 0; i < table->rowCount(); ++i) {
                    const auto* name_item = table->item(i, 0);
                    const auto* url_item = table->item(i, 1);
                    const QString name = name_item ? name_item->text().trimmed() : QString();
                    const QString url = url_item ? url_item->text().trimmed() : QString();
                    if (name.isEmpty() || url.isEmpty())
                        continue; // drop blank rows silently
                    next.append({name, url, {}});
                }

                save_channels(next);
                channels_ = next;
                assign_colors(channels_);
                populate_channel_rows();

#ifdef HAS_QT_WEBENGINE
                const bool want_web = web_radio->isChecked();
                if (want_web != use_web_engine_) {
                    use_web_engine_ = want_web;
                    save_engine(use_web_engine_);
                    // Native-pipeline controls (pause/play + device picker) target the
                    // GL player only; hide them when WEB takes over.
                    sync_web_mode_controls();
                }
#endif

                const int want_height = res_combo->currentData().toInt();
                if (want_height != max_height_ && (want_height == 480 || want_height == 720 || want_height == 1080)) {
                    max_height_ = want_height;
                    save_max_height(max_height_);
                    // The new ceiling applies to the next stream resolution — currently
                    // playing stream keeps its existing height. Users who want immediate
                    // effect can hit BACK and restart the channel.
                }

                apply_styles();
                dlg->accept();
            });
    connect(buttons, &QDialogButtonBox::rejected, dlg, &QDialog::reject);

    return dlg;
}

} // namespace finterm::screens::widgets
