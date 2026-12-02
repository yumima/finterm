#pragma once
// LlmService.h — Multi-provider LLM API client (Qt port)
// Supports OpenAI-compatible APIs (OpenAI, Groq, DeepSeek, OpenRouter, Ollama),
// Anthropic, Google Gemini, and the local engine (hearth).
// Streaming via QNetworkReply::readyRead + SSE parsing.

#include "core/result/Result.h"
#include "storage/repositories/LlmProfileRepository.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QMutex>
#include <QNetworkAccessManager>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>
#include <vector>

namespace finterm::ai_chat {

// ── Provider helpers ──────────────────────────────────────────────────────────

/// True for the local gateway, under either name.
///
/// "ollama" was the original id and is wrong: hearth is the provider — the
/// OpenAI-compatible gateway on 127.0.0.1:11435 — and Ollama is one engine it
/// drives behind that. Calling the provider "ollama" made the Models tab read
/// as though finterm talked to Ollama directly, and cost a real bug when a
/// model field was filled in with "hearth" because that is what the provider
/// actually is.
///
/// "hearth" is canonical from here; "ollama" stays accepted so existing config
/// rows, saved profiles and any path still using the old name keep resolving.
inline bool is_hearth_provider(const QString& provider) {
    const QString p = provider.toLower();
    return p == QStringLiteral("hearth") || p == QStringLiteral("ollama");
}

inline bool provider_requires_api_key(const QString& provider) {
    return !is_hearth_provider(provider);
}

/// "true" lets a chat with tools use hearth's web search; anything else does
/// not. Off unless the user turns it on (Settings > AI Config).
inline constexpr const char* kWebSearchSetting = "hearth.web_search";

/// Map a provider string to its target agent runtime (R1, R3).
///   "anthropic" → "anthropic"     (Claude Agent SDK path)
///   "hearth"/"ollama" → "local"         (minimal OpenAI-compatible loop)
///   anything else → "external"    (dormant adapters per R2; legacy
///                                  config rows continue to load but
///                                  no agent dispatch is wired)
inline QString runtime_for_provider(const QString& provider) {
    const QString p = provider.toLower();
    if (p == "anthropic")
        return QStringLiteral("anthropic");
    if (is_hearth_provider(p))
        return QStringLiteral("local");
    return QStringLiteral("external");
}

// ── Data types ────────────────────────────────────────────────────────────────

struct ConversationMessage {
    QString role; // "system", "user", "assistant"
    QString content;
};

// Per-request persona scope. Carried through the chat path so each conversation
// (and each chat pane) uses its own persona. `valid == false` (the default)
// means "no persona named": a tool-less one-shot runs bare, and a tool-attached
// request falls back to the built-in General persona (ChatPersonas.h) — a
// deterministic default, not whatever persona some chat surface set last.
struct PersonaScope {
    QString prompt;         // resolved persona system prompt
    QStringList tool_globs; // resolved persona tool allow-list (globs)
    bool valid = false;
    // When false, ask a local reasoning model (hearth/Ollama qwen3) to skip its
    // chain-of-thought via the `think:false` request extension — a large latency
    // win for short structured one-shots. Ignored for cloud providers (an API
    // key is set), which would reject the unknown field.
    //
    // A REQUEST, not a guarantee: hearth and Ollama both honour it (each by its
    // own field), another local server may not. Never size max_tokens as though
    // reasoning were certainly suppressed — see set_no_think for the
    // measurements.
    bool think = true;
    // Ask the backend to constrain decoding to a single JSON object
    // (OpenAI `response_format`, which hearth forwards to Ollama's grammar
    // mode). Small local models emit NEARLY valid JSON — a dropped comma, a
    // missing quote between two fields — often enough that a caller parsing
    // free text fails intermittently on some articles and not others. No
    // amount of repair heuristics fixes that; constraining the decoder does.
    bool json_object = false;
    // ── Per-call target override (role binding) ──────────────────────────────
    //
    // Empty = use the service's configured provider/model. Non-empty = this
    // call goes somewhere else entirely.
    //
    // Providers are NOT mutually exclusive: hearth on loopback and Gemini in
    // the cloud are both reachable at the same time, so "news on a local model
    // while chat is on Gemini" is a normal thing to want. These fields carry
    // the whole target rather than just a model id, because a model name alone
    // cannot say which endpoint or key to use.
    //
    // Fill via LlmService::scope_for_role(). Anything left empty falls back to
    // the configured value, so a partial override is safe.
    QString provider = {};
    QString model = {};
    QString api_key = {};
    QString base_url = {};
    /// Per-call sampling temperature. Negative = omit the field entirely and
    /// let the provider use its own default, which is what every request built
    /// here did unconditionally before this existed.
    ///
    /// A default temperature is right for chat and wrong for anything the user
    /// expects to be able to re-run. The news brief is generated from a
    /// content-addressed prompt and cached against it, so two runs over an
    /// unchanged feed are meant to produce the same brief — at the provider
    /// default they instead produce two differently-worded reads of the same
    /// stories, and the reader has no way to tell that apart from the news
    /// having changed. 0 makes the cache the only source of variation.
    double temperature = -1.0;
    /// Per-call output cap, 0 = the configured max_tokens.
    ///
    /// A short structured one-shot does not need the chat budget. Left at 4096
    /// a model that starts repeating has licence to do it for pages — an
    /// observed news brief collapsed into a multi-thousand-token run of country
    /// and bird names. The cap does not prevent the collapse; it bounds it.
    int max_tokens = 0;
    /// Enforce "a model may quote a figure, never originate one" on the reply
    /// (NumberGrounding.h): every number is checked against what this request
    /// was given, and any that is not there is removed before the caller sees
    /// the text. On by default for every surface. Turn it off ONLY where the
    /// output is not a statement about the world — code completion, a drafted
    /// SKILL.md patch — never for anything that describes markets or holdings.
    bool ground_numbers = true;
    /// Append the "N figures were removed" line to a prose reply that lost
    /// figures. Off where the text is published or stored verbatim and the
    /// caller reports the removal itself (LlmResponse::figures_removed).
    bool grounding_note = true;
};

struct LlmResponse {
    QString content;
    QString error;
    int prompt_tokens = 0;
    int completion_tokens = 0;
    int total_tokens = 0;
    bool success = false;
    // Which provider/model actually produced this response. Differs from the
    // requested target when the quota-fallback chain hopped elsewhere
    // (`fell_back` is then true) — the UI must show the model that answered,
    // not the one that was asked.
    QString provider_used = {};
    QString model_used = {};
    bool fell_back = false;
    QString requested_model = {};
    // Number grounding (see PersonaScope::ground_numbers). `content` is already
    // clean; these say what the check did, for surfaces that want to show it.
    int figures_checked = 0;          ///< figures examined in the reply
    QStringList figures_removed = {}; ///< figures removed, as the model wrote them
};

// chunk_text, is_done
using StreamCallback = std::function<void(const QString&, bool)>;

// Final structured response, delivered on the UI thread and scoped to THIS
// call. Prefer this over the finished_streaming() signal for per-widget
// finalization: that signal is a singleton broadcast, so with multiple chat
// panes every pane receives every response (cross-talk). When on_done is set,
// chat_streaming delivers the result only to the caller and skips the signal.
using CompletionCallback = std::function<void(LlmResponse)>;

// ── LlmService ────────────────────────────────────────────────────────────────

class LlmService : public QObject {
    Q_OBJECT
  public:
    static LlmService& instance();

