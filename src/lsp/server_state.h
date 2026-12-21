#pragma once

#include <atomic>
#include <string>
#include <lsp/messages.h>
#include <lsp/error.h>

// ServerState encapsulates the LSP server lifecycle state machine with no I/O
// dependency, making it directly unit-testable.
//
// State transitions:
//   Uninitialized → (initialize) → Active
//   Active        → (shutdown)   → Shutdown
//   Shutdown      → (exit)       → Inactive
//
// Any request received in the wrong state throws lsp::RequestError.

class ServerState {
public:
    enum class Phase { Uninitialized, Active, Shutdown, Inactive };

    // Returns the initialize result; transitions Uninitialized → Active.
    auto handleInitialize(lsp::InitializeParams params)
        -> lsp::requests::Initialize::Result;

    // No-op: notification sent by the client after initialize completes.
    void handleInitialized();

    // Transitions Active → Shutdown.
    auto handleShutdown() -> lsp::requests::Shutdown::Result;

    // Transitions Shutdown → Inactive.
    void handleExit();

    Phase phase() const { return m_phase.load(); }

    // True while the server should keep processing messages.
    bool isRunning() const { return m_phase.load() != Phase::Inactive; }

    // The client's rootUri from `initialize`, if any. Captured for
    // completeness but NOT used to drive project discovery -- see
    // ProjectRegistry's header comment for why (upward search from each
    // opened file is used instead).
    const lsp::NullOr<lsp::DocumentUri>& rootUri() const { return m_rootUri; }

    // `initializationOptions.svlsp.projectConfig`, if present and a string;
    // "" if initializationOptions is absent, isn't an object, or the nested
    // path isn't there / isn't a string. An explicit path here always wins
    // over ProjectRegistry's upward-search discovery.
    const std::string& explicitProjectConfigPath() const { return m_explicitProjectConfigPath; }

    // `initializationOptions.svlsp.fuzzyCompletion`, if present and a
    // boolean; true (fuzzy matching stays on, today's unchanged behavior) if
    // initializationOptions is absent, isn't an object, or the nested value
    // isn't there / isn't a boolean. Resolved once here at `initialize` and
    // fixed for the server's lifetime -- see plan.md §6.11.
    bool fuzzyCompletionEnabled() const { return m_fuzzyCompletionEnabled; }

    // `initializationOptions.svlsp.docComments` (plan.md §6.31), same rules
    // as fuzzyCompletion: true unless present and false. Off, no doc
    // comments are collected into the DB (saves its space), so hover,
    // signature help and completion show none.
    bool docCommentsEnabled() const { return m_docCommentsEnabled; }

    // `initializationOptions.svlsp.protectedNotes` (plan.md §6.41), same
    // rules: true unless present and false. Off, an unresolved name that
    // protected code may declare gets no diagnostic instead of a note.
    bool protectedNotesEnabled() const { return m_protectedNotesEnabled; }

    // `initializationOptions.svlsp.saveWaitTimeoutMs` (plan.md §6.40 D2):
    // how long a request on a just-saved document waits for the save's
    // compile before it is answered from the previous one; 0 = it doesn't
    // wait. 1000 unless present and a non-negative number.
    int saveWaitTimeoutMs() const { return m_saveWaitTimeoutMs; }

    // `initializationOptions.svlsp.debounceMs` (plan.md §6.12, §6.48 S4):
    // the quiet period after a change before its compile, in ms. 300
    // unless present and a number in 1..10000.
    int debounceMs() const { return m_debounceMs; }

    // The client's `textDocument.completion.completionItem.
    // labelDetailsSupport` (plan.md §6.46 S3): a function's arguments go in
    // the item's labelDetails, else in its detail.
    bool labelDetailsSupported() const { return m_labelDetails; }
    // `capabilities.textDocument.foldingRange.lineFoldingOnly` (plan.md
    // §6.57 S3): folding ranges without characters.
    bool lineFoldingOnly() const { return m_lineFoldingOnly; }

    // The client's `window.workDoneProgress` capability: it accepts
    // `window/workDoneProgress/create` and `$/progress` (plan.md §6.34 S4).
    bool workDoneProgressSupported() const { return m_workDoneProgress; }

    // The client's `workspace.{semanticTokens,inlayHint,codeLens}.
    // refreshSupport` (plan.md §6.76 S4): it re-asks for what is on screen
    // when the server says another file's change made it stale.
    bool semanticTokensRefreshSupported() const { return m_semanticTokensRefresh; }
    bool inlayHintRefreshSupported() const { return m_inlayHintRefresh; }
    bool codeLensRefreshSupported() const { return m_codeLensRefresh; }

    // The client's `workspace.didChangeWatchedFiles.dynamicRegistration`:
    // the server can ask it to watch files (plan.md §6.34 S6).
    bool watchedFilesSupported() const { return m_watchedFiles; }

    // `initializationOptions.svlsp.database` (plan.md §6.34 S3): the
    // server's DB file, over any project config's "database"; "" if unset.
    const std::string& databasePath() const { return m_databasePath; }

private:
    std::atomic<Phase> m_phase{Phase::Uninitialized};
    lsp::NullOr<int>   m_parentProcessId;  // for parent-process exit monitoring
    lsp::NullOr<lsp::DocumentUri> m_rootUri;
    std::string        m_explicitProjectConfigPath;
    bool               m_fuzzyCompletionEnabled{true};
    bool               m_docCommentsEnabled{true};
    bool               m_protectedNotesEnabled{true};
    int                m_saveWaitTimeoutMs{1000};
    int                m_debounceMs{300};
    bool               m_workDoneProgress{false};
    bool               m_semanticTokensRefresh{false};
    bool               m_inlayHintRefresh{false};
    bool               m_codeLensRefresh{false};
    bool               m_labelDetails{false};
    bool               m_lineFoldingOnly{false};
    std::string        m_databasePath;
    bool               m_watchedFiles{false};

    // Throws lsp::RequestError if the server is not in Active state.
    void requireActive(const char* method) const;

    static std::string extractProjectConfigPath(const lsp::InitializeParams& params);
    // `initializationOptions.svlsp.<key>` when present and a string, else "".
    static std::string extractStringOption(const lsp::InitializeParams& params,
                                           std::string_view key);
    // `initializationOptions.svlsp.<key>` when present and a boolean, else true.
    static bool extractBoolOption(const lsp::InitializeParams& params, std::string_view key);
    // `initializationOptions.svlsp.<key>` when present and a number in
    // [lo, hi], else `fallback`.
    static int extractIntOption(const lsp::InitializeParams& params, std::string_view key,
                                int lo, int hi, int fallback);
};
