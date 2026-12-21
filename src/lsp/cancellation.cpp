#include "lsp/cancellation.h"
#include <lsp/error.h>

namespace cancellation {
namespace {
thread_local Token t_token;
} // namespace

Scope::Scope(Token token) : m_previous{std::move(t_token)} { t_token = std::move(token); }

Scope::~Scope() { t_token = std::move(m_previous); }

bool requested() { return t_token && t_token->load(std::memory_order_relaxed); }

void throwIfRequested()
{
    if (requested())
        throw lsp::RequestError(lsp::MessageError::RequestCancelled, "request cancelled");
}

} // namespace cancellation
