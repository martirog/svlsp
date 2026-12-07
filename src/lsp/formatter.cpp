#include "formatter.h"
#include <cerrno>
#include <algorithm>
#include <chrono>
#include <functional>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sys/wait.h>
#include <unistd.h>

ProcessResult runProcess(const std::vector<std::string>& argv, const std::string& cwd,
                         const std::string& input, int timeoutMs)
{
    ProcessResult r;
    if (argv.empty()) {
        r.startError = "no command";
        return r;
    }
    int in[2], out[2], err[2];
    if (::pipe(in) != 0) { r.startError = std::strerror(errno); return r; }
    if (::pipe(out) != 0) { ::close(in[0]); ::close(in[1]); r.startError = std::strerror(errno); return r; }
    if (::pipe(err) != 0) {
        for (int fd : {in[0], in[1], out[0], out[1]}) ::close(fd);
        r.startError = std::strerror(errno);
        return r;
    }
    for (int fd : {in[1], out[0], err[0]}) ::fcntl(fd, F_SETFD, FD_CLOEXEC);

    // fork + chdir + exec: posix_spawn can't change directory before glibc
    // 2.29. The child calls only dup2, chdir, exec and write; an exec
    // failure's errno comes back through a close-on-exec pipe.
    std::vector<char*> args;
    for (const auto& a : argv) args.push_back(const_cast<char*>(a.c_str()));
    args.push_back(nullptr);
    int status[2];
    if (::pipe(status) != 0) {
        for (int fd : {in[0], in[1], out[0], out[1], err[0], err[1]}) ::close(fd);
        r.startError = std::strerror(errno);
        return r;
    }
    ::fcntl(status[1], F_SETFD, FD_CLOEXEC);
    const pid_t pid = ::fork();
    if (pid == 0) {
        ::dup2(in[0], 0);
        ::dup2(out[1], 1);
        ::dup2(err[1], 2);
        int e = 0;
        if (!cwd.empty() && ::chdir(cwd.c_str()) != 0) e = errno;
        if (!e) {
            ::execvp(args[0], args.data());
            e = errno;
        }
        [[maybe_unused]] ssize_t w = ::write(status[1], &e, sizeof e);
        ::_exit(127);
    }
    ::close(status[1]);
    ::close(in[0]);
    ::close(out[1]);
    ::close(err[1]);
    int childErr = 0;
    if (pid < 0) childErr = errno;
    else {
        ssize_t got;
        while ((got = ::read(status[0], &childErr, sizeof childErr)) < 0 && errno == EINTR) {}
        if (got != sizeof childErr) childErr = 0;
    }
    ::close(status[0]);
    if (childErr != 0) {
        ::close(in[1]);
        ::close(out[0]);
        ::close(err[0]);
        if (pid > 0) {
            int st;
            while (::waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
        }
        r.startError = std::strerror(childErr);
        return r;
    }

    for (int fd : {in[1], out[0], err[0]}) ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
    // A formatter that exits before reading all its input mustn't kill us
    // with SIGPIPE: blocked in this thread while we write (a write's
    // SIGPIPE goes to the writing thread), any pending one consumed after.
    sigset_t pipeSet, oldMask;
    sigemptyset(&pipeSet);
    sigaddset(&pipeSet, SIGPIPE);
    ::pthread_sigmask(SIG_BLOCK, &pipeSet, &oldMask);

    size_t written = 0;
    int inFd = in[1];
    if (input.empty()) { ::close(inFd); inFd = -1; }
    bool outOpen = true, errOpen = true;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    char buf[65536];
    while (outOpen || errOpen) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                              deadline - std::chrono::steady_clock::now()).count();
        if (left <= 0) {
            r.timedOut = true;
            break;
        }
        pollfd fds[3];
        nfds_t nf = 0;
        if (outOpen) fds[nf++] = {out[0], POLLIN, 0};
        if (errOpen) fds[nf++] = {err[0], POLLIN, 0};
        if (inFd >= 0) fds[nf++] = {inFd, POLLOUT, 0};
        if (::poll(fds, nf, static_cast<int>(left)) < 0 && errno != EINTR) break;
        for (nfds_t k = 0; k < nf; ++k) {
            if (!fds[k].revents) continue;
            if (fds[k].fd == inFd) {
                const ssize_t w = ::write(inFd, input.data() + written, input.size() - written);
                if (w > 0) written += static_cast<size_t>(w);
                if (w < 0 && errno != EAGAIN) written = input.size();
                if (written >= input.size()) { ::close(inFd); inFd = -1; }
                continue;
            }
            const ssize_t n = ::read(fds[k].fd, buf, sizeof buf);
            if (n > 0) (fds[k].fd == out[0] ? r.out : r.err).append(buf, static_cast<size_t>(n));
            else if (n == 0 || errno != EAGAIN) (fds[k].fd == out[0] ? outOpen : errOpen) = false;
        }
    }
    if (inFd >= 0) ::close(inFd);
    ::close(out[0]);
    ::close(err[0]);
    if (r.timedOut) ::kill(pid, SIGKILL);
    int st = 0;
    while (::waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    {
        const timespec zero{0, 0};
        while (::sigtimedwait(&pipeSet, nullptr, &zero) == SIGPIPE) {}
        ::pthread_sigmask(SIG_SETMASK, &oldMask, nullptr);
    }
    if (!r.timedOut && WIFEXITED(st)) r.exitCode = WEXITSTATUS(st);
    return r;
}

