#include "server_state.h"
#include <lsp/json/json.h>
#include "lsp/semantic_tokens.h"

auto ServerState::handleInitialize(lsp::InitializeParams params)
    -> lsp::requests::Initialize::Result
{
    if (m_phase.load() != Phase::Uninitialized)
        throw lsp::RequestError(lsp::MessageError::InvalidRequest,
                                "Server is already initialized");

    m_parentProcessId = params.processId;
    m_rootUri = params.rootUri;
    m_explicitProjectConfigPath = extractProjectConfigPath(params);
    m_databasePath = extractStringOption(params, "database");
    {
        const auto& ws = params.capabilities.workspace;
        m_watchedFiles = ws && ws->didChangeWatchedFiles &&
                         ws->didChangeWatchedFiles->dynamicRegistration &&
                         *ws->didChangeWatchedFiles->dynamicRegistration;
    }
    m_fuzzyCompletionEnabled = extractBoolOption(params, "fuzzyCompletion");
    m_docCommentsEnabled     = extractBoolOption(params, "docComments");
    m_protectedNotesEnabled  = extractBoolOption(params, "protectedNotes");
    m_saveWaitTimeoutMs      = extractIntOption(params, "saveWaitTimeoutMs", 0, 3600000, 1000);
    m_debounceMs             = extractIntOption(params, "debounceMs", 1, 10000, 300);
    {
        const auto& td = params.capabilities.textDocument;
        m_labelDetails = td && td->completion && td->completion->completionItem &&
                         td->completion->completionItem->labelDetailsSupport &&
                         *td->completion->completionItem->labelDetailsSupport;
        m_lineFoldingOnly = td && td->foldingRange && td->foldingRange->lineFoldingOnly &&
                            *td->foldingRange->lineFoldingOnly;
    }
    m_workDoneProgress = params.capabilities.window && params.capabilities.window->workDoneProgress &&
                         *params.capabilities.window->workDoneProgress;
    if (const auto& ws = params.capabilities.workspace) {
        auto refresh = [](const auto& cap) {
            return cap && cap->refreshSupport && *cap->refreshSupport;
        };
        m_semanticTokensRefresh = refresh(ws->semanticTokens);
        m_inlayHintRefresh      = refresh(ws->inlayHint);
        m_codeLensRefresh       = refresh(ws->codeLens);
    }
    m_phase.store(Phase::Active);

    return {
        .capabilities = {
            .positionEncoding = lsp::PositionEncodingKind::UTF16,
            .textDocumentSync = lsp::TextDocumentSyncOptions{
                .openClose = true,
                .change    = lsp::TextDocumentSyncKind::Full,
                .save      = true,
            },
            // Docs are fetched per item on resolve (plan.md §6.31), never
            // for the whole list. `.` and `:` open member and `::` scope
            // completion on their own (plan.md §6.44 S3); getCompletion
            // answers null to a trigger character anywhere else.
            .completionProvider  = lsp::CompletionOptions{
                .triggerCharacters = lsp::Array<lsp::String>{".", ":"},
                .resolveProvider   = true,
            },
            .hoverProvider            = lsp::OneOf<bool, lsp::HoverOptions>(true),
            // Every signature shape opens with '(' and advances on ','; a
            // `for (...)` header advances on ';', which only needs to
            // re-trigger help that is already showing.
            .signatureHelpProvider    = lsp::SignatureHelpOptions{
                .triggerCharacters   = lsp::Array<lsp::String>{"(", ","},
                .retriggerCharacters = lsp::Array<lsp::String>{";"},
            },
            .declarationProvider      = lsp::OneOf<bool, lsp::DeclarationOptions,
                                                   lsp::DeclarationRegistrationOptions>(true),
            .definitionProvider       = lsp::OneOf<bool, lsp::DefinitionOptions>(true),
            .typeDefinitionProvider   = lsp::OneOf<bool, lsp::TypeDefinitionOptions,
                                                   lsp::TypeDefinitionRegistrationOptions>(true),
            .implementationProvider   = lsp::OneOf<bool, lsp::ImplementationOptions,
                                                   lsp::ImplementationRegistrationOptions>(true),
            .referencesProvider      = lsp::OneOf<bool, lsp::ReferenceOptions>(true),
            .documentHighlightProvider = lsp::OneOf<bool, lsp::DocumentHighlightOptions>(true),
            .documentSymbolProvider  = lsp::OneOf<bool, lsp::DocumentSymbolOptions>(true),
            // Quick fixes for svlsp's own diagnostics (plan.md §6.55).
            .codeActionProvider      = lsp::OneOf<bool, lsp::CodeActionOptions>(lsp::CodeActionOptions{
                .codeActionKinds = lsp::Array<lsp::CodeActionKindEnum>{lsp::CodeActionKind::QuickFix}}),
            // Subclass and override counts, when the project turns them on
            // (plan.md §6.64).
            .codeLensProvider        = lsp::CodeLensOptions{.resolveProvider = false},
            .documentLinkProvider    = lsp::DocumentLinkOptions{.resolveProvider = false},
            .workspaceSymbolProvider = lsp::OneOf<bool, lsp::WorkspaceSymbolOptions>(true),
            // Through the project's "formatter" (plan.md §6.65).
            .documentFormattingProvider      = lsp::OneOf<bool, lsp::DocumentFormattingOptions>(true),
            .documentRangeFormattingProvider = lsp::OneOf<bool, lsp::DocumentRangeFormattingOptions>(true),
            // Checked first by prepareRename (plan.md §6.61).
            .renameProvider          = lsp::OneOf<bool, lsp::RenameOptions>(
                lsp::RenameOptions{.prepareProvider = true}),
            // From the live text alone (plan.md §6.57).
            .foldingRangeProvider    = lsp::OneOf<bool, lsp::FoldingRangeOptions,
                                                  lsp::FoldingRangeRegistrationOptions>(true),
            // Likewise (plan.md §6.58).
            .selectionRangeProvider  = lsp::OneOf<bool, lsp::SelectionRangeOptions,
                                                  lsp::SelectionRangeRegistrationOptions>(true),
            // svlsp.refresh: bring the project DB up to date with the files
            // on disk (plan.md §6.34 S6); ["--rehash"] ignores stat data.
            // svlsp.waitForIndexing: answers once no project load or
            // refresh is queued or running, and every opened or saved
            // document has been compiled (scripts, tests).
            .executeCommandProvider  = lsp::ExecuteCommandOptions{
                .commands = lsp::Array<lsp::String>{"svlsp.refresh", "svlsp.waitForIndexing",
                                                    "svlsp.showImplementations"}},
            .callHierarchyProvider   = lsp::OneOf<bool, lsp::CallHierarchyOptions,
                                                  lsp::CallHierarchyRegistrationOptions>(true),
            // A block's name and its end label edit together (plan.md §6.62).
            .linkedEditingRangeProvider = lsp::OneOf<bool, lsp::LinkedEditingRangeOptions,
                                                     lsp::LinkedEditingRangeRegistrationOptions>(true),
            // Declarations and macros coloured by what they are (plan.md
            // §6.63 S1): cheap enough for a whole file, so `full` too.
            .semanticTokensProvider  = lsp::SemanticTokensOptions{
                .legend = {.tokenTypes     = SemanticTokensProvider::tokenTypes(),
                           .tokenModifiers = SemanticTokensProvider::tokenModifiers()},
                .range  = true,
                .full   = true},
            // The standard requests, and lsp-treemacs's pre-3.17
            // textDocument/typeHierarchy (plan.md §6.53).
            .typeHierarchyProvider   = lsp::OneOf<bool, lsp::TypeHierarchyOptions,
                                                  lsp::TypeHierarchyRegistrationOptions>(true),
            // Argument names at positional arguments (plan.md §6.56).
            .inlayHintProvider       = lsp::OneOf<bool, lsp::InlayHintOptions,
                                                  lsp::InlayHintRegistrationOptions>(true),
            // `include names follow a renamed file or folder (plan.md §6.66).
            .workspace = lsp::ServerCapabilitiesWorkspace{
                .fileOperations = lsp::FileOperationOptions{
                    .willRename = lsp::FileOperationRegistrationOptions{
                        .filters = {
                            lsp::FileOperationFilter{
                                .pattern = {.glob = "**/*.{sv,svh,v,vh,svi,svp,inc}",
                                            .matches = lsp::FileOperationPatternKind::File}},
                            lsp::FileOperationFilter{
                                .pattern = {.glob = "**",
                                            .matches = lsp::FileOperationPatternKind::Folder}},
                        }}}},
        },
        .serverInfo = lsp::InitializeResultServerInfo{
            .name    = "svlsp",
            .version = "0.1.0",
        },
    };
}

