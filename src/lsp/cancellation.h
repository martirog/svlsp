#pragma once

#include <atomic>
#include <memory>

// $/cancelRequest (plan.md §6.76 S5). A long request (references, rename,
// incoming calls, workspace symbols) runs on its own thread under a
// Scope holding its token; $/cancelRequest sets the token, and the search
// checks it between files. A cancelled request answers RequestCancelled.
namespace cancellation {

using Token = std::shared_ptr<std::atomic<bool>>;

// Makes `token` this thread's until destroyed.
class Scope {
public:
    explicit Scope(Token token);
    ~Scope();
    Scope(const Scope&)            = delete;
    Scope& operator=(const Scope&) = delete;

private:
    Token m_previous;
};

// True once this thread's request was cancelled; false outside a Scope.
bool requested();

// Throws lsp::RequestError(RequestCancelled) when requested().
void throwIfRequested();

} // namespace cancellation