    // Non-streaming (blocking — call from background thread via QtConcurrent::run)
    // use_tools: when false, disables MCP tool execution for this request
    // persona: per-request persona scope (default {} → General persona when tools attach)
    LlmResponse chat(const QString& user_message, const std::vector<ConversationMessage>& history,
                     bool use_tools = true, const PersonaScope& persona = {});

    // Streaming — launches background thread; on_chunk called on that thread.
    // Emit finished_streaming(response) when done to get result on UI thread.
    // use_tools: when false, disables MCP tool execution for this request
    void chat_streaming(const QString& user_message, const std::vector<ConversationMessage>& history,
                        StreamCallback on_chunk, bool use_tools = true, const PersonaScope& persona = {},
                        CompletionCallback on_done = {});

    // Reload config from DB (call after user changes LLM settings)
    void reload_config();

    // ── Active config accessors (AI Chat context) ─────────────────────────────
    QString active_provider() const;
    QString active_model() const;
    QString active_api_key() const;
    QString active_base_url() const;
    double active_temperature() const;

    /// Text-to-speech on the CONFIGURED engine, in the OpenAI /v1/audio/speech
    /// shape. Only engines that actually serve that route resolve: hearth
    /// (Piper behind its gateway) and OpenAI. Every other provider — Anthropic,
    /// Gemini, Groq, … — has no compatible speech endpoint, so this returns
    /// nullopt and the caller falls back to the on-device voice.
    struct SpeechEndpoint {
        QString url;
        QMap<QString, QString> headers;
        QJsonObject body;   ///< model/voice/response_format — the caller adds "input"
        int max_input = 0;  ///< engine's input cap in chars (0 = none)
        bool local = false; ///< on this machine — free to call speculatively
        QString kind;       ///< "hearth" | "openai" — which voice catalogue applies
        /// Chunk-size ramp for chunked synthesis (chars). A slower, natural
        /// voice (Kokoro, ~0.2s of synthesis per 1s of audio) gets a shorter
        /// first chunk so playback still starts in ~1.5s.
        int first_chunk = 240, second_chunk = 500, rest_chunk = 900;
    };
    std::optional<SpeechEndpoint> speech_endpoint() const;
    int active_max_tokens() const;
    bool tools_enabled() const;
    bool is_configured() const;

