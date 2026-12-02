// LlmService.cpp — Multi-provider LLM API client (Qt port)
// Originally translated from a C++ llm_service.cpp:
//   libcurl  → QNetworkAccessManager + QEventLoop (blocking on bg thread)
//   std::future → QtConcurrent::run + signal
//   nlohmann/json → QJsonObject/QJsonArray

#include "ai_chat/LlmService.h"

#include "ai_chat/ChatPersonas.h"
#include "ai_chat/HearthService.h"
#include "ai_chat/LlmUrl.h"
#include "ai_chat/ModelCatalog.h"
#include "ai_chat/NumberGrounding.h"
#include "ai_chat/ThinkTrace.h"
#include "core/logging/Logger.h"
#include "datahub/DataHub.h"
#include "datahub/TopicPolicy.h"
#include "mcp/McpService.h"
#include "services/app_context/AppContextService.h"
#include "storage/repositories/LlmConfigRepository.h"
#include "storage/repositories/SettingsRepository.h"

#include <QDate>
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QRegularExpression>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QVariant>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>

namespace finterm::ai_chat {

static constexpr const char* TAG = "LlmService";

// ── Evidence for number grounding ────────────────────────────────────────────
// Tool results are fetched deep inside the provider-specific loops, on the
// thread that runs the request. Each one is also what the model is allowed to
// quote, so every tool call goes through run_tool(), which records the result
// for the request in progress on this thread. A scope nests (the nested event
// loop in eventloop_request can start another request on the same thread), so
// the previous sink is restored on exit rather than cleared.
static thread_local QStringList* t_evidence_sink = nullptr;

struct EvidenceScope {
    QStringList collected;
    QStringList* prev;
    EvidenceScope() : prev(t_evidence_sink) { t_evidence_sink = &collected; }
    ~EvidenceScope() { t_evidence_sink = prev; }
    EvidenceScope(const EvidenceScope&) = delete;
    EvidenceScope& operator=(const EvidenceScope&) = delete;
};

static mcp::ToolResult run_tool(const QString& function_name, const QJsonObject& args) {
    auto tr = mcp::McpService::instance().execute_openai_function(function_name, args);
    if (t_evidence_sink)
        t_evidence_sink->append(QString::fromUtf8(QJsonDocument(tr.to_json()).toJson(QJsonDocument::Compact)));
    return tr;
}

// ============================================================================
// Content extractors (shared across non-streaming paths and tool follow-ups)
// ============================================================================

// Extract user-visible text from an OpenAI-compatible `message` object.
// Handles: plain `content` string, reasoning-only replies (`reasoning_content`),
// content-as-parts arrays (some providers echo OpenAI Responses-style parts),
// and refusal messages. Never returns the empty string when the API actually
// replied with something — the caller can rely on `isEmpty()` meaning "no reply".
static QString extract_openai_message_text(const QJsonObject& msg) {
    // Plain string content — the standard shape
    QJsonValue cv = msg["content"];
    if (cv.isString()) {
        QString s = cv.toString();
        if (!s.isEmpty())
            return s;
    } else if (cv.isArray()) {
        // Some providers (GPT-4o vision, OpenRouter multimodal echoes) return
        // content as an array of {type, text} parts. Concatenate all text parts.
        QString joined;
        for (const auto& pv : cv.toArray()) {
            QJsonObject p = pv.toObject();
            QString type = p["type"].toString();
            if (type == "text" || type == "output_text")
                joined += p["text"].toString();
        }
        if (!joined.isEmpty())
            return joined;
    }

    // `reasoning_content` (kimi-k2.x, deepseek-reasoner, grok-4 reasoning) is
    // the model's chain-of-thought, NOT its answer. It is deliberately not
    // returned here: when a reasoning model exhausts max_tokens mid-thought,
    // showing that scratch text as the reply presents half-finished guesses
    // as a finished answer. The caller reports "model returned no answer".

    // Some OpenAI-compatible providers (newer OpenAI, Groq) emit a `refusal`
    // field instead of content when the model declines. Surfacing it is better
    // than returning blank.
    QString refusal = msg["refusal"].toString();
    if (!refusal.isEmpty())
        return refusal;

    return {};
}

// Extract user-visible text from an Anthropic /v1/messages content-blocks array.
// Concatenates `text` blocks (Claude can emit several when a tool_use block sits
// between them). `thinking` blocks are never returned as the answer — empty
// means the model produced no answer, and the caller says so.
static QString extract_anthropic_content_text(const QJsonArray& content) {
    QString text;
    for (const auto& bv : content) {
        QJsonObject b = bv.toObject();
        if (b["type"].toString() == "text")
            text += b["text"].toString();
    }
    return text;
}

// Extract user-visible text from a Gemini candidate's parts array.
// Concatenates `text` parts (Gemini often splits long replies), skips
// `functionCall` parts (handled by the caller) and `thought:true` parts —
// thinking is never returned as the answer; empty means no answer.
static QString extract_gemini_parts_text(const QJsonArray& parts) {
    QString text;
    for (const auto& pv : parts) {
        QJsonObject p = pv.toObject();
        if (p.contains("functionCall") || p["thought"].toBool())
            continue;
        text += p["text"].toString();
    }
    return text;
}

// The error shown when a response carried no answer text (possibly only
// reasoning). `finish` is the provider's stop reason, if any.
static QString no_answer_error(const QString& finish) {
    const QString f = finish.toLower();
    if (f == QLatin1String("length") || f == QLatin1String("max_tokens"))
        return QStringLiteral("The model returned no answer: it hit the output limit before finishing "
                              "(stop reason: %1).")
            .arg(finish);
    return QStringLiteral("The model returned no answer%1.")
        .arg(finish.isEmpty() ? QString() : QStringLiteral(" (stop reason: %1)").arg(finish));
}

// Provider-agnostic stop reason from a raw response body.
static QString response_finish_reason(const QJsonObject& rj) {
    const QJsonArray choices = rj["choices"].toArray();
    if (!choices.isEmpty())
        return choices[0].toObject()["finish_reason"].toString();
    const QJsonArray cands = rj["candidates"].toArray();
    if (!cands.isEmpty())
        return cands[0].toObject()["finishReason"].toString();
    return rj["stop_reason"].toString();
}

// ============================================================================
// Singleton
// ============================================================================

LlmService::LlmService() = default;

LlmService& LlmService::instance() {
    static LlmService s;
    return s;
}

void LlmService::reload_config() {
    {
        QMutexLocker lock(&mutex_);
        config_loaded_ = false;
        ensure_config();
    }
    emit config_changed();
}

void LlmService::ensure_config() const {
    // Called with mutex_ held
    if (config_loaded_)
        return;

    provider_ = model_ = api_key_ = base_url_ = system_prompt_ = {};
    temperature_ = 0.7;
    // 0 = "no user override; use ModelCatalog::output_cap(provider, model)".
    // The DB still holds whatever the user picked (including the legacy
    // 2000-token default). A v15 migration resets historical 2000 values
    // to 0; users who deliberately picked 2000 will get the model default
    // — that's the right call given 2000 was never a meaningful user choice.
    max_tokens_ = 0;
    tools_enabled_ = true;
    web_search_ = SettingsRepository::instance().get(kWebSearchSetting, "false").value() == "true";

    // hearth is used only by a user who said so: its rows are not there for
    // one who has not been asked, or has disconnected it.
    const bool engine = HearthService::instance().linked();
    bool any_row = false;
    auto providers = LlmConfigRepository::instance().list_providers();
    if (providers.is_ok()) {
        any_row = !providers.value().isEmpty();
        if (!engine)
            providers.value().removeIf([](const LlmConfig& c) { return is_hearth_provider(c.provider); });
        for (const auto& c : providers.value()) {
            if (c.is_active) {
                provider_ = c.provider.toLower();
                api_key_ = c.api_key;
                base_url_ = c.base_url;
                model_ = c.model;
                tools_enabled_ = c.tools_enabled;
                break;
            }
        }
    }

    // No provider: the local engine, if the user connected it (R17); without
    // one there is none, and chat says so. If it is unreachable,
    // do_request surfaces a connection error — no silent failover to any
    // other provider (R1).
    if (provider_.isEmpty() && engine && !any_row) {
        // resolve() is deterministic and I/O-free, so it's safe to call under
        // this lock / on the GUI thread.
        const auto at = HearthService::instance().resolve();
        provider_ = "hearth";
        base_url_ = at.base_url;
        // With hearth, address the role alias and let the engine pick the
        // concrete model; otherwise a sensible default model name.
        model_ = at.is_hearth ? "primary_chat" : "llama3.1:8b";
        LOG_INFO(TAG, QString("No LLM provider configured — using local engine "
                              "at %1 (model %2)")
                          .arg(base_url_, model_));
    }

    auto gs = LlmConfigRepository::instance().get_global_settings();
    if (gs.is_ok()) {
        temperature_ = gs.value().temperature;
        max_tokens_ = gs.value().max_tokens;
        system_prompt_ = gs.value().system_prompt;
    }

    // Empty = no custom prompt: the built-in one is composed per request in
    // compose_system_prompt(), because its tool guidance depends on which
    // tools that request exposes and its date line must never be cached.

    config_loaded_ = true;
    const int resolved = resolved_max_tokens();
    const int catalog_cap = ModelCatalog::output_cap(provider_, model_);
    LOG_INFO(TAG, QString("LLM config loaded: provider=%1 model=%2 tools_enabled=%3 "
                          "max_tokens(user=%4 catalog=%5 resolved=%6)")
                      .arg(provider_, model_, tools_enabled_ ? "TRUE" : "FALSE")
                      .arg(max_tokens_)
                      .arg(catalog_cap)
                      .arg(resolved));
}

// ============================================================================
// Accessors
// ============================================================================

QString LlmService::active_provider() const {
    QMutexLocker lock(&mutex_);
    ensure_config();
    return provider_;
}

QString LlmService::active_model() const {
    QMutexLocker lock(&mutex_);
    ensure_config();
    return model_;
}

PersonaScope LlmService::scope_for_role(const QString& role, const QString& local_fallback) const {
    QString cfg_provider;
    {
        QMutexLocker lock(&mutex_);
        ensure_config();
        cfg_provider = provider_;
    }

    PersonaScope scope;
    const auto bound = LlmProfileRepository::instance().resolve_for_context(role);
    // profile_id is EMPTY when resolve_for_context fell through to its legacy
    // "active provider" fallback rather than finding a real binding. Testing
    // only model_id would treat that fallback as an explicit binding and PIN
    // the role to whatever provider happened to be default at the time — so
    // changing the default would no longer move the roles that follow it.
    // "Use default" has to mean "resolve the default at call time", which is
    // what leaving the scope empty does.
    if (!bound.profile_id.isEmpty() && !bound.model_id.isEmpty() && !bound.provider.isEmpty()) {
        // Any provider, not just the default one. hearth on loopback and a
        // cloud API are independently reachable, so a role bound elsewhere is
        // routed there rather than quietly ignored.
        scope.provider = bound.provider;
        scope.model = bound.model_id;
        scope.api_key = bound.api_key;
        scope.base_url = bound.base_url;
        return scope;
    }

    // Unbound. The fallback is a hearth role alias, so it only means anything
    // when the configured provider IS hearth; elsewhere leave everything empty
    // and let the call use the configured chat model.
    if (!local_fallback.isEmpty() && !provider_requires_api_key(cfg_provider))
        scope.model = local_fallback;
    return scope;
}

QString LlmService::active_api_key() const {
    QMutexLocker lock(&mutex_);
    ensure_config();
    return api_key_;
}

QString LlmService::active_base_url() const {
    QMutexLocker lock(&mutex_);
    ensure_config();
    return base_url_;
}

namespace {
/// The provider's versioned API root ("…/v1"), which every route hangs off —
/// chat ("/chat/completions", Anthropic "/messages") and speech
/// ("/audio/speech") alike, so a provider's default lives in ONE place. A
/// configured base wins. Empty for providers without an OpenAI-shape root
/// (Gemini's native API).
QString api_root(const QString& p, const QString& cfg_base) {
    if (is_hearth_provider(p))
        return normalize_llm_base(LlmService::stored_base(p, cfg_base)) + QStringLiteral("/v1");
    if (!cfg_base.trimmed().isEmpty())
        return normalize_llm_base(cfg_base) + QStringLiteral("/v1");
    if (p == "openai")
        return QStringLiteral("https://api.openai.com/v1");
    if (p == "anthropic")
        return QStringLiteral("https://api.anthropic.com/v1");
    if (p == "groq")
        return QStringLiteral("https://api.groq.com/openai/v1");
    if (p == "deepseek")
        return QStringLiteral("https://api.deepseek.com/v1");
    if (p == "openrouter")
        return QStringLiteral("https://openrouter.ai/api/v1");
    if (p == "minimax")
        return QStringLiteral("https://api.minimax.io/v1");
    if (p == "kimi")
        return QStringLiteral("https://api.moonshot.ai/v1");
    if (p == "xai")
        return QStringLiteral("https://api.x.ai/v1");
    return {};
}
} // namespace

// static
QString LlmService::provider_api_root(const QString& provider, const QString& base_url) {
    return api_root(provider.trimmed().toLower(), base_url);
}

// static
QString LlmService::stored_base(const QString& provider, const QString& base_url) {
    if (!is_hearth_provider(provider))
        return base_url;
    // An agent built for a disconnected hearth must fail, and say at what.
    if (!HearthService::instance().linked())
        return QStringLiteral("http://hearth-is-not-connected.invalid");
    return base_url.trimmed().isEmpty() ? HearthService::instance().engine_base_url() : base_url;
}

// static
QJsonObject LlmService::with_engine_bases(const QJsonObject& config) {
    return with_model_bases(config, &LlmService::stored_base);
}

std::optional<LlmService::SpeechEndpoint> LlmService::speech_endpoint() const {
    // The read-aloud voice, "model:id" (TtsService::set_engine_voice). Read
    // before taking mutex_: the settings store has its own locking.
    const QString pref = [] {
        auto r = SettingsRepository::instance().get(QStringLiteral("tts.engine_voice"));
        return r.is_ok() ? r.value().trimmed() : QString();
    }();
    const QString pref_model = pref.section(QLatin1Char(':'), 0, 0);
    const QString pref_id = pref.section(QLatin1Char(':'), 1);
    // Reading speed (tts.engine_speed, 1.0 = the voice's natural pace). The
    // engine synthesises at that pace — not a faster playback of normal-speed
    // audio, which would raise the pitch.
    const double speed = [] {
        auto r = SettingsRepository::instance().get(QStringLiteral("tts.engine_speed"));
        bool ok = false;
        const double v = r.is_ok() ? r.value().toDouble(&ok) : 1.0;
        return ok && v >= 0.5 && v <= 2.0 ? v : 1.0;
    }();

    QMutexLocker lock(&mutex_);
    ensure_config();
    const QString p = provider_;
    SpeechEndpoint ep;
    // hearth reads aloud for whoever connected it, the chat being elsewhere or
    // not; OpenAI has voices of its own.
    const bool engine = HearthService::instance().linked();
    if (engine && p != "openai") {
        const bool chats = is_hearth_provider(p);
        const QString root = chats ? api_root(p, base_url_) : api_root(QStringLiteral("hearth"), {});
        // "ollama" is a legacy alias of this provider, and a base on Ollama's
        // own port is bare Ollama, which has no speech route — a guaranteed 404.
        if (QUrl(root).port() == 11434)
            return std::nullopt;
        ep.url = root + QStringLiteral("/audio/speech");
        ep.max_input = 8000; // hearth truncates there itself
        ep.kind = QStringLiteral("hearth");
        // Kokoro (natural voices) unless the user picked a Piper voice. A hearth
        // without Kokoro answers a Kokoro request with its default Piper voice.
        // Any model hearth lists (GET /v1/audio/voices) is passed through as
        // named; only an OpenAI pick from a previous provider is ignored.
        const bool picked = !pref_model.isEmpty() && pref_model != "openai" && !pref_id.isEmpty();
        const QString model = picked ? pref_model : QStringLiteral("kokoro");
        const QString voice = picked ? pref_id : QStringLiteral("af_heart");
        ep.body = QJsonObject{{"model", model}, {"voice", voice}, {"response_format", "wav"}};
        if (speed != 1.0)
            ep.body.insert(QStringLiteral("speed"), speed);
        if (model == "kokoro") {
            ep.first_chunk = 130;
            ep.second_chunk = 350;
            ep.rest_chunk = 700;
        }
    } else if (p == "openai") {
        ep.url = api_root(p, base_url_) + QStringLiteral("/audio/speech");
        ep.max_input = 4096; // OpenAI rejects longer input with a 400
        ep.kind = QStringLiteral("openai");
        const QString voice = pref_model == "openai" && !pref_id.isEmpty() ? pref_id : QStringLiteral("shimmer");
        ep.body = QJsonObject{{"model", "gpt-4o-mini-tts"},
                              {"voice", voice},
                              {"instructions", "Read in a soft, warm, natural voice at a calm, unhurried pace, "
                                               "like a friendly newsreader."},
                              {"response_format", "wav"}};
        if (speed != 1.0)
            ep.body.insert(QStringLiteral("speed"), speed); // OpenAI: 0.25–4.0
    } else {
        return std::nullopt;
    }
    // Any engine on a loopback host — hearth, or an OpenAI-compatible local
    // server (LM Studio, vLLM) configured under "openai" — is free to call
    // speculatively, so it gets prewarmed. That prewarm is also how a local
    // server WITHOUT a speech route is found (404) before its speaker shows.
    // A remote engine (incl. a remote hearth) is not: it may bill per call.
    const QString host = QUrl(ep.url).host();
    ep.local = host == "127.0.0.1" || host == "localhost" || host == "::1";
    // Another provider's key is not hearth's to see.
    if (ep.kind != QLatin1String("hearth") || is_hearth_provider(p))
        ep.headers = get_headers();
    ep.headers["Content-Type"] = "application/json";
    return ep;
}

double LlmService::active_temperature() const {
    QMutexLocker lock(&mutex_);
    ensure_config();
    return temperature_;
}

int LlmService::active_max_tokens() const {
    QMutexLocker lock(&mutex_);
    ensure_config();
    return max_tokens_;
}

bool LlmService::tools_enabled() const {
    QMutexLocker lock(&mutex_);
    ensure_config();
    return tools_enabled_;
}

bool LlmService::is_configured() const {
    QMutexLocker lock(&mutex_);
    ensure_config();
    if (provider_.isEmpty())
        return false;
    if (provider_requires_api_key(provider_))
        return !api_key_.isEmpty();
    return true;
}

ResolvedLlmProfile LlmService::resolve_profile(const QString& context_type, const QString& context_id) const {
    return LlmProfileRepository::instance().resolve_for_context(context_type, context_id);
}

// static
QJsonObject LlmService::profile_to_json(const ResolvedLlmProfile& p) {
    // Only include fields the Python model constructor accepts.
    // profile_id / profile_name are internal metadata — never send them to Python
    // or they land in extra_model_kwargs and fail as unexpected kwargs (e.g. Claude(profile_id=...)).
    QJsonObject obj;
    obj["provider"] = p.provider;
    obj["model_id"] = p.model_id;
    obj["api_key"] = p.api_key;
    obj["base_url"] = p.base_url; // as stored: this is saved with agents, and resolved when one runs
    obj["temperature"] = p.temperature;
    obj["max_tokens"] = p.max_tokens;
    if (!p.system_prompt.isEmpty())
        obj["system_prompt"] = p.system_prompt;
    return obj;
}

// ============================================================================
// Endpoint + headers
// ============================================================================

int LlmService::resolved_max_tokens(const PersonaScope& persona) const {
    // Called with mutex_ held by the caller (build_*_request paths).
    constexpr int kFallback = 8192;
    // The cap belongs to the model this request targets, not to whatever the
    // profile happens to be set to. A role bound across providers (news on a
    // local 8k model while the profile points at a 64k hosted one) was being
    // measured against the wrong entry, so its output was either clamped to a
    // number the endpoint never agreed to or allowed past one it enforces.
    const int catalog_cap = ModelCatalog::output_cap(eff_provider(persona), eff_model(persona));

    // Per-call ceiling first, then the user's global setting (loaded from
    // llm_global_settings or per-profile). <=0 means "unset — use the model
    // default" for both. A role that asks for a 900-token brief means 900 even
    // when the profile allows 8192; it is a ceiling the caller chose, not a
    // preference to be overridden.
    const int requested = persona.max_tokens > 0 ? persona.max_tokens : max_tokens_;
    if (requested > 0) {
        // Honour it, but clamp to the published cap so we don't get a 400.
        if (catalog_cap > 0 && requested > catalog_cap)
            return catalog_cap;
        return requested;
    }

    if (catalog_cap > 0)
        return catalog_cap;
    return kFallback;
}

void LlmService::set_engine_fields(QJsonObject& body, const PersonaScope& persona, bool with_tools) const {
    const bool keyless = eff_api_key(persona).isEmpty();

    // hearth's own web tools (web_search / web_fetch): never unless the user
    // turned them on, and then only for a chat that has tools. A chat reads the
    // portfolio; a model that also reads web pages can be told by one of them
    // to put what it knows into a search or a URL. Said out loud because a
    // hearth from before 2026-11-24 attaches the tools to a request that says
    // nothing — and runs its own tool loop, which a structured one-shot must
    // not get either: it breaks the determinism pinned with temperature 0 and
    // can answer "_(stopped after 6 tool rounds)_" (seen on a FinGPT forecast).
    // An endpoint with a key may be a cloud, or a proxy to one, that refuses a
    // field it does not know: it is not sent one. (local_engines.engine_fields
    // is the agents' copy of this rule.)
    if (keyless || is_hearth_provider(eff_provider(persona)))
        body["web_search"] = with_tools && web_search_;

    // Local-only `think:false`. Gated on the EFFECTIVE key so a role bound to a
    // cloud model never receives this non-standard field (they'd 400), even
    // when the configured provider is local — and vice versa.
    //
    // Two spellings of the same thing, since which one is honoured depends on
    // what is listening (measured 2026-11-24, qwen3.8, Ollama 0.40):
    //
    //   hearth /v1 (:11435)        honours `think`.
    //   Ollama /v1 direct (:11434) DROPS `think` without a word — the model
    //     reasons for the whole budget and returns an empty message — and
    //     honours `reasoning_effort: "none"` (4 tokens against 49).
    //
    // The second is standard OpenAI, so a server may also refuse its value:
    // do_request() then asks again without it and remembers (no_effort_none_).
    // A server may still honour neither, so a budget must not be sized as if
    // reasoning were certainly off — see NewsService::summarize_headlines.
    if (!persona.think && keyless) {
        body["think"] = false;
        QMutexLocker route_lock(&no_native_route_mutex_);
        if (!no_effort_none_.contains(get_endpoint_url(persona)))
            body["reasoning_effort"] = QStringLiteral("none");
    }
}

void LlmService::set_openai_max_tokens(QJsonObject& body, const PersonaScope& persona) const {
    const QString p = eff_provider(persona);
    const int mx = resolved_max_tokens(persona);
    if (p == "openai" || p == "xai")
        body["max_completion_tokens"] = mx;
    else
        body["max_tokens"] = mx;
}

bool LlmService::model_rejects_temperature(const PersonaScope& persona) const {
    if (eff_provider(persona).compare(QLatin1String("openai"), Qt::CaseInsensitive) != 0)
        return false;
    const QString model = eff_model(persona).toLower();
    // Same families ModelCatalog lists for this provider's reasoning line.
    for (const auto* prefix : {"gpt-5", "o1", "o3", "o4"}) {
        if (model.startsWith(QLatin1String(prefix)))
            return true;
    }
    return false;
}

bool LlmService::use_ollama_native(const PersonaScope& persona, bool use_tools) const {
    // Called with mutex_ held.
    //
    // `think` is the whole reason this route exists, so a caller that has not
    // asked to suppress reasoning gets no behaviour change at all.
    if (persona.think)
        return false;
    // Local only. The field is an Ollama extension; a cloud endpoint has
    // neither the field nor the path.
    if (!eff_api_key(persona).isEmpty() || !is_hearth_provider(eff_provider(persona)))
        return false;
    // /api/chat speaks Ollama's own tool schema, not OpenAI's, and this
    // service's whole tool loop is written against the latter. A tool-using
    // request keeps the /v1 route, where `reasoning_effort` says the same.
    return !use_tools;
}

// A caller's own instruction travels as a "system" entry in history (the ER
// quant forecast, the chat pane's context). Every provider gets it the same
// way: folded into the ONE system prompt at the start. Passing it on as a second
// system message breaks chat templates that require a single leading one
// (Qwen 3.x raises "System message must be at the beginning" -> Ollama 500), and
// the Anthropic/Gemini builders used to drop it outright.
static QString with_history_system(QString sys, const std::vector<ConversationMessage>& history) {
    for (const auto& m : history) {
        if (m.role != QLatin1String("system") || m.content.trimmed().isEmpty())
            continue;
        if (!sys.isEmpty())
            sys += QStringLiteral("\n\n");
        sys += m.content;
    }
    return sys;
}

QString LlmService::ollama_native_url(const PersonaScope& persona) const {
    // Called with mutex_ held. Mirrors get_endpoint_url's base resolution so a
    // custom base_url reaches both routes.
    const QString base = normalize_llm_base(stored_base(eff_provider(persona), eff_base_url(persona)));
    return base + QStringLiteral("/api/chat");
}

QJsonObject LlmService::build_ollama_native_request(const QString& user_message,
                                                    const std::vector<ConversationMessage>& history,
                                                    const PersonaScope& persona) const {
    // Called with mutex_ held.
    QJsonArray messages;
    // Only reached for tool-less one-shots (see use_ollama_native).
    const QString sys =
        with_history_system(compose_system_prompt(persona, /*with_tools=*/false, /*with_suffix=*/false), history);
    if (!sys.isEmpty())
        messages.append(QJsonObject{{"role", "system"}, {"content", sys}});
    for (const auto& m : history)
        if (m.role != QLatin1String("system"))
            messages.append(QJsonObject{{"role", m.role}, {"content", m.content}});
    messages.append(QJsonObject{{"role", "user"}, {"content", user_message}});

    QJsonObject req;
    req["model"] = eff_model(persona);
    req["messages"] = messages;
    req["stream"] = false;
    // The point of the route.
    req["think"] = false;

    // Sampling and length live under `options` here, not at the top level.
    // Putting them where the OpenAI body puts them is the classic way to have
    // a native request silently ignore both.
    QJsonObject options;
    const int predict = resolved_max_tokens(persona);
    options["num_predict"] = predict;
    if (persona.temperature >= 0.0)
        options["temperature"] = persona.temperature;

    // num_ctx holds the prompt AND the completion, and Ollama defaults it to
    // 4096 (see ModelCatalog's Ollama block). Overflow is not an error: the
    // prompt is silently truncated FROM THE FRONT, which for these prompts
    // discards the instruction block and leaves the model holding story data
    // with no format rules — a failure that looks like the model ignoring
    // instructions it was never shown.
    //
    // Measured on the news brief: 2253 prompt tokens against a 1800 budget, and
    // 1603 against 2400. Both land just under 4096, which is not a margin worth
    // trusting — one busier news day, or one longer article lead, crosses it.
    //
    // So size it from the actual request. 3 chars per token deliberately
    // over-counts (English prose measures ~4.5 here); over-counting costs a
    // little KV cache, under-counting costs the instructions. Only sent when it
    // exceeds the default, so ordinary short calls keep the server's own sizing
    // and its VRAM footprint.
    int prompt_chars = 0;
    for (const auto& m : messages)
        prompt_chars += m.toObject()["content"].toString().size();
    const int needed = prompt_chars / 3 + predict + 256; // +256: template overhead
    if (needed > 4096)
        options["num_ctx"] = std::min(needed, 32768);
    req["options"] = options;

    if (persona.json_object)
        req["format"] = QStringLiteral("json");
    return req;
}

QString LlmService::no_endpoint_error(const PersonaScope& persona) const {
    // Called with mutex_ held
    const QString p = eff_provider(persona);
    if (p.isEmpty()) // (hearth's row is not read while it cannot be used)
        return HearthService::instance().link() == engine::Link::Connected && !HearthService::instance().linked()
                   ? QStringLiteral("This hearth does not match this finterm — see Settings › AI Config")
                   : QStringLiteral("No AI is connected — choose one in Settings › AI Config");
    if (is_hearth_provider(p) && HearthService::instance().link() != engine::Link::Connected)
        return QStringLiteral("hearth is not connected — connect it in Settings › AI Config");
    if (is_hearth_provider(p))
        return QStringLiteral("This hearth does not match this finterm — see Settings › AI Config");
    return "No endpoint URL for provider: " + p;
}

QString LlmService::get_endpoint_url(const PersonaScope& persona) const {
    // Called with mutex_ held
    const QString p = eff_provider(persona);
    // A role can be bound to hearth by a user who has since disconnected it.
    if (is_hearth_provider(p) && !HearthService::instance().linked())
        return {};

    const QString cfg_base = eff_base_url(persona);
    // Gemini's native API puts the model in the PATH, not the body, so a
    // per-role model override has to reach the URL builder or it silently
    // does nothing. A configured base means an OpenAI-compatible proxy instead.
    if (cfg_base.isEmpty() && (p == "gemini" || p == "google"))
        return "https://generativelanguage.googleapis.com/v1beta/models/" + eff_model(persona) + ":generateContent";

    const QString root = api_root(p, cfg_base);
    if (root.isEmpty())
        return {};
    return root + (p == "anthropic" ? QStringLiteral("/messages") : QStringLiteral("/chat/completions"));
}

QMap<QString, QString> LlmService::get_headers(const PersonaScope& persona) const {
    // Called with mutex_ held
    QMap<QString, QString> h;
    const QString p = eff_provider(persona);
    const QString api_key_eff = eff_api_key(persona);

    if (p == "anthropic") {
        if (!api_key_eff.isEmpty())
            h["x-api-key"] = api_key_eff;
        h["anthropic-version"] = "2023-06-01";
    } else if (p == "gemini" || p == "google") {
        if (!api_key_eff.isEmpty())
            h["x-goog-api-key"] = api_key_eff;
    } else {
        // OpenAI-compatible
        if (!api_key_eff.isEmpty())
            h["Authorization"] = "Bearer " + api_key_eff;
        // OpenRouter optional attribution headers (HTTP-Referer/X-Title)
        // intentionally omitted — finterm is a localhost-only app and does not
        // self-identify on any third-party leaderboard.
    }
    return h;
}

// ============================================================================
// Request builders
// ============================================================================

// The built-in General persona — the deterministic default for a tool-attached
// request whose caller named no persona. Before this, such calls inherited a
// process-global persona that only existed while the (now removed) chat screen
// had set it; with nothing set, an empty allow-list meant "the first 48 tools
// in registration order", which is no curation at all.
static const ChatPersona* default_persona() {
    return find_persona(QStringLiteral("general"));
}

// Reads the ambient app context (current symbol / active portfolio) the user is
// looking at. Must be called with mutex_ held (invoked from build_*_request).
// Each value is stamped with when it was set: AppContextService clears values
// whose screen the user has left, but the model still needs to know how old a
// surviving one is.
QString LlmService::ambient_context() const {
    const auto s = services::AppContextService::instance().snapshot();
    const auto at = [](const QDateTime& t) {
        return t.isValid() ? QStringLiteral(" (as of %1)").arg(QLocale::c().toString(t, QStringLiteral("HH:mm")))
                           : QString();
    };
    QStringList parts;
    if (!s.symbol.isEmpty())
        parts << QStringLiteral("the security in focus is %1%2").arg(s.symbol, at(s.symbol_as_of));
    if (!s.portfolio_id.isEmpty()) {
        const QString who = s.portfolio_name.isEmpty() ? s.portfolio_id : s.portfolio_name;
        parts << QStringLiteral("the active portfolio is \"%1\" (id: %2)%3 — read it with the portfolio "
                                "tools (get_portfolio / get_holdings) before answering about positions")
                     .arg(who, s.portfolio_id, at(s.portfolio_as_of));
    }
    if (parts.isEmpty())
        return {};
    return QStringLiteral("[Current view] ") + parts.join(QStringLiteral("; ")) +
           QStringLiteral(". This is only what the user had open; use it when they say \"this\" or omit a "
                          "name, not as a topic they asked about.");
}

// Persona instructions + ambient context, appended after the base system
// prompt. The request's own PersonaScope wins; an unnamed persona falls back
// to the General default (see default_persona()).
QString LlmService::dynamic_system_suffix(const PersonaScope& persona) const {
    QStringList blocks;
    QString pp = persona.prompt;
    if (!persona.valid) {
        if (const ChatPersona* g = default_persona())
            pp = g->system_prompt;
    }
    if (!pp.isEmpty())
        blocks << pp;
    const QString amb = ambient_context();
    if (!amb.isEmpty())
        blocks << amb;
    return blocks.join(QStringLiteral("\n\n"));
}

// Per-request tool allow-list: the request's PersonaScope globs when valid,
// else the General persona's curated defaults.
QStringList LlmService::resolve_tool_globs(const PersonaScope& persona) const {
    if (persona.valid)
        return persona.tool_globs;
    const ChatPersona* g = default_persona();
    return g ? g->tool_globs : QStringList{};
}

// "Current date: 2026-10-06 (Tuesday), timezone PDT" — computed per request
// so a long-running session never hands the model a stale day. Day
// granularity (no clock time) and appended LAST in compose_system_prompt(), so
// the stable rules + tool guidance form a byte-identical prefix that
// prompt/prefix caching (hearth/Ollama, Anthropic) can reuse all day.
static QString current_date_line() {
    const QDateTime now = QDateTime::currentDateTime();
    const QLocale c = QLocale::c();
    QString tz = now.timeZoneAbbreviation();
    if (tz.isEmpty())
        tz = now.timeZone().displayName(now, QTimeZone::OffsetName, c);
    return QStringLiteral("Current date: %1 (%2), timezone %3. Your training data ends earlier than "
                          "this, so anything you remember about prices, rates, releases or events may be "
                          "out of date.")
        .arg(c.toString(now.date(), QStringLiteral("yyyy-MM-dd")),
             c.dayName(now.date().dayOfWeek(), QLocale::LongFormat), tz)
        .trimmed();
}

// Built-in identity + grounding rules. Applies to every request that does not
// carry a user-configured system prompt, tools or not.
static const char* const kBaseRules =
    "You are finterm AI, the assistant embedded in finterm, a desktop financial terminal.\n"
    "\n"
    "Grounding rules:\n"
    "• Every figure you state (price, change, rate, ratio, date of a release, filing value) must come "
    "from a tool result in this conversation or from text the user supplied. Never estimate, recall "
    "from memory, or fill a gap with a plausible number.\n"
    "• If none of the tools you have can supply what was asked, or a tool returns an error or no data, "
    "say plainly that you don't have that data here (and which tool failed, if one did). Do not answer "
    "from memory instead.\n"
    "• Say when a number is as of a specific time (a quote's fetch time, a filing period) if the tool "
    "result gives one.\n"
    "Be concise, accurate, and finance-focused.";

// Tool guidance generated from the tools THIS request exposes, so the prompt
// never advertises a capability (Report Builder, EDGAR, Python) the active
// persona does not actually carry.
static QString tool_guidance(const std::vector<mcp::UnifiedTool>& tools) {
    if (tools.empty())
        return QStringLiteral("No tools are available for this request: you cannot fetch live data, so tell "
                              "the user you don't have live data rather than answering from memory.");
    QStringList names;
    names.reserve(int(tools.size()));
    bool has_report = false, has_python = false, has_nav = false;
    for (const auto& t : tools) {
        names << t.name;
        has_report |= t.name.startsWith(QLatin1String("report_"));
        has_python |= t.name == QLatin1String("list_python_scripts");
        has_nav |= t.name == QLatin1String("navigate_to_tab");
    }
    QStringList out;
    out << QStringLiteral("Tool use:\n"
                          "• When one of your tools can fetch the data or perform the action, call it rather "
                          "than answering from memory or declining. Only these tools are available to you "
                          "in this conversation; do not claim any other capability.");
    static constexpr int kListCap = 60;
    if (names.size() <= kListCap)
        out << QStringLiteral("• Your tools: %1.").arg(names.join(QStringLiteral(", ")));
    else
        out << QStringLiteral("• You have %1 tools; their names and descriptions are attached to this request.")
                   .arg(names.size());
    if (has_nav)
        out << QStringLiteral("• You can open terminal screens with navigate_to_tab; do not say you cannot.");
    if (has_python)
        out << QStringLiteral("• Python scripts: ONLY pass script names returned by list_python_scripts. "
                              "Never invent or guess script names.");
    if (has_report)
        out << QStringLiteral(
            "• Building a report: write it INTO the Report Builder with the report_* tools, not into the chat. "
            "Call report_get_state for the current component ids, gather data with your data tools first, "
            "then fill sections with report_update_component / report_add_component using the stable ids "
            "those calls return (never indices). Set metadata via report_set_metadata (title like "
            "'<Company> Equity Research Report', author, company, date) instead of leaving defaults.\n"
            "  - text/list/quote/callout content supports Markdown; use **bold** for key figures taken "
            "from tool results, e.g. 'Revenue grew **<growth % from the filing>** to **<revenue from the "
            "filing>**'.\n"
            "  - Tables: pass real data via config={'csv':'Header1,Header2|Cell1,Cell2|...'} (| separates "
            "rows, , separates cells). Never leave a table empty.\n"
            "  - Charts: config={'chart_type':'bar'|'line'|'pie','title':...,'data':'<values from tool "
            "results>','labels':'<matching labels>'}.\n"
            "  - When done, reply in chat with a short summary; the report itself lives in the canvas.");
    return out.join(QLatin1Char('\n'));
}

// Reads config members the same way the request builders that call it do.
QString LlmService::compose_system_prompt(const PersonaScope& persona, bool with_tools, bool with_suffix) const {
    QStringList blocks;
    if (!system_prompt_.trimmed().isEmpty()) {
        blocks << system_prompt_; // the user's own prompt, verbatim
    } else {
        blocks << QString::fromUtf8(kBaseRules);
        if (with_tools)
            blocks << tool_guidance(mcp::McpService::instance().list_tools_for_patterns(resolve_tool_globs(persona)));
        else
            blocks << QStringLiteral("No tools are attached to this request: work only from the material "
                                     "supplied in it.");
    }
    if (with_suffix) {
        const QString sfx = dynamic_system_suffix(persona);
        if (!sfx.isEmpty())
            blocks << sfx;
    }
    if (persona.ground_numbers)
        blocks << grounding::kDirective;
    // Volatile date line goes LAST so the stable prefix above stays cacheable.
    blocks << current_date_line();
    return blocks.join(QStringLiteral("\n\n"));
}

QJsonObject LlmService::build_openai_request(const QString& user_message,
                                             const std::vector<ConversationMessage>& history, bool stream,
                                             bool with_tools, const PersonaScope& persona) {
    const QString model_lower = eff_model(persona).toLower();

    // deepseek-reasoner doesn't accept `tools`.
    const bool is_ds_reasoner = (eff_provider(persona) == "deepseek" && model_lower.contains("reasoner"));

    // Groq's whisper-* (audio) and llama-guard-* (safety classifier) do not accept tools.
    const bool groq_no_tools = (eff_provider(persona) == "groq" &&
                                (model_lower.startsWith("whisper-") || model_lower.contains("llama-guard")));

    QJsonArray messages;
    // Persona + ambient context steer the AGENTIC chat. A tool-less one-shot
    // call (e.g. news analysis via chat(use_tools=false)) must NOT receive it,
    // or it derails structured-output prompts — so gate on with_tools. Tool
    // guidance describes only tools this request really attaches.
    const bool attaches_tools = with_tools && tools_enabled_ && !is_ds_reasoner && !groq_no_tools;
    // Suffix (persona prompt + ambient context) rides with the TOOLS, not with
    // the caller's intent: every persona prompt instructs tool use, so pairing
    // it with "No tools are attached to this request" (global toggle off, or a
    // model that rejects tools) hands the model contradictory orders.
    const QString sys =
        with_history_system(compose_system_prompt(persona, attaches_tools, /*with_suffix=*/attaches_tools), history);
    if (!sys.isEmpty())
        messages.append(QJsonObject{{"role", "system"}, {"content", sys}});
    for (const auto& m : history)
        if (m.role != QLatin1String("system"))
            messages.append(QJsonObject{{"role", m.role}, {"content", m.content}});
    messages.append(QJsonObject{{"role", "user"}, {"content", user_message}});

    QJsonObject req;
    // Per-call override wins over the configured model, for ANY provider.
    // This used to be gated to local providers because the override carried a
    // hearth role name ("fast_chat") that a cloud API would 400 on. Roles now
    // bind to a real model id chosen from the provider's own catalogue (see
    // AiRoles.h + Settings -> AI Config -> Roles), so the gate would only stop
    // a cloud role binding from ever taking effect.
    req["model"] = eff_model(persona);
    req["messages"] = messages;
    set_engine_fields(req, persona, attaches_tools);
    // Constrained JSON decoding, gated on local for the same reason as `think`:
    // this is standard OpenAI, but not every cloud provider behind this code
    // path accepts it, and a 400 would be a worse failure than the one it
    // fixes. Local models are also where the malformed-JSON problem actually
    // lives — measured, qwen3.5:9b produced unparseable analysis roughly one
    // request in three without it, and none with it.
    if (persona.json_object && eff_api_key(persona).isEmpty())
        req["response_format"] = QJsonObject{{"type", "json_object"}};
    // Temperature: omitted unless the caller pinned one, so chat keeps each
    // provider's own default. A caller that sets it is asking for a
    // reproducible answer — see PersonaScope::temperature.
    //
    // Except on the models that refuse to be asked. OpenAI's reasoning line
    // (gpt-5, o1, o3) rejects any temperature but its own default outright —
    // "Unsupported value: 'temperature' does not support 0" — and the news role
    // can legitimately be bound to one of them. Sending it there would turn a
    // determinism preference into a hard failure, so the preference yields.
    if (persona.temperature >= 0.0 && !model_rejects_temperature(persona))
        req["temperature"] = persona.temperature;
    // OpenAI deprecated max_tokens; gpt-5 / o-series require max_completion_tokens.
    // xAI also prefers max_completion_tokens. Other OpenAI-compatible providers
    // still expect max_tokens.
    // Honour a per-call cap, exactly as build_anthropic_request and
    // build_gemini_request already do. This builder ignored persona.max_tokens
    // entirely, and it is the one every OpenAI-shaped provider goes through —
    // hearth, ollama, openai, groq, everything the news role resolves to. So
    // the news brief's deliberate 900-token bound had never taken effect on the
    // local models it was written for, and a model that collapsed into
    // repetition ran to the full 4096/8192 budget instead of being cut off.
    set_openai_max_tokens(req, persona);
    if (stream) {
        req["stream"] = true;
        // Streamed OpenAI / xAI responses omit usage unless we opt in
        if (eff_provider(persona) == "openai" || eff_provider(persona) == "xai")
            req["stream_options"] = QJsonObject{{"include_usage", true}};
    }

    // Send tools on BOTH streaming and non-streaming requests. The streaming
    // path detects a tool-call response (finish_reason="tool_calls" or
    // delta.tool_calls) and falls back to non-streaming do_request, which
    // executes the tools and follows up. Without sending tools on stream,
    // the model has no idea they exist and answers from training data —
    // which silently breaks live tool calling for OpenAI/Kimi/Groq/etc.
    // deepseek-reasoner rejects tools entirely; some Groq models also.
    if (attaches_tools) {
        QJsonArray tools = mcp::McpService::instance().format_tools_for_openai(resolve_tool_globs(persona));
        if (!tools.isEmpty())
            req["tools"] = tools;
        LOG_INFO(TAG, QString("OpenAI request: stream=%1 provider=%2 tools=%3 (count=%4)")
                          .arg(stream ? "true" : "false", eff_provider(persona), tools.isEmpty() ? "none" : "attached")
                          .arg(tools.size()));
    } else {
        LOG_WARN(TAG, QString("OpenAI request: stream=%1 provider=%2 NO TOOLS — "
                              "with_tools=%3 tools_enabled_=%4 ds_reasoner=%5 groq_no_tools=%6")
                          .arg(stream ? "true" : "false", eff_provider(persona))
                          .arg(with_tools ? "true" : "false")
                          .arg(tools_enabled_ ? "true" : "false")
                          .arg(is_ds_reasoner ? "true" : "false")
                          .arg(groq_no_tools ? "true" : "false"));
    }
    return req;
}

QJsonObject LlmService::build_anthropic_request(const QString& user_message,
                                                const std::vector<ConversationMessage>& history, bool stream,
                                                bool with_tools, const PersonaScope& persona) {
    QJsonArray messages;
    for (const auto& m : history) {
        if (m.role != "system")
            messages.append(QJsonObject{{"role", m.role}, {"content", m.content}});
    }
    messages.append(QJsonObject{{"role", "user"}, {"content", user_message}});

    QJsonObject req;
    req["model"] = eff_model(persona);
    req["messages"] = messages;
    req["max_tokens"] = resolved_max_tokens(persona);
    // Anthropic defaults to 1.0; a caller that pinned a temperature is
    // asking for a reproducible answer — see PersonaScope::temperature.
    if (persona.temperature >= 0.0)
        req["temperature"] = persona.temperature;
    // Only the agentic chat (tools on) gets persona + ambient context — not a
    // tool-less one-shot call. with_tools is the caller's per-request choice;
    // tools_enabled_ is the user's global switch, and both must agree.
    const bool attaches_tools = with_tools && tools_enabled_;
    const QString sys =
        with_history_system(compose_system_prompt(persona, attaches_tools, /*with_suffix=*/attaches_tools), history);
    if (!sys.isEmpty())
        req["system"] = sys;
    if (stream)
        req["stream"] = true;

    // Anthropic tool format: array of {name, description, input_schema}
    // (no "type":"function" wrapper like OpenAI). Tools are sent for both
    // streaming and non-streaming requests so the model can request a
    // tool_use even mid-stream — the streaming code path detects this and
    // falls back to do_request to execute and follow up.
    if (attaches_tools) {
        QJsonArray ant_tools;
        auto all_tools = mcp::McpService::instance().list_tools_for_patterns(resolve_tool_globs(persona));
        for (const auto& tool : all_tools) {
            QString fn_name = tool.server_id + "__" + tool.name;
            QJsonObject schema = sanitize_tool_schema(tool.input_schema);
            ant_tools.append(
                QJsonObject{{"name", fn_name}, {"description", tool.description}, {"input_schema", schema}});
        }
        if (!ant_tools.isEmpty())
            req["tools"] = ant_tools;
    }
    return req;
}

// Enough to walk a provider's model ladder and then reach a local provider,
// without letting a misconfigured chain spend the whole afternoon retrying.
static constexpr int kMaxQuotaHops = 4;

bool LlmService::is_quota_exhausted(const LlmResponse& r) {
    // eventloop_request formats failures as "HTTP <code>: <message>". 429 is
    // the only status worth re-trying elsewhere.
    return !r.success && r.error.contains(QStringLiteral("HTTP 429"));
}

PersonaScope LlmService::next_quota_fallback(const PersonaScope& current) const {
    const QString provider = eff_provider(current);
    const QString model = eff_model(current);

    // Free allowances are metered PER MODEL, so a smaller sibling on the same
    // key usually still answers — measured: 3.7-flash exhausted while 3.5 on
    // the same key kept working. Newest first; we take whatever follows the
    // current entry, so a ladder position is never revisited.
    static const QMap<QString, QStringList> kLadders = {
        {QStringLiteral("gemini"),
         {QStringLiteral("gemini-3.7-flash"), QStringLiteral("gemini-3.6-flash"), QStringLiteral("gemini-3.5-flash"),
          QStringLiteral("gemini-3.5-flash-lite")}},
    };
    const QStringList ladder = kLadders.value(provider.toLower());
    const int at = ladder.indexOf(model);
    if (at >= 0 && at + 1 < ladder.size()) {
        PersonaScope next = current;
        next.provider = provider;
        next.model = ladder.at(at + 1);
        next.api_key = eff_api_key(current);
        next.base_url = eff_base_url(current);
        return next;
    }

    // Same-provider options exhausted. Fall to a local provider: it has no
    // quota, so it is the floor rather than another thing that can run out.
    auto provs = LlmConfigRepository::instance().list_providers();
    if (provs.is_ok()) {
        for (const auto& p : provs.value()) {
            if (provider_requires_api_key(p.provider) || p.model.isEmpty())
                continue;
            if (is_hearth_provider(p.provider) && !HearthService::instance().linked())
                continue; // not the user's to fall back on
            if (p.provider.compare(provider, Qt::CaseInsensitive) == 0)
                continue; // already there
            // Carry the caller's REQUEST settings across the hop, not just
            // its identity. This used to copy think/prompt/tool_globs/valid
            // and drop the rest, so a news brief that fell back here was
            // generated at the provider's default temperature under the 4096
            // chat budget — and then cached under a key whose whole premise is
            // that the prompt determines the output. Two runs over an
            // identical selection would then disagree, which is the exact
            // failure PersonaScope::temperature exists to prevent.
            //
            // Start from `current` and override only what the hop changes, so
            // a field added to PersonaScope later cannot be silently lost here
            // the way these two were.
            PersonaScope local = current;
            local.provider = p.provider;
            local.model = p.model;
            local.base_url = p.base_url;
            // The new target is keyless by construction (the loop skips
            // providers that require one), so the old key must not ride along:
            // eff_api_key() would hand a cloud secret to a local endpoint, and
            // the local-only gates for think/json_object/native routing all
            // read "no key" as "local".
            local.api_key.clear();
            return local;
        }
    }
    return {};
}

QJsonObject LlmService::sanitize_tool_schema(QJsonObject schema) {
    if (schema.isEmpty()) {
        schema["type"] = "object";
        schema["properties"] = QJsonObject();
        return schema;
    }
    // An array with no "items" is invalid JSON Schema. Repair rather than drop:
    // the tool is still usable, and dropping it would silently remove a
    // capability. "string" is the widest safe assumption — Gemini only needs
    // the field present to accept the declaration.
    auto props = schema.value("properties").toObject();
    bool changed = false;
    for (auto it = props.begin(); it != props.end(); ++it) {
        QJsonObject p = it.value().toObject();
        if (p.value("type").toString() == "array" && !p.contains("items")) {
            p["items"] = QJsonObject{{"type", "string"}};
            it.value() = p;
            changed = true;
        }
    }
    if (changed)
        schema["properties"] = props;
    return schema;
}

QJsonObject LlmService::build_gemini_request(bool use_tools, const QString& user_message,
                                             const std::vector<ConversationMessage>& history,
                                             const PersonaScope& persona) {
    QJsonArray contents;
    for (const auto& m : history) {
        if (m.role == "system")
            continue;
        QString role = (m.role == "assistant") ? "model" : "user";
        contents.append(QJsonObject{{"role", role}, {"parts", QJsonArray{QJsonObject{{"text", m.content}}}}});
    }
    contents.append(QJsonObject{{"role", "user"}, {"parts", QJsonArray{QJsonObject{{"text", user_message}}}}});

    QJsonObject gen_cfg;
    // Gemini defaults to 1.0; a caller that pinned a temperature is asking
    // for a reproducible answer — see PersonaScope::temperature.
    if (persona.temperature >= 0.0)
        gen_cfg["temperature"] = persona.temperature;
    gen_cfg["maxOutputTokens"] = resolved_max_tokens(persona);

    QJsonObject req;
    req["contents"] = contents;
    req["generationConfig"] = gen_cfg;
    {
        const bool gem_tools = use_tools && tools_enabled_;
        const QString sys =
            with_history_system(compose_system_prompt(persona, gem_tools, /*with_suffix=*/gem_tools), history);
        req["systemInstruction"] = QJsonObject{{"parts", QJsonArray{QJsonObject{{"text", sys}}}}};
    }

    // Gemini tool format: tools[{functionDeclarations:[{name, description, parameters}]}]
    // `use_tools &&`, not `tools_enabled_` alone. The OpenAI path threads
    // use_tools per request; this builder predates that and still consulted only
    // the global flag, so a caller that explicitly disabled tools — the news
    // brief passes use_tools=false — still shipped every MCP declaration. That
    // is what exposed the malformed schema below: 29 tool declarations on a
    // one-shot summarisation, one of them invalid, and Gemini 400s the lot.
    auto all_tools = (use_tools && tools_enabled_)
                         ? mcp::McpService::instance().list_tools_for_patterns(resolve_tool_globs(persona))
                         : std::vector<mcp::UnifiedTool>{};
    if (!all_tools.empty()) {
        QJsonArray fn_decls;
        for (const auto& tool : all_tools) {
            QString fn_name = tool.server_id + "__" + tool.name;
            QJsonObject schema = sanitize_tool_schema(tool.input_schema);
            fn_decls.append(QJsonObject{{"name", fn_name}, {"description", tool.description}, {"parameters", schema}});
        }
        if (!fn_decls.isEmpty())
            req["tools"] = QJsonArray{QJsonObject{{"functionDeclarations", fn_decls}}};
    }

    return req;
}

// ============================================================================
// Blocking HTTP POST (runs on background thread, uses its own NAM + event loop)
// ============================================================================

LlmService::HttpResult LlmService::blocking_post(const QString& url, const QJsonObject& body,
                                                 const QMap<QString, QString>& headers) {
    // Delegate to eventloop_request which works reliably on background threads.
    // The old waitForReadyRead() approach failed for Cloudflare-protected endpoints
    // because QNetworkAccessManager requires an event loop for TLS/SSL negotiation.
    QByteArray json_data = QJsonDocument(body).toJson(QJsonDocument::Compact);
    return eventloop_request("POST", url, json_data, headers, chat_timeout_ms(url));
}

// ============================================================================
// Blocking GET helper (mirrors blocking_post but without a body)
// ============================================================================

// ============================================================================
// Localhost-stub async LLM path — POST /research/llm/async → poll
// /research/llm/status/{id}. Used for the primary LLM response;
// /research/chat is the sync path for follow-ups.
// ============================================================================

// Helper: synchronous POST/GET using QEventLoop on a background thread.
// QNetworkAccessManager needs a running event loop to process TLS handshakes
// and HTTP redirects for some hosts (notably anything behind Cloudflare). The
// waitForReadyRead() approach used by blocking_post() works for plain HTTP
// servers but stalls against those.
//
// Retry policy (mirrors hearth's OpenAIBackend, so the direct and via-hearth
// paths behave the same): hosted providers shed load with a 503 and expect the
// caller to retry — measured against Gemini, roughly one call in three returns
// 503 under normal use and the immediate retry succeeds. Without this a routine
// blip surfaces to the user as "Error: HTTP 503".
//
// A 429 is deliberately NOT retried. That is a rate/quota limit, not a blip;
// retrying on our own schedule spends more of the exact budget that just ran
// out, turning one failed call into three. Google sends no Retry-After to
// schedule against, so the honest move is to fail fast and say why.
LlmService::HttpResult LlmService::eventloop_request(const QString& method, const QString& url, const QByteArray& body,
                                                     const QMap<QString, QString>& headers, int timeout_ms) {
    constexpr int kRetries = 2;
    constexpr int kBackoffMs = 600;

    auto attempt_once = [&]() -> HttpResult {
        HttpResult result;
        QNetworkAccessManager nam;
        QNetworkRequest req{QUrl(url)};
        req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        for (auto it = headers.constBegin(); it != headers.constEnd(); ++it)
            req.setRawHeader(it.key().toUtf8(), it.value().toUtf8());

        QNetworkReply* reply = (method == "GET") ? nam.get(req) : nam.post(req, body);

        QEventLoop loop;
        QTimer timer;
        timer.setSingleShot(true);
        timer.start(timeout_ms);
        QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        loop.exec();

        if (!reply->isFinished()) {
            reply->abort();
            reply->deleteLater();
            result.timed_out = true;
            result.error =
                is_loopback_url(url)
                    ? QStringLiteral("The engine on this computer did not answer in %1 minutes — it may be busy "
                                     "with another program's request")
                          .arg(timeout_ms / 60000)
                    : QStringLiteral("Request timed out");
            return result;
        }

        result.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        result.body = reply->readAll();
        result.success = (result.status >= 200 && result.status < 300);
        if (!result.success) {
            QString server_msg;
            auto err_doc = QJsonDocument::fromJson(result.body);
            if (!err_doc.isNull() && err_doc.isObject()) {
                QJsonObject ej = err_doc.object();
                // Top-level {"message": ...} (OpenAI/Anthropic legacy shape)
                if (ej.contains("message") && ej["message"].isString())
                    server_msg = ej["message"].toString();
                // Nested {"error": {"message": ..., "metadata": {"raw": ...}}}
                // (OpenAI current, OpenRouter, DeepSeek, Groq all use this shape)
                if (server_msg.isEmpty() && ej.contains("error") && ej["error"].isObject()) {
                    QJsonObject eo = ej["error"].toObject();
                    if (eo.contains("message") && eo["message"].isString())
                        server_msg = eo["message"].toString();
                    // OpenRouter surfaces upstream errors in metadata.raw
                    if (eo.contains("metadata") && eo["metadata"].isObject()) {
                        QJsonObject md = eo["metadata"].toObject();
                        QString raw = md["raw"].toString();
                        QString provider_name = md["provider_name"].toString();
                        if (!raw.isEmpty())
                            server_msg += " (upstream " + provider_name + ": " + raw + ")";
                    }
                }
            }
            result.error = server_msg.isEmpty() ? QString("HTTP %1: %2").arg(result.status).arg(reply->errorString())
                                                : QString("HTTP %1: %2").arg(result.status).arg(server_msg);
        }
        reply->deleteLater();
        return result;
    };

    HttpResult result;
    for (int attempt = 0; attempt <= kRetries; ++attempt) {
        result = attempt_once();
        if (result.success)
            return result;
        const int s = result.status;
        const bool transient = (s == 408 || s == 500 || s == 502 || s == 503 || s == 504);
        if (!transient || attempt == kRetries)
            break;
        LOG_INFO(TAG, QString("HTTP %1 from %2 — retrying (attempt %3/%4)")
                          .arg(s)
                          .arg(QUrl(url).host())
                          .arg(attempt + 2)
                          .arg(kRetries + 1));
        // Timer-driven wait, not a thread sleep: this runs on a thread whose
        // event loop QNetworkAccessManager still needs to service.
        QEventLoop backoff;
        QTimer::singleShot(kBackoffMs << attempt, &backoff, &QEventLoop::quit);
        backoff.exec();
    }
    if (result.status == 429) {
        // Make the one error the user can actually act on say what to do.
        // Measured, not assumed: 3.7-flash returned RESOURCE_EXHAUSTED in the
        // morning and answered again the same evening, so the free allowance
        // is a ROLLING window metered per model — an earlier version of this
        // message promised a midnight-Pacific reset that does not happen.
        result.error = QString("HTTP 429: quota exhausted for this model. Gemini's free tier "
                               "meters each model separately on a rolling window, so a smaller "
                               "model on the same key usually still works — or bind this role to "
                               "a local provider in Settings -> AI Config -> Roles. Original: %1")
                           .arg(result.error);
    }
    return result;
}

// ============================================================================
// Non-streaming request
// ============================================================================

LlmResponse LlmService::do_request(const QString& user_message, const std::vector<ConversationMessage>& history,
                                   bool use_tools, const PersonaScope& persona) {
    LlmResponse resp;

    QString url = get_endpoint_url(persona);
    if (url.isEmpty()) {
        resp.error = no_endpoint_error(persona);
        return resp;
    }

    auto hdr = get_headers(persona);
    QJsonObject req_body;

    // Ollama's native route, for a local think=false one-shot. See
    // use_ollama_native() — on /v1 the think flag is dropped and the model
    // spends the entire token budget reasoning, returning an empty message.
    //
    // Attempted, not assumed. The provider id cannot tell us whether the thing
    // listening is Ollama: "hearth" and "ollama" share it, and hearth — the
    // zero-config default — is an OpenAI-compatible gateway with no /api/chat,
    // as are vLLM, llama.cpp and LM Studio behind a custom base URL. So the
    // request is tried and a 404/405 falls back to the /v1 body below, with
    // the base remembered so the miss is paid once. Getting this wrong the
    // other way would have broken TL;DR, DIGEST and article analysis on a
    // default install.
    const QString native_url = use_ollama_native(persona, use_tools) ? ollama_native_url(persona) : QString();
    bool native = false;
    if (!native_url.isEmpty()) {
        QMutexLocker route_lock(&no_native_route_mutex_);
        native = !no_native_route_.contains(native_url);
    }
    if (native) {
        url = native_url;
        req_body = build_ollama_native_request(user_message, history, persona);
    } else if (eff_provider(persona) == "anthropic") {
        req_body = build_anthropic_request(user_message, history, false, use_tools, persona);
    } else if (eff_provider(persona) == "gemini" || eff_provider(persona) == "google") {
        req_body = build_gemini_request(use_tools, user_message, history, persona);
        // Auth goes via x-goog-api-key header (set by get_headers(persona)).
        // Do not append ?key= to URL — it leaks the key into access logs.
    } else {
        req_body = build_openai_request(user_message, history, false, use_tools, persona);
    }

    LOG_DEBUG(TAG, QString("POST %1 provider=%2 model=%3").arg(url, eff_provider(persona), eff_model(persona)));

    auto http = blocking_post(url, req_body, hdr);

    // The native attempt did not work out. Rebuild the request in OpenAI shape
    // and retry once on the /v1 route — the caller asked for a brief, not for a
    // routing opinion, and /v1 is the path that has always worked.
    //
    // ANY failure falls back, not just 404/405. The route can be rejected in
    // more ways than a missing path: a gateway that answers unknown paths with
    // 400 or 501, or Ollama itself 400-ing the `think` field on a model with no
    // thinking capability — a user on llama3 or mistral would otherwise see
    // TL;DR, DIGEST and article analysis all fail outright, with no retry.
    //
    // Only a 4xx is REMEMBERED. That is the endpoint saying it will not serve
    // this, which will be just as true next time. A 5xx or a transport error is
    // a bad moment, not a missing feature, so the native route is re-tried on
    // the next call rather than written off for the life of the process.
    // (Not when it ran out of time: the same request again would only wait as long.)
    if (native && !http.success && !http.timed_out) {
        const bool permanent = http.status >= 400 && http.status < 500;
        LOG_INFO(TAG, QString("Native route at %1 failed (HTTP %2: %3) — falling back to /v1%4")
                          .arg(url)
                          .arg(http.status)
                          .arg(http.error.left(120), permanent ? QStringLiteral(" and not retrying it") : QString()));
        if (permanent) {
            QMutexLocker route_lock(&no_native_route_mutex_);
            no_native_route_.insert(native_url);
        }
        native = false;
        url = get_endpoint_url(persona);
        if (url.isEmpty()) {
            resp.error = no_endpoint_error(persona);
            return resp;
        }
        req_body = build_openai_request(user_message, history, false, use_tools, persona);
        http = blocking_post(url, req_body, hdr);
    }

    // See build_openai_request: this server does not take the value.
    if (!native && !http.success && http.status >= 400 && http.status < 500 && req_body.contains("reasoning_effort")) {
        QJsonObject plain = req_body;
        plain.remove("reasoning_effort");
        const auto again = blocking_post(url, plain, hdr);
        if (again.success) { // it was that, and not the key or the model
            LOG_INFO(TAG, QString("%1 refuses reasoning_effort \"none\" (HTTP %2)").arg(url).arg(http.status));
            QMutexLocker route_lock(&no_native_route_mutex_);
            no_effort_none_.insert(url);
            req_body = plain;
            http = again;
        }
    }

    if (!http.success) {
        resp.error = http.error;
        return resp;
    }

    auto doc = QJsonDocument::fromJson(http.body);
    if (doc.isNull()) {
        resp.error = "Failed to parse response JSON";
        return resp;
    }
    QJsonObject rj = doc.object();

    // ── Extract content by provider ──────────────────────────────────────

    if (native) {
        // {"message":{"role":"assistant","content":"..."},"done_reason":"stop",
        //  "prompt_eval_count":N,"eval_count":M}
        const QJsonObject msg = rj["message"].toObject();
        resp.content = msg["content"].toString();
        resp.prompt_tokens = rj["prompt_eval_count"].toInt();
        resp.completion_tokens = rj["eval_count"].toInt();
        resp.total_tokens = resp.prompt_tokens + resp.completion_tokens;
        if (resp.content.trimmed().isEmpty()) {
            // Say which of the two it was. "length" means the answer did not
            // fit; anything else means the model genuinely returned nothing,
            // and the two want opposite fixes.
            const QString why = rj["done_reason"].toString();
            resp.error = why == QLatin1String("length")
                             ? QStringLiteral("model hit the output limit before answering "
                                              "(%1 tokens)")
                                   .arg(resp.completion_tokens)
                             : QStringLiteral("model returned an empty message (done_reason=%1)")
                                   .arg(why.isEmpty() ? QStringLiteral("none") : why);
            LOG_WARN(TAG, "Ollama native: " + resp.error);
            return resp;
        }
        resp.success = true;
        return resp;
    }

    if (eff_provider(persona) == "anthropic") {
        QJsonArray content = rj["content"].toArray();
        QString stop_reason = rj["stop_reason"].toString();

        // Check for tool_use blocks
        if (stop_reason == "tool_use") {
            LOG_INFO(TAG, "Anthropic requested tool_use");

            // Build follow-up messages: original + assistant turn + tool results
            QJsonArray loop_msgs;
            // system is top-level in Anthropic, not in messages
            for (const auto& h : history)
                if (h.role != "system")
                    loop_msgs.append(QJsonObject{{"role", h.role}, {"content", h.content}});
            loop_msgs.append(QJsonObject{{"role", "user"}, {"content", user_message}});
            // Assistant message with the tool_use content blocks
            loop_msgs.append(QJsonObject{{"role", "assistant"}, {"content", content}});

            // Execute each tool_use block and collect results
            QJsonArray tool_results;
            for (const auto& block_val : content) {
                QJsonObject block = block_val.toObject();
                if (block["type"].toString() != "tool_use")
                    continue;
                QString tool_id = block["id"].toString();
                QString tool_name = block["name"].toString();
                QJsonObject input = block["input"].toObject();

                LOG_INFO(TAG, "Executing Anthropic tool: " + tool_name);
                auto tr = run_tool(tool_name, input);
                tool_results.append(QJsonObject{
                    {"type", "tool_result"},
                    {"tool_use_id", tool_id},
                    {"content", QString::fromUtf8(QJsonDocument(tr.to_json()).toJson(QJsonDocument::Compact))}});
            }

            // Follow-up: user turn with tool_result blocks
            loop_msgs.append(QJsonObject{{"role", "user"}, {"content", tool_results}});

            // Build follow-up request (no tools to avoid infinite loop)
            QJsonObject fu;
            fu["model"] = eff_model(persona);
            fu["messages"] = loop_msgs;
            fu["max_tokens"] = resolved_max_tokens(persona);
            // Temperature intentionally omitted — Anthropic default.
            fu["system"] =
                with_history_system(compose_system_prompt(persona, /*with_tools=*/false, /*with_suffix=*/true), history);

            auto fu_http = blocking_post(url, fu, hdr);
            if (fu_http.success) {
                auto fu_doc = QJsonDocument::fromJson(fu_http.body);
                if (!fu_doc.isNull())
                    resp.content = extract_anthropic_content_text(fu_doc.object()["content"].toArray());
            } else {
                resp.error = "Anthropic tool follow-up failed: " + fu_http.error;
                return resp;
            }
        } else {
            // Normal text response — concatenate all text blocks. Thinking is
            // not an answer; an empty result is reported below.
            resp.content = extract_anthropic_content_text(content);
        }

    } else if (eff_provider(persona) == "gemini" || eff_provider(persona) == "google") {
        QJsonArray cands = rj["candidates"].toArray();
        if (!cands.isEmpty()) {
            QJsonArray parts = cands[0].toObject()["content"].toObject()["parts"].toArray();

            // Check for functionCall parts (Gemini tool use)
            bool has_function_calls = false;
            for (const auto& part_val : parts) {
                if (part_val.toObject().contains("functionCall")) {
                    has_function_calls = true;
                    break;
                }
            }

            if (has_function_calls) {
                LOG_INFO(TAG, "Gemini requested function call(s)");
                // Execute each tool call and build matching functionResponse parts.
                // Gemini's multi-turn contract: user turn → model turn with functionCall
                // parts → user turn with functionResponse parts (NOT plain text).
                QJsonArray fn_response_parts;
                for (const auto& part_val : parts) {
                    QJsonObject part = part_val.toObject();
                    if (!part.contains("functionCall"))
                        continue;
                    QJsonObject fc = part["functionCall"].toObject();
                    QString fn_name = fc["name"].toString();
                    QJsonObject fn_args = fc["args"].toObject();

                    LOG_INFO(TAG, "Executing Gemini tool: " + fn_name);
                    auto tr = run_tool(fn_name, fn_args);

                    // Build a JSON response object. Gemini requires response to be an
                    // object (string values are wrapped under a key).
                    QJsonObject response_obj;
                    if (!tr.data.isNull() && !tr.data.isUndefined() && tr.data.isObject())
                        response_obj = tr.data.toObject();
                    else if (!tr.message.isEmpty())
                        response_obj["result"] = tr.message;
                    else
                        response_obj = tr.to_json();

                    fn_response_parts.append(
                        QJsonObject{{"functionResponse", QJsonObject{{"name", fn_name}, {"response", response_obj}}}});
                }

                if (!fn_response_parts.isEmpty()) {
                    // Rebuild contents: prior history + original user + model(functionCall) + user(functionResponse)
                    QJsonArray fu_contents;
                    for (const auto& m : history) {
                        if (m.role == "system")
                            continue;
                        QString role = (m.role == "assistant") ? "model" : "user";
                        fu_contents.append(
                            QJsonObject{{"role", role}, {"parts", QJsonArray{QJsonObject{{"text", m.content}}}}});
                    }
                    fu_contents.append(
                        QJsonObject{{"role", "user"}, {"parts", QJsonArray{QJsonObject{{"text", user_message}}}}});
                    fu_contents.append(
                        QJsonObject{{"role", "model"}, {"parts", parts}}); // echo the functionCall parts verbatim
                    fu_contents.append(QJsonObject{{"role", "user"}, {"parts", fn_response_parts}});

                    QJsonObject fu_body;
                    fu_body["contents"] = fu_contents;
                    QJsonObject gen_cfg;
                    // Temperature intentionally omitted — Gemini default.
                    gen_cfg["maxOutputTokens"] = resolved_max_tokens(persona);
                    fu_body["generationConfig"] = gen_cfg;
                    fu_body["systemInstruction"] = QJsonObject{
                        {"parts", QJsonArray{QJsonObject{
                                      {"text", with_history_system(compose_system_prompt(persona, false,
                                                                                         /*with_suffix=*/true),
                                                                   history)}}}}};

                    auto fu = blocking_post(url, fu_body, hdr);
                    if (fu.success) {
                        auto fu_doc = QJsonDocument::fromJson(fu.body);
                        if (!fu_doc.isNull()) {
                            QJsonArray fu_cands = fu_doc.object()["candidates"].toArray();
                            if (!fu_cands.isEmpty())
                                resp.content = extract_gemini_parts_text(
                                    fu_cands[0].toObject()["content"].toObject()["parts"].toArray());
                        }
                    }
                    if (resp.content.isEmpty()) {
                        // Fallback: render function responses as readable text
                        QString fallback;
                        for (const auto& pv : fn_response_parts) {
                            QJsonObject fr = pv.toObject()["functionResponse"].toObject();
                            QString fn_name = fr["name"].toString();
                            int sep = fn_name.indexOf("__");
                            QString short_name = (sep >= 0) ? fn_name.mid(sep + 2) : fn_name;
                            fallback += "\n**Tool: " + short_name + "**\n" +
                                        QString::fromUtf8(
                                            QJsonDocument(fr["response"].toObject()).toJson(QJsonDocument::Compact))
                                            .left(4000) +
                                        "\n";
                        }
                        resp.content = fallback;
                    }
                }
            } else {
                // Normal text response — concatenate all text parts (thought
                // parts excluded; an empty result is reported below).
                resp.content = extract_gemini_parts_text(parts);
            }
        }

    } else {
        // OpenAI-compatible — check for tool calls
        QJsonArray choices = rj["choices"].toArray();
        if (!choices.isEmpty()) {
            QJsonObject msg = choices[0].toObject()["message"].toObject();
            QJsonArray tcs = msg["tool_calls"].toArray();

            if (!tcs.isEmpty()) {
                LOG_INFO(TAG, QString("LLM requested %1 tool calls").arg(tcs.size()));

                // Build initial messages array for tool loop
                QJsonArray loop_msgs;
                loop_msgs.append(QJsonObject{
                    {"role", "system"},
                    {"content", with_history_system(
                                    compose_system_prompt(persona, /*with_tools=*/true, /*with_suffix=*/true), history)}});
                for (const auto& h : history)
                    if (h.role != QLatin1String("system"))
                        loop_msgs.append(QJsonObject{{"role", h.role}, {"content", h.content}});
                loop_msgs.append(QJsonObject{{"role", "user"}, {"content", user_message}});
                loop_msgs.append(msg); // assistant message with tool_calls

                // Execute tool calls and append results
                for (const auto& tc_val : tcs) {
                    QJsonObject tc = tc_val.toObject();
                    QString call_id = tc["id"].toString();
                    QString fn_name = tc["function"].toObject()["name"].toString();
                    QJsonObject fn_args =
                        QJsonDocument::fromJson(tc["function"].toObject()["arguments"].toString("{}").toUtf8())
                            .object();

                    LOG_INFO(
                        TAG,
                        QString("Executing tool: %1 args=%2")
                            .arg(fn_name,
                                 QString::fromUtf8(QJsonDocument(fn_args).toJson(QJsonDocument::Compact)).left(200)));
                    auto tr = run_tool(fn_name, fn_args);
                    LOG_INFO(TAG,
                             QString("Tool %1 -> %2 (msg=%3 err=%4)")
                                 .arg(fn_name, tr.success ? "OK" : "FAIL", tr.message.left(120), tr.error.left(120)));
                    loop_msgs.append(QJsonObject{
                        {"role", "tool"},
                        {"tool_call_id", call_id},
                        {"content", QString::fromUtf8(QJsonDocument(tr.to_json()).toJson(QJsonDocument::Compact))}});
                }

                resp = do_tool_loop(loop_msgs, url, hdr, persona);
                parse_usage(resp, rj, eff_provider(persona));
                return resp;

            } else {
                // Normal text response — helper handles plain content, reasoning
                // models (kimi-k2.x / deepseek-reasoner), content-as-parts arrays,
                // and refusal messages in one place.
                resp.content = extract_openai_message_text(msg);
            }
        }
    }

    // ── Detect text-based tool calls ────────────────────────────────────
    // Some models (e.g. minimax, certain OpenRouter models) don't use the
    // structured tool_calls field. Instead they emit tool invocations as
    // XML or custom markup in the text response. Detect these patterns and
    // execute the tools, then ask the LLM to summarize the results.
    if (!resp.content.isEmpty()) {
        LOG_INFO(TAG, "Checking response for text-based tool calls, content starts with: " + resp.content.left(120));
        auto text_tool_result = try_extract_and_execute_text_tool_calls(resp.content, user_message, url, hdr, history, persona);
        if (text_tool_result.has_value()) {
            resp = text_tool_result.value();
            if (resp.success)
                return resp;
        }
    }

    parse_usage(resp, rj, eff_provider(persona));
    if (resp.content.trimmed().isEmpty()) {
        resp.error = no_answer_error(response_finish_reason(rj));
        LOG_WARN(TAG, resp.error);
        return resp;
    }
    resp.success = true;
    return resp;
}

// ============================================================================
// Tool-call follow-up loop (OpenAI-compatible)
// ============================================================================

LlmResponse LlmService::do_tool_loop(QJsonArray loop_messages, const QString& url,
                                     const QMap<QString, QString>& headers, const PersonaScope& persona) {
    LlmResponse resp;
    // 15 rounds covers complex agentic workflows (multi-step research →
    // template → fill → polish). Each round can contain many parallel
    // tool calls so this isn't 15 tool calls — it's 15 reasoning steps.
    static constexpr int MAX_ROUNDS = 15;
    LOG_INFO(TAG, QString("TOOL LOOP: starting (max %1 rounds, model=%2)").arg(MAX_ROUNDS).arg(eff_model(persona)));

    for (int round = 0; round < MAX_ROUNDS; ++round) {
        QJsonObject fu;
        fu["model"] = eff_model(persona);
        fu["messages"] = loop_messages;
        // Temperature intentionally omitted — provider default.
        set_openai_max_tokens(fu, persona);
        set_engine_fields(fu, persona, /*with_tools=*/true);

        QJsonArray tools = mcp::McpService::instance().format_tools_for_openai(resolve_tool_globs(persona));
        if (!tools.isEmpty())
            fu["tools"] = tools;

        auto http = blocking_post(url, fu, headers);
        if (!http.success) {
            resp.error = "Tool follow-up failed: " + http.error;
            return resp;
        }

        auto doc = QJsonDocument::fromJson(http.body);
        if (doc.isNull()) {
            resp.error = "Parse error in tool follow-up";
            return resp;
        }
        QJsonObject rj = doc.object();

        QJsonArray choices = rj["choices"].toArray();
        if (choices.isEmpty()) {
            resp.error = "No choices in tool follow-up";
            return resp;
        }

        QJsonObject msg = choices[0].toObject()["message"].toObject();
        QJsonArray tcs = msg["tool_calls"].toArray();

        if (!tcs.isEmpty()) {
            // Another round
            loop_messages.append(msg);
            for (const auto& tc_val : tcs) {
                QJsonObject tc = tc_val.toObject();
                QString cid = tc["id"].toString();
                QString fname = tc["function"].toObject()["name"].toString();
                QJsonObject fa =
                    QJsonDocument::fromJson(tc["function"].toObject()["arguments"].toString("{}").toUtf8()).object();

                LOG_INFO(TAG, QString("TOOL LOOP r%1: executing %2 args=%3")
                                  .arg(round)
                                  .arg(fname,
                                       QString::fromUtf8(QJsonDocument(fa).toJson(QJsonDocument::Compact)).left(200)));
                auto tr = run_tool(fname, fa);
                LOG_INFO(TAG, QString("TOOL LOOP r%1: %2 -> %3 (msg=%4 err=%5)")
                                  .arg(round)
                                  .arg(fname, tr.success ? "OK" : "FAIL", tr.message.left(120), tr.error.left(120)));
                loop_messages.append(QJsonObject{
                    {"role", "tool"},
                    {"tool_call_id", cid},
                    {"content", QString::fromUtf8(QJsonDocument(tr.to_json()).toJson(QJsonDocument::Compact))}});
            }
            continue;
        }

        // Final text response
        resp.content = extract_openai_message_text(msg);
        parse_usage(resp, rj, eff_provider(persona));
        resp.success = !resp.content.trimmed().isEmpty();
        if (!resp.success)
            resp.error = no_answer_error(choices[0].toObject()["finish_reason"].toString());
        LOG_INFO(TAG, QString("TOOL LOOP: finished after %1 round(s) — %2 chars of text")
                          .arg(round + 1)
                          .arg(resp.content.length()));
        return resp;
    }

    // Max rounds exhausted. The user would see an empty bubble. Force one
    // final non-tool turn so the model summarizes whatever it accomplished
    // so the chat doesn't go silent.
    LOG_WARN(TAG, "TOOL LOOP: exceeded max rounds — forcing summary turn (no tools)");
    {
        // Append a synthetic nudge instructing the model to wrap up. A user
        // turn, not a system one: a system message after the first is refused
        // by single-leading-system chat templates (see with_history_system).
        loop_messages.append(
            QJsonObject{{"role", "user"},
                        {"content", "You have used your tool-call budget. Reply now with a final answer to the user "
                                    "summarizing what you accomplished and what (if anything) is incomplete. Do not "
                                    "request any more tools."}});

        QJsonObject fu;
        fu["model"] = eff_model(persona);
        fu["messages"] = loop_messages;
        set_openai_max_tokens(fu, persona);
        set_engine_fields(fu, persona, /*with_tools=*/false);
        // Deliberately omit the tools field so the model is forced to produce text.

        auto http = blocking_post(url, fu, headers);
        if (http.success) {
            auto doc = QJsonDocument::fromJson(http.body);
            if (!doc.isNull()) {
                QJsonObject rj = doc.object();
                QJsonArray choices = rj["choices"].toArray();
                if (!choices.isEmpty()) {
                    QJsonObject msg = choices[0].toObject()["message"].toObject();
                    resp.content = extract_openai_message_text(msg);
                    parse_usage(resp, rj, eff_provider(persona));
                    resp.success = !resp.content.isEmpty();
                    LOG_INFO(TAG, QString("TOOL LOOP: summary fallback produced %1 chars").arg(resp.content.length()));
                    if (resp.success)
                        return resp;
                }
            }
        }
    }
    resp.error = "Tool call loop exceeded maximum rounds";
    return resp;
}

// ============================================================================
// Text-based tool call extraction
// ============================================================================
// Models that don't support structured tool_calls (e.g. minimax, some
// OpenRouter models) may emit tool invocations as XML/text markup in their
// response. This method detects common patterns and executes the tools.

std::optional<LlmResponse> LlmService::try_extract_and_execute_text_tool_calls(const QString& content,
                                                                               const QString& user_message,
                                                                               const QString& url,
                                                                               const QMap<QString, QString>& headers,
                                                                               const std::vector<ConversationMessage>& history,
                                                                               const PersonaScope& persona) {

    // ── Pattern 1: <tool_call>{"name":"...", "arguments":{...}}</tool_call>
    // ── Pattern 2: <invoke name="..." args='{"key":"val"}'>
    // ── Pattern 3: minimax:tool_call  CONTENT /minimax:tool_call
    // ── Pattern 4: ```tool_call\n{"name":"...", "arguments":{...}}\n```
    // ── Pattern 5: function_name(arg1, arg2) style calls embedded in text

    struct TextToolCall {
        QString name;
        QJsonObject args;
    };
    std::vector<TextToolCall> calls;

    LOG_INFO(TAG, "Checking for text-based tool calls in response (" + QString::number(content.length()) + " chars)");

    // --- Pattern 1: XML <tool_call> blocks (without namespace prefix) ---
    {
        static const QRegularExpression rx("<tool_call>\\s*(\\{[\\s\\S]*?\\})\\s*</tool_call>",
                                           QRegularExpression::MultilineOption |
                                               QRegularExpression::DotMatchesEverythingOption);
        auto it = rx.globalMatch(content);
        while (it.hasNext()) {
            auto m = it.next();
            auto doc = QJsonDocument::fromJson(m.captured(1).toUtf8());
            if (doc.isObject()) {
                QJsonObject obj = doc.object();
                QString name = obj["name"].toString();
                if (name.isEmpty())
                    name = obj["function"].toString();
                QJsonObject args = obj["arguments"].toObject();
                if (args.isEmpty() && obj["arguments"].isString())
                    args = QJsonDocument::fromJson(obj["arguments"].toString().toUtf8()).object();
                if (!name.isEmpty())
                    calls.push_back({name, args});
            }
        }
    }

    // --- Pattern 2: <invoke name="..."> with <parameter> children or JSON body ---
    // Handles formats like:
    //   <invoke name="tool">{"key":"val"}</invoke>
    //   <invoke name="tool"><parameter name="key">value</parameter></invoke>
    //   <minimax:tool_call><invoke name="tool"><parameter ...>...</invoke></minimax:tool_call>
    if (calls.empty()) {
        static const QRegularExpression rx_invoke("<invoke\\s+name=\"([^\"]+)\"[^>]*>([\\s\\S]*?)</invoke>",
                                                  QRegularExpression::MultilineOption |
                                                      QRegularExpression::DotMatchesEverythingOption);
        static const QRegularExpression rx_param("<parameter\\s+name=\"([^\"]+)\"[^>]*>([\\s\\S]*?)</parameter>",
                                                 QRegularExpression::MultilineOption |
                                                     QRegularExpression::DotMatchesEverythingOption);

        LOG_INFO(TAG, "Pattern 2: invoke regex valid=" + QString(rx_invoke.isValid() ? "yes" : "no"));
        auto dbg_match = rx_invoke.match(content);
        LOG_INFO(TAG, "Pattern 2: hasMatch=" + QString(dbg_match.hasMatch() ? "yes" : "no"));

        auto it = rx_invoke.globalMatch(content);
        while (it.hasNext()) {
            auto m = it.next();
            QString name = m.captured(1);
            QString body = m.captured(2).trimmed();
            QJsonObject args;

            // Try parsing <parameter> children first
            auto pit = rx_param.globalMatch(body);
            bool has_params = false;
            while (pit.hasNext()) {
                auto pm = pit.next();
                QString pname = pm.captured(1);
                QString pval = pm.captured(2).trimmed();
                has_params = true;

                // Try to parse value as JSON (for arrays/objects)
                auto pdoc = QJsonDocument::fromJson(pval.toUtf8());
                if (!pdoc.isNull()) {
                    if (pdoc.isArray())
                        args[pname] = pdoc.array();
                    else if (pdoc.isObject())
                        args[pname] = pdoc.object();
                    else
                        args[pname] = pval;
                } else {
                    args[pname] = pval;
                }
            }

            // Fallback: try body as JSON object (no <parameter> tags)
            if (!has_params && !body.isEmpty()) {
                auto jdoc = QJsonDocument::fromJson(body.toUtf8());
                if (jdoc.isObject())
                    args = jdoc.object();
            }

            if (!name.isEmpty())
                calls.push_back({name, args});
        }
    }

    // --- Pattern 3: minimax:tool_call ... /minimax:tool_call or similar ---
    if (calls.empty()) {
        // Match patterns like "minimax:tool_call CONTENT /minimax:tool_call"
        // or "tool_call: CONTENT /tool_call" — generic vendor-prefixed tool calls
        static const QRegularExpression rx("(?:\\w+:)?tool_call\\s+([\\s\\S]*?)\\s*/(?:\\w+:)?tool_call",
                                           QRegularExpression::MultilineOption);
        auto it = rx.globalMatch(content);
        while (it.hasNext()) {
            auto m = it.next();
            QString body = m.captured(1).trimmed();

            // Try as JSON first
            auto doc = QJsonDocument::fromJson(body.toUtf8());
            if (doc.isObject()) {
                QJsonObject obj = doc.object();
                QString name = obj["name"].toString();
                if (name.isEmpty())
                    name = obj["function"].toString();
                QJsonObject args = obj["arguments"].toObject();
                if (args.isEmpty() && obj["arguments"].isString())
                    args = QJsonDocument::fromJson(obj["arguments"].toString().toUtf8()).object();
                if (!name.isEmpty()) {
                    calls.push_back({name, args});
                    continue;
                }
            }

            // Not JSON — treat as raw SQL/command from the model.
            // Look for a function name prefix like "query  SELECT ..."
            // In the user's case: "minimax:tool_call   SELECT ... /minimax:tool_call"
            // This is the model trying to emit a raw SQL query for an external tool.
            // We need to find the right tool to route this to.
            // Check if there's a tool whose name contains "query" in external servers
            auto all_tools = mcp::McpService::instance().get_all_tools();
            for (const auto& tool : all_tools) {
                if (tool.is_internal)
                    continue;
                // Match tools that accept a "query" or "sql" parameter
                QJsonObject schema = tool.input_schema;
                QJsonObject props = schema["properties"].toObject();
                for (auto pit = props.constBegin(); pit != props.constEnd(); ++pit) {
                    QString key = pit.key().toLower();
                    if (key == "query" || key == "sql" || key == "statement") {
                        QString fn_name = tool.server_id + "__" + tool.name;
                        QJsonObject args;
                        args[pit.key()] = body;
                        calls.push_back({fn_name, args});
                        break;
                    }
                }
                if (!calls.empty())
                    break;
            }
        }
    }

    // --- Pattern 4: ```tool_call\n...\n``` code blocks ---
    if (calls.empty()) {
        static const QRegularExpression rx("```tool_call\\s*\\n([\\s\\S]*?)\\n\\s*```",
                                           QRegularExpression::MultilineOption);
        auto it = rx.globalMatch(content);
        while (it.hasNext()) {
            auto m = it.next();
            auto doc = QJsonDocument::fromJson(m.captured(1).trimmed().toUtf8());
            if (doc.isObject()) {
                QJsonObject obj = doc.object();
                QString name = obj["name"].toString();
                QJsonObject args = obj["arguments"].toObject();
                if (args.isEmpty() && obj["arguments"].isString())
                    args = QJsonDocument::fromJson(obj["arguments"].toString().toUtf8()).object();
                if (!name.isEmpty())
                    calls.push_back({name, args});
            }
        }
    }

    if (calls.empty())
        return std::nullopt;

    LOG_INFO(TAG, QString("Detected %1 text-based tool call(s) in response").arg(calls.size()));

    // Execute each detected tool call
    QString tool_results;
    for (const auto& tc : calls) {
        LOG_INFO(TAG, "Executing text-detected tool: " + tc.name);
        auto tr = run_tool(tc.name, tc.args);

        QString result_content;
        if (!tr.message.isEmpty())
            result_content = tr.message;
        else if (!tr.data.isNull() && !tr.data.isUndefined())
            result_content =
                QString::fromUtf8(QJsonDocument(tr.data.toObject()).toJson(QJsonDocument::Compact)).left(4000);
        else
            result_content = QString::fromUtf8(QJsonDocument(tr.to_json()).toJson(QJsonDocument::Compact)).left(4000);

        int sep = tc.name.indexOf("__");
        QString short_name = (sep >= 0) ? tc.name.mid(sep + 2) : tc.name;
        tool_results += "\n**Tool: " + short_name + "**\n" + result_content + "\n";
    }

    if (tool_results.isEmpty())
        return std::nullopt;

    // Build follow-up request asking the LLM to summarize the tool results
    LlmResponse resp;
    QString follow_prompt = "The user asked: \"" + user_message +
                            "\"\n\n"
                            "I executed the requested tool(s) and obtained these results:\n" +
                            tool_results +
                            "\n\nPlease provide a clear, concise summary of this data in natural language. "
                            "Do NOT emit any tool calls or XML markup in your response.";

    QJsonObject follow_body;
    if (eff_provider(persona) == "anthropic") {
        QJsonArray msgs;
        msgs.append(QJsonObject{{"role", "user"}, {"content", follow_prompt}});
        follow_body["model"] = eff_model(persona);
        follow_body["messages"] = msgs;
        follow_body["max_tokens"] = resolved_max_tokens(persona);
        // Temperature intentionally omitted — Anthropic default.
        follow_body["system"] = with_history_system(compose_system_prompt(persona, false, true), history);
    } else {
        // OpenAI-compatible
        QJsonArray msgs;
        msgs.append(QJsonObject{
            {"role", "system"}, {"content", with_history_system(compose_system_prompt(persona, false, true), history)}});
        msgs.append(QJsonObject{{"role", "user"}, {"content", follow_prompt}});
        follow_body["model"] = eff_model(persona);
        follow_body["messages"] = msgs;
        // Temperature intentionally omitted — provider default.
        set_openai_max_tokens(follow_body, persona);
        set_engine_fields(follow_body, persona, /*with_tools=*/false);
    }

    // No tools in follow-up to prevent infinite loop
    auto fu = blocking_post(url, follow_body, headers);
    if (!fu.success) {
        // Even if follow-up fails, return the raw tool results
        resp.content = tool_results;
        resp.success = true;
        return resp;
    }

    auto fu_doc = QJsonDocument::fromJson(fu.body);
    if (fu_doc.isNull()) {
        resp.content = tool_results;
        resp.success = true;
        return resp;
    }

    QJsonObject fu_rj = fu_doc.object();

    // Extract text from follow-up response (provider-aware)
    if (eff_provider(persona) == "anthropic") {
        resp.content = extract_anthropic_content_text(fu_rj["content"].toArray());
    } else {
        QJsonArray choices = fu_rj["choices"].toArray();
        if (!choices.isEmpty())
            resp.content = extract_openai_message_text(choices[0].toObject()["message"].toObject());
    }

    if (resp.content.isEmpty())
        resp.content = tool_results; // fallback to raw results

    resp.success = true;
    parse_usage(resp, fu_rj, eff_provider(persona));
    return resp;
}

// ============================================================================
// Streaming request (SSE)
// ============================================================================

LlmResponse LlmService::do_streaming_request(const QString& user_message,
                                             const std::vector<ConversationMessage>& history, StreamCallback on_chunk,
                                             bool use_tools, const PersonaScope& persona) {
    // Not a real stream: every provider runs the non-streaming request so the
    // full tool-call / follow-up loop works regardless of provider, and the
    // finished answer is delivered as one chunk. The old SSE reader that sat
    // behind an early return here (and rendered reasoning deltas as answer
    // text) was unreachable and has been removed; per-provider SSE with tool
    // calls would have to be written fresh.
    //
    // use_tools is the CALLER's per-request flag, threaded through verbatim.
    // It used to be forced true here while chat_streaming() mutated the shared
    // tools_enabled_ member around the call — a window in which a concurrent
    // request built with the wrong tool state. Per-request flag, no global.
    //
    // Same quota-fallback chain as chat(), so the streaming surfaces (chat
    // panes, bubble, equity AI tab) also survive a 429 — and report which
    // model actually answered.
    auto resp = request_with_fallback(user_message, history, use_tools, persona);
    if (resp.success && !resp.content.isEmpty())
        on_chunk(resp.content, false);
    on_chunk("", true);
    return resp;
}

// ============================================================================
// Token usage
// ============================================================================

void LlmService::parse_usage(LlmResponse& resp, const QJsonObject& rj, const QString& provider) {
    if (!rj.contains("usage"))
        return;
    QJsonObject u = rj["usage"].toObject();
    if (provider == "anthropic") {
        resp.prompt_tokens = u["input_tokens"].toInt();
        resp.completion_tokens = u["output_tokens"].toInt();
        resp.total_tokens = resp.prompt_tokens + resp.completion_tokens;
    } else {
        resp.prompt_tokens = u["prompt_tokens"].toInt();
        resp.completion_tokens = u["completion_tokens"].toInt();
        resp.total_tokens = u["total_tokens"].toInt();
    }
}

// ============================================================================
// Dynamic model fetching
// ============================================================================

QString LlmService::get_models_url(const QString& provider, const QString& api_key, const QString& base_url) {
    Q_UNUSED(api_key) // Auth goes via headers (see get_models_headers()), URL is provider-based.
    const QString p = provider.toLower();

    // Custom base_url
    if (!base_url.isEmpty()) {
        const QString base = normalize_llm_base(base_url);
        if (p == "anthropic")
            return base + "/v1/models?limit=1000";
        return base + "/v1/models";
    }

    if (p == "openai")
        return "https://api.openai.com/v1/models";
    if (p == "anthropic")
        return "https://api.anthropic.com/v1/models?limit=1000";
    if (p == "gemini" || p == "google") {
        // Auth goes via x-goog-api-key header (set by get_models_headers()).
        return "https://generativelanguage.googleapis.com/v1beta/models?pageSize=100";
    }
    if (p == "groq")
        return "https://api.groq.com/openai/v1/models";
    if (p == "deepseek")
        return "https://api.deepseek.com/models";
    if (p == "openrouter")
        return "https://openrouter.ai/api/v1/models";
    if (is_hearth_provider(p)) // asked before connecting, too: it is a list of names
        return normalize_llm_base(HearthService::instance().engine_base_url()) + "/v1/models";
    if (p == "xai")
        return "https://api.x.ai/v1/models";
    if (p == "kimi")
        return "https://api.moonshot.ai/v1/models";
    // minimax: no public /v1/models endpoint — fallback models used instead
    return {};
}

QMap<QString, QString> LlmService::get_models_headers(const QString& provider, const QString& api_key) {
    QMap<QString, QString> h;
    const QString p = provider.toLower();

    if (p == "anthropic") {
        if (!api_key.isEmpty())
            h["x-api-key"] = api_key;
        h["anthropic-version"] = "2023-06-01";
    } else if (p == "gemini" || p == "google") {
        // Key is in URL query param
        if (!api_key.isEmpty())
            h["x-goog-api-key"] = api_key;
    } else if (is_hearth_provider(p)) {
        // No auth needed
    } else {
        // OpenAI-compatible: OpenAI, Groq, DeepSeek, OpenRouter
        if (!api_key.isEmpty())
            h["Authorization"] = "Bearer " + api_key;
    }
    return h;
}

QStringList LlmService::parse_models_response(const QString& provider, const QByteArray& body) {
    QStringList models;
    auto doc = QJsonDocument::fromJson(body);
    if (doc.isNull() || !doc.isObject())
        return models;
    QJsonObject root = doc.object();
    const QString p = provider.toLower();

    if (p == "gemini" || p == "google") {
        // {"models": [{"name": "models/gemini-...", "supportedGenerationMethods": [...]}]}
        QJsonArray arr = root["models"].toArray();
        for (const auto& v : arr) {
            QJsonObject m = v.toObject();
            // Only include models that support generateContent
            QJsonArray methods = m["supportedGenerationMethods"].toArray();
            bool can_generate = false;
            for (const auto& method : methods) {
                if (method.toString() == "generateContent") {
                    can_generate = true;
                    break;
                }
            }
            if (!can_generate)
                continue;

            QString name = m["name"].toString();
            // Strip "models/" prefix
            if (name.startsWith("models/"))
                name = name.mid(7);
            if (!name.isEmpty())
                models.append(name);
        }
    } else if (is_hearth_provider(p)) {
        // We fetch /v1/models, which returns the OpenAI shape
        // {"data":[{"id":"..."}]} (hearth and Ollama's own /v1 endpoint both
        // serve this). Parse that first; fall back to Ollama's native
        // /api/tags shape {"models":[{"name":"..."}]} for robustness.
        for (const auto& v : root["data"].toArray()) {
            const QString id = v.toObject()["id"].toString();
            if (!id.isEmpty())
                models.append(id);
        }
        if (models.isEmpty()) {
            for (const auto& v : root["models"].toArray()) {
                const QString name = v.toObject()["name"].toString();
                if (!name.isEmpty())
                    models.append(name);
            }
        }
    } else {
        // OpenAI-compatible: OpenAI, Anthropic, Groq, DeepSeek, OpenRouter
        // {"data": [{"id": "model-id", ...}]}
        QJsonArray arr = root["data"].toArray();
        for (const auto& v : arr) {
            QString id = v.toObject()["id"].toString();
            if (!id.isEmpty())
                models.append(id);
        }
    }

    models.sort(Qt::CaseInsensitive);
    return models;
}

void LlmService::fetch_models(const QString& provider, const QString& api_key, const QString& base_url) {
    QString url = get_models_url(provider, api_key, base_url);
    if (url.isEmpty()) {
        emit models_fetched(provider, {}, "Unknown provider: " + provider);
        return;
    }

    auto headers = get_models_headers(provider, api_key);

    QPointer<LlmService> self = this;
    (void)QtConcurrent::run([self, provider, url, headers]() {
        // Blocking GET (reuse blocking_post pattern but with GET)
        QNetworkAccessManager nam;
        QNetworkRequest req{QUrl(url)};
        for (auto it = headers.constBegin(); it != headers.constEnd(); ++it)
            req.setRawHeader(it.key().toUtf8(), it.value().toUtf8());

        QNetworkReply* reply = nam.get(req);

        QEventLoop loop;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
        timer.start(15000);
        loop.exec();

        QString error;
        QStringList models;

        if (!timer.isActive()) {
            reply->abort();
            error = "Request timed out";
        } else {
            timer.stop();
            int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (reply->error() != QNetworkReply::NoError || status < 200 || status >= 300) {
                error = reply->errorString();
                if (error.isEmpty())
                    error = "HTTP " + QString::number(status);
            } else {
                models = parse_models_response(provider, reply->readAll());
                if (models.isEmpty())
                    error = "No models found";
            }
        }

        reply->deleteLater();

        if (self) {
            QMetaObject::invokeMethod(
                self,
                [self, provider, models, error]() {
                    if (self)
                        emit self->models_fetched(provider, models, error);
                },
                Qt::QueuedConnection);
        }
    });
}

// ============================================================================
// Public API
// ============================================================================

LlmResponse LlmService::chat(const QString& user_message, const std::vector<ConversationMessage>& history,
                             bool use_tools, const PersonaScope& scope) {
    PersonaScope persona;
    // Hold the mutex across the entire do_request call to prevent
    // member-config tearing under concurrent callers.
    //
    // History: chat() used to snapshot config under lock, unlock,
    // then re-write the snapshot into members and call do_request
    // unlocked.  The unlocked re-write was a race the moment a
    // second concurrent caller existed — and once Track 8 (inline
    // completion) shipped, two callers became routine (inline
    // controller fires alongside the user's send-message worker).
    // Result: torn provider / api_key / tools_enabled across the
    // two requests.
    //
    // This is an ACCEPTED design choice, not pending tech debt:
    //   - The "right" fix is a RequestConfig refactor passed through
    //     do_request + do_tool_loop + do_streaming_request + every
    //     helper they call (get_endpoint_url / get_headers /
    //     build_*_request / parse_usage / …).  Radius is ~70+ member
    //     reads across the file.
    //   - The trade-off is serialization of *concurrent* chats.  The
    //     only concurrent-chat path today is user-send + auto-fired
    //     inline completion; inline completion is off-by-default and
    //     gated on a settings flag.  Worst-case behaviour is the
    //     inline suggestion waiting for the user's send to finish —
    //     no UX regression.
    //   - If a future surface starts firing multiple concurrent
    //     chats routinely (multi-pane workspace, background agents
    //     polling), revisit and do the refactor.  Until then, the
    //     lock-held-across-network-IO cost is invisible.
    {
        QMutexLocker lock(&mutex_);
        ensure_config();
        if (provider_.isEmpty())
            return LlmResponse{.content = {}, .error = no_endpoint_error({})};
        persona = pinned(scope);
    }
    // Release mutex_ before the blocking round-trip so a long call (e.g. a slow
    // local news analysis on a QtConcurrent thread) can't freeze the UI thread,
    // which takes mutex_ in active_provider()/chat_streaming's snapshot.
    // use_tools is threaded through do_request (per-request, no global
    // tools_enabled_ mutation), so concurrent calls don't race on tool state.
    // do_request reads config members unlocked — same as do_streaming_request.
    // Quota fallback chain. A free allowance is metered per model, so running
    // one dry does not mean the provider is unusable — a smaller sibling on the
    // same key normally answers, and a local provider always does. Walking the
    // chain turns "AI unavailable" into a slightly weaker answer, which is the
    // better failure for every surface here.
    //
    // Only 429 advances the chain: a 400 or a bad key fails identically on the
    // next model, and retrying would just spend more of someone else's budget.
    // do_streaming_request routes through here too, so both paths inherit it.
    return request_with_fallback(user_message, history, use_tools, persona);
}

// A request keeps the provider it began with through all its rounds: choosing
// another meanwhile — in Settings, or a tool it calls — is for the next one, not
// for its next round, which would take the new model to the old address.
PersonaScope LlmService::pinned(PersonaScope p) const {
    // Called with mutex_ held
    if (p.model.isEmpty())
        p.model = model_;
    if (p.provider.isEmpty()) {
        p.provider = provider_;
        p.api_key = api_key_;
        p.base_url = base_url_;
    }
    return p;
}

LlmResponse LlmService::request_with_fallback(const QString& user_message,
                                              const std::vector<ConversationMessage>& history, bool use_tools,
                                              const PersonaScope& persona) {
    PersonaScope target = persona;
    const QString requested_model = eff_model(persona);
    EvidenceScope evidence; // tool results of every attempt below
    LlmResponse resp = do_request(user_message, history, use_tools, target);
    for (int hop = 0; hop < kMaxQuotaHops && is_quota_exhausted(resp); ++hop) {
        const PersonaScope next = next_quota_fallback(target);
        if (next.provider.isEmpty() && next.model.isEmpty()) {
            LOG_WARN(TAG, "quota exhausted and no fallback target remains");
            break;
        }
        LOG_INFO(TAG, QString("quota exhausted on %1/%2 — falling back to %3/%4")
                          .arg(eff_provider(target), eff_model(target), next.provider, next.model));
        target = next;
        resp = do_request(user_message, history, use_tools, target);
    }
    // Record who actually answered, so the UI can label the reply with the
    // model that produced it rather than the one that was configured.
    resp.provider_used = eff_provider(target);
    resp.model_used = eff_model(target);
    resp.requested_model = requested_model;
    resp.fell_back = resp.provider_used.compare(eff_provider(persona), Qt::CaseInsensitive) != 0 ||
                     resp.model_used != requested_model;
    if (persona.ground_numbers && resp.success && !resp.content.isEmpty())
        ground_reply(resp, user_message, history, use_tools, target, evidence.collected);
    return resp;
}

// A model may quote a figure, never originate one (NumberGrounding.h). This is
// the one place every reply passes — chat() and the streaming path both come
// through request_with_fallback — so no surface can forget to apply it.
void LlmService::ground_reply(LlmResponse& resp, const QString& user_message,
                              const std::vector<ConversationMessage>& history, bool use_tools,
                              const PersonaScope& target, QStringList& tool_results) {
    const int year = QDate::currentDate().year();
    auto evidence_now = [&]() {
        grounding::Evidence ev(year);
        // Everything the model was shown. The system prompt carries the date
        // line and the user's view; tool results carry the data.
        ev.add(compose_system_prompt(target, use_tools, /*with_suffix=*/true));
        for (const auto& m : history)
            ev.add(m.content);
        ev.add(user_message);
        for (const QString& t : tool_results)
            ev.add(t);
        return ev;
    };
    // A leaked reasoning trace is not the answer: its numbers are neither
    // shown as claims nor worth a retry. Check what the reader will see.
    const QString visible = strip_think_traces(resp.content);
    grounding::Result checked = grounding::enforce(visible, evidence_now(), year);
    // One chance to answer properly before figures are cut: told exactly which
    // ones could not be traced, a model usually restates them from the data or
    // says they are unavailable — a better answer than one with holes.
    //
    // Only for a request that ran NO tool, and the retry itself runs without
    // tools: a second pass with tools attached could repeat a side effect the
    // first already had (a paper order, a watchlist entry, a note).
    if (!checked.removed.isEmpty() && tool_results.isEmpty()) {
        LOG_INFO(TAG, QString("grounding: %1 of %2 figures untraceable (%3) — one corrective retry")
                          .arg(checked.removed.size())
                          .arg(checked.checked)
                          .arg(checked.removed.join(QStringLiteral(", ")).left(200)));
        std::vector<ConversationMessage> h2 = history;
        h2.push_back({QStringLiteral("user"), user_message});
        h2.push_back({QStringLiteral("assistant"), visible});
        const QString fix =
            QStringLiteral("These figures in your answer are not in the material you were given: %1. "
                           "Give the same answer again in the same format, using only figures from that "
                           "material. Where a figure is not available, say so in words or leave it out — "
                           "do not replace it with another number.")
                .arg(checked.removed.join(QStringLiteral(", ")));
        LlmResponse again = do_request(fix, h2, /*use_tools=*/false, target);
        if (again.success && !again.content.isEmpty()) {
            const QString visible2 = strip_think_traces(again.content);
            grounding::Result c2 = grounding::enforce(visible2, evidence_now(), year);
            if (c2.removed.size() < checked.removed.size())
                checked = c2;
            resp.prompt_tokens += again.prompt_tokens;
            resp.completion_tokens += again.completion_tokens;
            resp.total_tokens += again.total_tokens;
        }
    }
    resp.figures_checked = checked.checked;
    resp.figures_removed = checked.removed;
    if (checked.removed.isEmpty())
        return;
    LOG_WARN(TAG, QString("grounding: removed %1 untraceable figure(s): %2")
                      .arg(checked.removed.size())
                      .arg(checked.removed.join(QStringLiteral(", ")).left(300)));
    // The reasoning trace goes with the unchecked text it belonged to.
    resp.content = checked.text;
    // JSON is consumed by a parser, not read: no footnote.
    if (!checked.json && target.grounding_note)
        resp.content += grounding::footnote(int(checked.removed.size()));
}

void LlmService::chat_streaming(const QString& user_message, const std::vector<ConversationMessage>& history,
                                StreamCallback on_chunk, bool use_tools, const PersonaScope& scope,
                                CompletionCallback on_done) {
    // Load config and fail fast when no provider is set. Which provider, model,
    // key and address the request uses is decided here (pinned); the worker
    // reads the rest of the config (limits, tools) unlocked, as chat() does —
    // see the ACCEPTED-design block there.
    QString error;
    PersonaScope persona;
    {
        QMutexLocker lock(&mutex_);
        ensure_config();
        if (provider_.isEmpty())
            error = no_endpoint_error({});
        else
            persona = pinned(scope);
    }

    if (!error.isEmpty()) {
        on_chunk("", true);
        LlmResponse err{.content = {}, .error = error};
        // Per-call delivery when provided (scoped to the caller); else the
        // legacy broadcast signal. We're on the caller's (UI) thread here.
        if (on_done)
            on_done(err);
        else
            emit finished_streaming(err);
        return;
    }

    // Copy history for lambda capture
    std::vector<ConversationMessage> history_copy = history;

    QPointer<LlmService> self = this;
    // Phase 9: shadow-publish every stream chunk to the DataHub under a
    // per-stream session id. Subscribers (future observer panels, LLM
    // diagnostics, agent MCP bridges) can tail `llm:session:*:stream`
    // without being wired into the original caller. Push-only, coalesced
    // at the policy layer so a token firehose doesn't spam subscribers.
    const QString stream_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QString stream_topic = QStringLiteral("llm:session:") + stream_id + QStringLiteral(":stream");
    // One-shot pattern registration — LlmService is not a Producer (no
    // pull semantics), just a publisher. The policy caps cached state
    // and applies coalescing across the topic family.
    [[maybe_unused]] static bool policy_once = []() {
        auto& hub = finterm::datahub::DataHub::instance();
        finterm::datahub::TopicPolicy policy;
        policy.push_only = true;
        policy.coalesce_within_ms = 50;
        policy.ttl_ms = 5 * 60 * 1000;
        hub.set_policy_pattern(QStringLiteral("llm:session:*"), policy);
        LOG_INFO("LlmService", "Registered DataHub policy for llm:session:*");
        return true;
    }();
    // Guard on_chunk: if LlmService is destroyed before a chunk arrives,
    // skip the callback entirely rather than invoking into a dead context.
    StreamCallback guarded_chunk = [self, on_chunk, stream_id, stream_topic](const QString& chunk, bool done) {
        if (!self)
            return;
        on_chunk(chunk, done);
        QJsonObject payload{
            {"session_id", stream_id},
            {"chunk", chunk},
            {"done", done},
        };
        auto& hub = finterm::datahub::DataHub::instance();
        hub.publish(stream_topic, QVariant(payload));
        if (done) {
            // Retire the per-session topic; subscribers remain attached
            // but cached state is discarded. Phase 9.
            hub.retire_topic(stream_topic);
        }
    };
    (void)QtConcurrent::run([self, user_message, history_copy, guarded_chunk, use_tools, persona, on_done]() {
        if (!self)
            return;

        // use_tools rides the call, not the shared config. The old code
        // flipped tools_enabled_ off and back around this request, so a
        // concurrent tool-using chat built during a no-tools call (the
        // bubble, a one-shot) silently lost its tools.
        auto resp = self->do_streaming_request(user_message, history_copy, guarded_chunk, use_tools, persona);

        if (self) {
            QMetaObject::invokeMethod(
                self,
                [self, resp, on_done]() {
                    if (!self)
                        return;
                    // Deliver to the originating caller only (no cross-pane
                    // broadcast) when it supplied a completion callback;
                    // otherwise fall back to the legacy global signal.
                    if (on_done)
                        on_done(resp);
                    else
                        emit self->finished_streaming(resp);
                },
                Qt::QueuedConnection);
        }
    });
}

} // namespace finterm::ai_chat