void ServerState::handleInitialized()
{
    // The 'initialized' notification confirms the client received our
    // InitializeResult. Nothing to do yet; reserved for future cache warm-up.
}

auto ServerState::handleShutdown() -> lsp::requests::Shutdown::Result
{
    requireActive("shutdown");
    m_phase.store(Phase::Shutdown);
    return {};
}

void ServerState::handleExit()
{
    // Per LSP spec: exit after shutdown is a clean exit (code 0).
    // Exit without prior shutdown is an error exit (code 1), but we treat
    // both the same here — the binary's exit code is set by LanguageServer.
    m_phase.store(Phase::Inactive);
}

std::string ServerState::extractProjectConfigPath(const lsp::InitializeParams& params)
{
    if (!params.initializationOptions) return "";
    const lsp::json::Value& opts = *params.initializationOptions;
    if (!opts.isObject()) return "";

    const lsp::json::Value* svlsp = opts.object().find("svlsp");
    if (!svlsp || !svlsp->isObject()) return "";

    const lsp::json::Value* projectConfig = svlsp->object().find("projectConfig");
    if (!projectConfig || !projectConfig->isString()) return "";

    return projectConfig->string();
}

std::string ServerState::extractStringOption(const lsp::InitializeParams& params,
                                            std::string_view key)
{
    if (!params.initializationOptions || !params.initializationOptions->isObject()) return "";
    const lsp::json::Value* svlsp = params.initializationOptions->object().find("svlsp");
    if (!svlsp || !svlsp->isObject()) return "";
    const lsp::json::Value* value = svlsp->object().find(key);
    return value && value->isString() ? value->string() : "";
}