    /// Build a PersonaScope target for a role, so the call goes wherever that
    /// role is bound — provider, model, key and base URL together.
    ///
    /// Order:
    ///   1. The role's bound profile (Settings → AI Config → Roles). Any
    ///      provider: hearth and a cloud API are both reachable at once, so
    ///      news can sit on a local model while chat is on Gemini.
    ///   2. ``local_fallback`` as the model, applied only when the CONFIGURED
    ///      provider is local — it carries a hearth role alias ("fast_chat")
    ///      that a cloud API would reject.
    ///   3. All-empty: the caller's configured provider and model.
    ///
    /// Roles are listed in AiRoles.h. An unbound role resolves to the chat
    /// model, so binding one is always an override, never a prerequisite.
    PersonaScope scope_for_role(const QString& role, const QString& local_fallback = {}) const;

    // ── Profile-aware resolution ──────────────────────────────────────────────
    // Returns the resolved LLM profile for a given context.
    // context_type: "ai_chat" | "agent" | "agent_default" |
    //               "team" | "team_default" | "team_coordinator"
    // context_id:   agent/team id, or empty for type-level queries.
    ResolvedLlmProfile resolve_profile(const QString& context_type, const QString& context_id = {}) const;

    // Convenience: build a QJsonObject suitable for embedding in AgentService
    // payloads (provider, model_id, api_key, base_url, temperature, max_tokens).
    static QJsonObject profile_to_json(const ResolvedLlmProfile& p);

    /// The versioned API root ("…/v1") of a provider: its configured base, else
    /// the provider's own. Empty for one without an OpenAI-shape API (Gemini).
    static QString provider_api_root(const QString& provider, const QString& base_url);

    /// A stored base as it is meant: blank is hearth's own address for hearth
    /// (HearthService::engine_base_url), and stays blank for every other one.
    static QString stored_base(const QString& provider, const QString& base_url);

    /// An agent's, team's or workflow's config with every model's stored base
    /// as it is meant now (stored_base), members' and nested ones too.
    static QJsonObject with_engine_bases(const QJsonObject& config);

    // Fetch available models for a provider (async — emits models_fetched)
    void fetch_models(const QString& provider, const QString& api_key, const QString& base_url = {});

    LlmService(const LlmService&) = delete;
    LlmService& operator=(const LlmService&) = delete;