namespace {

std::vector<std::string> splitLines(const std::string& s)
{
    // Each line with its '\n'; a last line without one stays as it is.
    std::vector<std::string> lines;
    size_t start = 0;
    while (start < s.size()) {
        const size_t nl = s.find('\n', start);
        const size_t end = nl == std::string::npos ? s.size() : nl + 1;
        lines.push_back(s.substr(start, end - start));
        start = end;
    }
    return lines;
}

} // namespace

lsp::Array<lsp::TextEdit> lineDiffEdits(const std::string& before, const std::string& after)
{
    const auto a = splitLines(before), b = splitLines(after);
    size_t pre = 0;
    while (pre < a.size() && pre < b.size() && a[pre] == b[pre]) ++pre;
    size_t suf = 0;
    while (suf < a.size() - pre && suf < b.size() - pre &&
           a[a.size() - 1 - suf] == b[b.size() - 1 - suf])
        ++suf;
    const size_t n = a.size() - pre - suf, m = b.size() - pre - suf;

    // (a line, b line) pairs kept: Myers' O((N+M)D) diff of the middle,
    // lines compared by hash first. Past 1000 differences, one
    // replacement of the middle.
    std::vector<std::pair<size_t, size_t>> kept;
    if (n > 0 && m > 0) {
        std::vector<size_t> ha(n), hb(m);
        const std::hash<std::string> h;
        for (size_t i = 0; i < n; ++i) ha[i] = h(a[pre + i]);
        for (size_t j = 0; j < m; ++j) hb[j] = h(b[pre + j]);
        auto same = [&](size_t i, size_t j) { return ha[i] == hb[j] && a[pre + i] == b[pre + j]; };
        const long N = static_cast<long>(n), M = static_cast<long>(m);
        const long maxD = std::min<long>(N + M, 1000);
        const long off = maxD + 1;
        std::vector<long> v(static_cast<size_t>(2 * off + 1), 0);
        std::vector<std::vector<long>> trace;
        long found = -1;
        for (long d = 0; d <= maxD && found < 0; ++d) {
            // V before this round, -d..d only (k-1/k+1 of the backtrack).
            trace.emplace_back(v.begin() + (off - d), v.begin() + (off + d + 1));
            for (long k = -d; k <= d; k += 2) {
                long x = (k == -d || (k != d && v[static_cast<size_t>(off + k - 1)] <
                                                    v[static_cast<size_t>(off + k + 1)]))
                             ? v[static_cast<size_t>(off + k + 1)]
                             : v[static_cast<size_t>(off + k - 1)] + 1;
                long y = x - k;
                while (x < N && y < M && same(static_cast<size_t>(x), static_cast<size_t>(y))) { ++x; ++y; }
                v[static_cast<size_t>(off + k)] = x;
                if (x >= N && y >= M) { found = d; break; }
            }
        }
        if (found >= 0) {
            // Back through the trace: the diagonal runs are the kept lines.
            long x = N, y = M;
            for (long d = found; d > 0; --d) {
                const auto& tv = trace[static_cast<size_t>(d)];
                auto pv = [&](long kk) { return tv[static_cast<size_t>(kk + d)]; };
                const long k = x - y;
                const long pk = (k == -d || (k != d && pv(k - 1) < pv(k + 1))) ? k + 1 : k - 1;
                const long px = pv(pk), py = px - pk;
                while (x > px && y > py) { // the snake after the edit
                    --x; --y;
                    kept.emplace_back(pre + static_cast<size_t>(x), pre + static_cast<size_t>(y));
                }
                x = px; y = py;
            }
            while (x > 0 && y > 0) {
                --x; --y;
                kept.emplace_back(pre + static_cast<size_t>(x), pre + static_cast<size_t>(y));
            }
            std::reverse(kept.begin(), kept.end());
        }
    }
    kept.emplace_back(a.size() - suf, b.size() - suf); // the sentinel: the common suffix

    lsp::Array<lsp::TextEdit> edits;
    size_t ai = pre, bi = pre;
    auto pos = [&](size_t line) {
        // Past a last line without '\n': its end.
        if (line >= a.size() && !a.empty() && a.back().back() != '\n')
            return lsp::Position{static_cast<lsp::uint>(a.size() - 1),
                                 static_cast<lsp::uint>(a.back().size())};
        return lsp::Position{static_cast<lsp::uint>(line), 0};
    };
    for (const auto& [ka, kb] : kept) {
        if (ka > ai || kb > bi) {
            std::string text;
            for (size_t j = bi; j < kb; ++j) text += b[j];
            edits.push_back(lsp::TextEdit{.range = {pos(ai), pos(ka)}, .newText = std::move(text)});
        }
        ai = ka + 1;
        bi = kb + 1;
    }
    return edits;
}