bool ServerState::extractBoolOption(const lsp::InitializeParams& params, std::string_view key)
{
    if (!params.initializationOptions) return true;
    const lsp::json::Value& opts = *params.initializationOptions;
    if (!opts.isObject()) return true;

    const lsp::json::Value* svlsp = opts.object().find("svlsp");
    if (!svlsp || !svlsp->isObject()) return true;

    const lsp::json::Value* value = svlsp->object().find(key);
    if (!value || !value->isBoolean()) return true;

    return value->boolean();
}

void ServerState::requireActive(const char* method) const
{
    const auto phase = m_phase.load();

    if (phase == Phase::Uninitialized)
        throw lsp::RequestError(lsp::MessageError::ServerNotInitialized,
                                std::string(method) + ": server not initialized");

    if (phase == Phase::Shutdown || phase == Phase::Inactive)
        throw lsp::RequestError(lsp::MessageError::InvalidRequest,
                                std::string(method) + ": server is shut down");
}

int ServerState::extractIntOption(const lsp::InitializeParams& params, std::string_view key,
                                  int lo, int hi, int fallback)
{
    if (!params.initializationOptions || !params.initializationOptions->isObject())
        return fallback;
    const auto* svlsp = params.initializationOptions->object().find("svlsp");
    if (!svlsp || !svlsp->isObject()) return fallback;
    const auto* v = svlsp->object().find(std::string{key});
    if (!v || !v->isNumber() || v->number() < lo || v->number() > hi) return fallback;
    return static_cast<int>(v->number());
}