  signals:
    // LEGACY — no in-app consumers. Streaming completion is delivered per-call
    // via the on_done CompletionCallback (see chat_streaming), NOT this signal.
    // Do NOT connect chat panes here: it is a singleton broadcast, so every
    // connected pane would receive every pane's response (the multi-pane
    // cross-talk bug). Kept only for backward compatibility.
    void finished_streaming(LlmResponse response);
    void config_changed(); // emitted after reload_config() — UI can react
    void models_fetched(const QString& provider, const QStringList& models, const QString& error);

  private:
    LlmService();

    mutable QMutex mutex_;

    // Active config (reloaded lazily — all mutable so ensure_config() can be called from const accessors)
    mutable QString provider_;
    mutable QString api_key_;
    mutable QString base_url_;
    mutable QString model_;
    mutable double temperature_ = 0.7;
    mutable int max_tokens_ = 4096;
    mutable QString system_prompt_;
    mutable bool tools_enabled_ = true;
    mutable bool web_search_ = false; // kWebSearchSetting
    mutable bool config_loaded_ = false;

    void ensure_config() const;

    // Per-request system additions: persona instructions + ambient app context
    // (current symbol / active portfolio). Injected after the base system prompt.
    QString ambient_context() const;
    // Per-request: the PersonaScope's prompt/globs when valid, else the
    // built-in General persona's (tool-attached requests always need SOME
    // curated allow-list — empty would mean "first 48 registered tools").
    QString dynamic_system_suffix(const PersonaScope& persona) const;
    QStringList resolve_tool_globs(const PersonaScope& persona) const;

    // The system prompt for ONE request, composed at call time: the user's
    // custom prompt or the built-in one (whose tool guidance is generated
    // from the tools this request actually exposes), the optional suffix, and
    // LAST the day-granularity date line (recomputed per call — a session can
    // span midnight — but kept at the end so the prefix stays cacheable).
    //   with_tools  — tools are attached to this request
    //   with_suffix — also append persona instructions + ambient context
    QString compose_system_prompt(const PersonaScope& persona, bool with_tools, bool with_suffix) const;

    // Number grounding, applied to the final reply of every request.
    void ground_reply(LlmResponse& resp, const QString& user_message, const std::vector<ConversationMessage>& history,
                      bool use_tools, const PersonaScope& target, QStringList& tool_results);

    // Quota-fallback walk shared by chat() and the streaming path. Stamps
    // provider_used / model_used / fell_back on the response.
    LlmResponse request_with_fallback(const QString& user_message, const std::vector<ConversationMessage>& history,
                                      bool use_tools, const PersonaScope& persona);
    PersonaScope pinned(PersonaScope p) const;

    // Request builders → QJsonObject
    // ── Ollama native route ──────────────────────────────────────────────
    //
    // A local reasoning model that is asked to skip its chain-of-thought only
    // actually does so on Ollama's NATIVE /api/chat. The OpenAI-compatible
    // /v1 route this service otherwise uses drops the `think` field silently,
    // and there is no budget that survives that: the reasoning simply expands
    // to fill whatever max_tokens allows. Measured against qwen3.5:9b on the
    // news-brief prompt, posted DIRECTLY to Ollama — 800 tokens and 2000
    // tokens both returned finish_reason=length with an EMPTY message, while
    // the same request on /api/chat answered in 26s with no reasoning at all.
    // (Behind hearth the /v1 route honours `think` and needs none of this;
    // the native probe simply 404s there and falls back to it.)
    //
    // So a caller that sets think=false against a local endpoint, with no
    // tools, is routed to the native API instead. Narrow on purpose: tools,
    // streaming, cloud providers and ordinary think=true chat all keep the
    // OpenAI path unchanged.
    /// True when this target refuses an explicit `temperature`. OpenAI's
    /// reasoning line (gpt-5, o1, o3) accepts only its own default and 400s on
    /// anything else, so a caller's determinism preference has to yield there
    /// rather than fail the request. Matched by prefix, the way ModelCatalog
    /// matches its output caps.
    bool model_rejects_temperature(const PersonaScope& persona) const;