std::variant<lsp::Array<lsp::TextEdit>, std::string> FormattingProvider::format(
    const std::string& text, const std::vector<std::string>& command,
    const std::vector<std::string>& rangeArgs, const std::string& cwd,
    std::optional<std::pair<unsigned, unsigned>> lines, int timeoutMs)
{
    if (command.empty())
        return std::string("no formatter: set \"formatter\": {\"command\": [...]} in .svlsp.json");
    std::vector<std::string> argv = command;
    if (lines) {
        if (rangeArgs.empty())
            return std::string("the formatter formats only whole files: set "
                               "\"formatter.rangeArgs\" in .svlsp.json");
        for (std::string arg : rangeArgs) {
            for (const auto& [key, value] :
                 {std::pair<std::string, unsigned>{"{startLine}", lines->first + 1},
                  std::pair<std::string, unsigned>{"{endLine}", lines->second + 1}})
                for (size_t k; (k = arg.find(key)) != std::string::npos;)
                    arg.replace(k, key.size(), std::to_string(value));
            argv.push_back(std::move(arg));
        }
    }
    const auto r = runProcess(argv, cwd, text, timeoutMs);
    auto withErr = [&](std::string msg) {
        std::string e = r.err;
        while (!e.empty() && (e.back() == '\n' || e.back() == '\r')) e.pop_back();
        if (e.size() > 2000) e = e.substr(0, 2000) + "...";
        return e.empty() ? msg : msg + ": " + e;
    };
    if (!r.startError.empty())
        return "formatter " + command[0] + " did not start: " + r.startError;
    if (r.timedOut)
        return "formatter " + command[0] + " took longer than " +
               std::to_string(timeoutMs / 1000) + " s and was stopped";
    if (r.exitCode != 0)
        return withErr("formatter " + command[0] + " failed (exit " +
                       std::to_string(r.exitCode) + ")");
    if (r.out.empty() && !text.empty())
        return withErr("formatter " + command[0] + " wrote nothing");
    return lineDiffEdits(text, r.out);
}