    /// All three run UNLOCKED, from do_request. They read config members the
    /// same way the other build_*_request paths do.
    bool use_ollama_native(const PersonaScope& persona, bool use_tools) const;
    QString ollama_native_url(const PersonaScope& persona) const;
    /// Bases known NOT to serve /api/chat, so the probe is paid once rather
    /// than on every request. Keyed by the native URL.
    ///
    /// Guarded by its OWN mutex, not mutex_: chat() deliberately releases
    /// mutex_ before do_request so a slow call cannot freeze the UI thread,
    /// and do_request is where this set is read and written. The news brief
    /// runs its two halves concurrently on a private pool, so two do_request
    /// calls with the same persona reach the insert at the same instant on the
    /// very first TL;DR press — and on the zero-config install both of them
    /// get the 404 that triggers it.
    ///
    /// Needed because "hearth" and "ollama" are the same provider id here, and
    /// only one of them is Ollama: hearth is finterm's own OpenAI-compatible
    /// gateway on :11435 (and the zero-config default — see reload()), and
    /// vLLM, llama.cpp and LM Studio are all configured under this provider by
    /// changing the base URL. None of them has a native route. Probing by
    /// request and remembering the answer is the only test that stays right
    /// when the user repoints the base URL.
    mutable QSet<QString> no_native_route_;
    mutable QSet<QString> no_effort_none_; // /v1 URLs that refuse reasoning_effort "none"; same mutex
    mutable QMutex no_native_route_mutex_;
    QJsonObject build_ollama_native_request(const QString& user_message,
                                            const std::vector<ConversationMessage>& history,
                                            const PersonaScope& persona) const;

    QJsonObject build_openai_request(const QString& user_message, const std::vector<ConversationMessage>& history,
                                     bool stream, bool with_tools = true, const PersonaScope& persona = {});
    QJsonObject build_anthropic_request(const QString& user_message, const std::vector<ConversationMessage>& history,
                                        bool stream, bool with_tools, const PersonaScope& persona = {});
    /// Make a tool's JSON Schema safe to send. Gemini validates
    /// function_declarations strictly and rejects the WHOLE request when any
    /// one is malformed, so a single bad tool takes down every call — which is
    /// how one array property with no "items" broke the news brief. OpenAI
    /// tolerates the same schema, so the fault stayed invisible until a second
    /// provider was configured.
    static QJsonObject sanitize_tool_schema(QJsonObject schema);

    /// True when a response failed because the provider's quota ran out, as
    /// opposed to any other error. Only this warrants moving to another model:
    /// a 400 or a bad key will fail identically on the next one.
    static bool is_quota_exhausted(const LlmResponse& r);

    /// The next target to try after `current` ran out of quota, or an empty
    /// scope when there is nowhere left to go.
    ///
    /// Order: a smaller model on the SAME provider first (same key, same
    /// endpoint, usually a separate allowance), then the first configured
    /// LOCAL provider, which has no quota at all and is therefore the floor.
    PersonaScope next_quota_fallback(const PersonaScope& current) const;

    QJsonObject build_gemini_request(bool use_tools, const QString& user_message,
                                     const std::vector<ConversationMessage>& history, const PersonaScope& persona = {});

    QString no_endpoint_error(const PersonaScope& persona) const;
    QString get_endpoint_url(const PersonaScope& persona = {}) const;

    // Effective request target: the per-call override when the role binding set
    // one, else the service's configured value. Every request-path member read
    // goes through these so a bound role cannot half-apply (right model, wrong
    // key) — the failure mode that makes a cross-provider binding look like an
    // auth error.
    QString eff_provider(const PersonaScope& p) const { return p.provider.isEmpty() ? provider_ : p.provider; }
    QString eff_model(const PersonaScope& p) const { return p.model.isEmpty() ? model_ : p.model; }
    QString eff_api_key(const PersonaScope& p) const { return p.provider.isEmpty() ? api_key_ : p.api_key; }
    QString eff_base_url(const PersonaScope& p) const { return p.provider.isEmpty() ? base_url_ : p.base_url; }
    QMap<QString, QString> get_headers(const PersonaScope& persona = {}) const;

    /// Resolve the max output tokens for a request. Order:
    ///   1. the per-call ceiling from the role binding (persona.max_tokens),
    ///      else the user-set global max_tokens_ → use it, but clamp to the
    ///      model's published cap so we don't get a 400 from the API.
    ///   2. model's published cap from ModelCatalog.
    ///   3. conservative fallback (8192).
    ///
    /// The cap is looked up for the model the request actually targets, which
    /// is the persona's when a role binding overrode it. Called with mutex_
    /// held. The default-constructed scope resolves to the global settings, so
    /// persona-less callers (config logging, the retired hosted endpoint) keep
    /// their previous behaviour.
    int resolved_max_tokens(const PersonaScope& persona = {}) const;

    /// Write the output-token cap into an OpenAI-shaped request body under the
    /// key that provider accepts.
    ///
    /// OpenAI and xAI deprecated `max_tokens`; gpt-5 and the o-series reject a
    /// body that uses it. build_openai_request() knew that, but the three
    /// tool-loop follow-up bodies wrote `max_tokens` unconditionally — so an
    /// agentic chat on a gpt-5 profile 400'd on its first tool round while the
    /// no-tools path worked. One helper so the next follow-up body cannot
    /// reintroduce it. Called with mutex_ held.
    void set_openai_max_tokens(QJsonObject& body, const PersonaScope& persona) const;
    /// The fields only a local engine takes: no reasoning when the persona
    /// says so, and whether hearth may add its web tools. Every OpenAI-shaped
    /// chat body gets them (ctest llm_request_bodies). Called with mutex_ held.
    void set_engine_fields(QJsonObject& body, const PersonaScope& persona, bool with_tools) const;

    // Synchronous HTTP helpers (use QNetworkAccessManager + QEventLoop)
    // Must be called from a background thread.
    LlmResponse do_request(const QString& user_message, const std::vector<ConversationMessage>& history,
                           bool use_tools = true, const PersonaScope& persona = {});
    LlmResponse do_streaming_request(const QString& user_message, const std::vector<ConversationMessage>& history,
                                     StreamCallback on_chunk, bool use_tools, const PersonaScope& persona = {});

    // Tool-call follow-up loop (OpenAI-compatible)
    LlmResponse do_tool_loop(QJsonArray loop_messages, const QString& url, const QMap<QString, QString>& headers,
                             const PersonaScope& persona = {});

    // Detect and execute tool calls embedded as text/XML in the response content.
    // Returns std::nullopt if no text-based tool calls were found.
    // Takes the persona so its follow-up request targets the SAME model this
    // turn was sent to. Without it a role-bound call posts the configured
    // model to the override's endpoint — a 404 that looks like a tool bug.
    std::optional<LlmResponse> try_extract_and_execute_text_tool_calls(const QString& content,
                                                                       const QString& user_message, const QString& url,
                                                                       const QMap<QString, QString>& headers,
                                                                       const std::vector<ConversationMessage>& history,
                                                                       const PersonaScope& persona = {});

    // Models-list helpers
    static QString get_models_url(const QString& provider, const QString& api_key, const QString& base_url);
    static QMap<QString, QString> get_models_headers(const QString& provider, const QString& api_key);
    static QStringList parse_models_response(const QString& provider, const QByteArray& body);

    // Parse token usage from response JSON
    static void parse_usage(LlmResponse& resp, const QJsonObject& rj, const QString& provider);

    // Synchronous POST helper (blocks calling thread via QEventLoop)
    struct HttpResult {
        bool success = false;
        int status = 0;
        QByteArray body;
        QString error;
        bool timed_out = false;
    };
    static HttpResult blocking_post(const QString& url, const QJsonObject& body, const QMap<QString, QString>& headers);

    // QEventLoop-based HTTP for Cloudflare-protected endpoints
    static HttpResult eventloop_request(const QString& method, const QString& url, const QByteArray& body,
                                        const QMap<QString, QString>& headers, int timeout_ms = 30000);
};

} // namespace finterm::ai_chat
