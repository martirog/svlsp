# svlsp Usage Guide

This is a quick reference for the user-facing configuration knobs `svlsp`
currently has: the completion fuzzy-matching toggle (set by your
editor/client at connect time), and the `--version`, `--log-files`,
`--log-requests`, `--parse-worker-max-rss`, `--parse-worker-idle`,
`--in-process-parse`, `--socket` / `--daemon` and
`--build-db` command-line flags (all set when you launch the binary). It
will grow into the full end-user guide tracked by `plan.md` Phase 6.6 as
more of that phase lands; for now it only covers what's actually
implemented. Editor setup for Vim and Neovim is under "Editor setup" below.

## Configuring the server: `initializationOptions`

`svlsp` reads configuration from the standard LSP `initialize` request's
`initializationOptions`, under an `svlsp` namespace:

```json
{
  "initializationOptions": {
    "svlsp": {
      "fuzzyCompletion": false,
      "docComments": false,
      "protectedNotes": false,
      "projectConfig": "/path/to/.svlsp.json",
      "database": "/path/to/project.db",
      "saveWaitTimeoutMs": 1000,
      "debounceMs": 300
    }
  }
}
```

Every option here is resolved once, when the connection is first
initialized, and stays fixed for the life of that server process — none of
them can be changed on a running connection.

Exactly how you set `initializationOptions` depends on your editor/client.
For Emacs `lsp-mode`, pass a plist (or a zero-argument function returning
one) via `:initialization-options` when registering the client:

```elisp
(lsp-register-client
 (make-lsp-client
  :new-connection (lsp-stdio-connection "svlsp")
  :major-modes     '(verilog-mode)
  :server-id       'svlsp
  :initialization-options
  (lambda () (list :svlsp (list :fuzzyCompletion :json-false)))))
```

### The pause before a recompile (`debounceMs`)

While you type, `svlsp` waits for a pause before it recompiles the file
and republishes its diagnostics: each change restarts the wait, so a burst
of keystrokes costs one compile. `debounceMs` is that pause, in
milliseconds (default 300; 1 to 10000, anything else means the default).
Raise it for very large files whose compile is slower than your typing; a
save always compiles at once, whatever the value.

```json
{ "initializationOptions": { "svlsp": { "debounceMs": 800 } } }
```

### Requests after a save (`saveWaitTimeoutMs`)

After a save, a request on that file (completion, definition, hover, ...)
waits for the save's compile, so it answers from what was saved. Many
lsp-mode requests are synchronous -- completion-at-point, `M-.` -- and
Emacs freezes while they wait. `saveWaitTimeoutMs` caps the wait (default
1000 ms; 0 = don't wait): after it, the request is answered from the
previous compile and the current buffer text, as while typing, and
completion comes back marked incomplete so lsp-mode asks again. The
compile isn't cancelled; its diagnostics are published when it finishes.
With `--log-requests`, each wait is logged:

```
[request] compile-wait /p/tb.sv 1000.112 ms (timed out: answered from the previous compile)
```

A file just opened is always waited for in full: before its first compile
there is nothing to answer from.

**Emacs: raise `gc-cons-threshold`.** lsp-mode's own performance guide
recommends it, and for svlsp it is what makes large completion lists
fast: with Emacs's default 800 KB threshold, parsing a 1000-item
completion response triggers garbage collections of ~30 ms each. Measured
on the UVM library (tests/perf/README.md): the empty-prefix completion
drops from 85 ms to 22 ms through `completion-at-point`, and the ~30-40 ms
spikes on every other request go away.

```elisp
(setq gc-cons-threshold (* 100 1024 1024))
```

`read-process-output-max` (also in that guide) made no measurable
difference here.

### Fuzzy completion matching (`fuzzyCompletion`)

By default, `textDocument/completion` fuzzy-matches your typed prefix
against candidate names: it tolerates typos and skipped characters (e.g.
typing `wdth` still offers `WIDTH`), and ranks results by match quality
(exact/contiguous/word-start matches first).

Set `svlsp.fuzzyCompletion` to `false` to turn this off:

```json
{ "initializationOptions": { "svlsp": { "fuzzyCompletion": false } } }
```

With it disabled, completion instead uses a strict, case-sensitive prefix
match — a candidate is offered only if its name literally starts with what
you typed — and results are returned in the server's own natural order,
unranked (no reordering by match quality).

| | `fuzzyCompletion: true` (default) | `fuzzyCompletion: false` |
|---|---|---|
| Typo/skip-tolerant (`wdth` → `WIDTH`) | Yes | No |
| Match rule | Case-insensitive subsequence | Strict, case-sensitive prefix |
| Result order | Ranked by match quality | Server's natural order |

Any value other than a JSON boolean `false` (missing, wrong type, or
`initializationOptions` absent entirely) leaves fuzzy matching on — you only
need to set this if you want to turn it *off*.

### Doc comments (`docComments`)

A comment block directly above a declaration — no blank line in between —
is recorded as that declaration's documentation, and shown by hover,
signature help and completion (fetched per item via `completionItem/resolve`):

```systemverilog
// Adds two numbers.
function int add(int a, int b);
```

When nothing is directly above, a comment after the declaration on the same
line is used instead (`int count; // number of items`). Separator lines
(`//-----`) and UVM tag lines (`// @uvm-ieee ...`) are dropped; a block made
only of those is no documentation. The same rules apply to `` `define ``s.

Storing the docs costs database space (the in-memory database of a live
session, and a `--build-db` file — for UVM about 190 KB, under 5% of a 4.3 MB
database). Set `svlsp.docComments` to `false` to collect none:

```json
{ "initializationOptions": { "svlsp": { "docComments": false } } }
```

Like `fuzzyCompletion`, anything other than a JSON boolean `false` leaves
it on. It applies to what the server compiles itself; a library database
has its docs decided when it is built (`--no-doc-comments`, below).

## Editor setup: Vim and Neovim

> **Status:** these configurations have not yet been run in a real Vim or
> Neovim. The server side was checked with a scripted client sending
> Neovim 0.11's Linux client capabilities: hover, definition, diagnostics,
> indexing progress, both `svlsp.*` commands and `--socket` all worked.

What every client needs to know:

- **Command.** `svlsp` over stdin/stdout, or `svlsp --socket` (see
  `--socket` below).
- **File types.** Vim and Neovim call `*.sv`/`*.svh` `systemverilog` and
  `*.v` `verilog`. `*.svi` isn't detected by either, and Vim 8.0 doesn't
  detect `*.vh` either; map those yourself.
- **Root.** The server finds the project config itself, walking up from
  each file's directory to the nearest `.svlsp.json`, `svlsp.json`,
  `.svlsp.f`, `svlsp.f` or `files.f`. The root the editor sends only
  chooses the socket in `--socket` mode, so use the same names as root
  markers.
- **Settings** go in `initializationOptions`, under `svlsp` (above).
- **File watching.** The server registers its watchers only if the client
  offers `workspace.didChangeWatchedFiles.dynamicRegistration`. Neovim turns
  that off by default on Linux, and the Vim clients listed below lack it
  (as far as we know). Without it, run `svlsp.refresh` after a branch
  switch, or use the `post-checkout` hook (see "Branch switches" below).
- **`--socket` and several editors.** A project's server serves one editor
  at a time. A second editor on the same project waits 5 s, then gets an
  error. If you keep several Vim instances open on one project, use plain
  `svlsp`.

### Neovim 0.11 and later (built-in client)

```lua
vim.filetype.add({ extension = { svi = 'systemverilog', vh = 'verilog' } })

vim.lsp.config('svlsp', {
  cmd = { 'svlsp' },                     -- or { 'svlsp', '--socket' }
  filetypes = { 'verilog', 'systemverilog' },
  root_markers = { '.svlsp.json', 'svlsp.json', '.svlsp.f', 'svlsp.f', 'files.f', '.git' },
  init_options = { svlsp = { fuzzyCompletion = true } },
  -- Opt in to file watching on Linux (Neovim's Linux watcher uses inotifywait).
  capabilities = { workspace = { didChangeWatchedFiles = { dynamicRegistration = true } } },
})
vim.lsp.enable('svlsp')

-- :SvlspRefresh, or :SvlspRefresh! for --rehash
vim.api.nvim_create_user_command('SvlspRefresh', function(o)
  for _, c in ipairs(vim.lsp.get_clients({ name = 'svlsp' })) do
    c:exec_cmd({ title = 'refresh', command = 'svlsp.refresh',
                 arguments = o.bang and { '--rehash' } or {} })
  end
end, { bang = true })
```

- **Completion.** Enable it with
  `vim.lsp.completion.enable(true, client.id, bufnr, { autotrigger = true })`
  in an `LspAttach` autocmd, or use nvim-cmp or blink.cmp. Docs come per
  item through `completionItem/resolve`.
- **Indexing progress** reaches `vim.lsp.status()` and the `LspProgress`
  autocmd; fidget.nvim shows it.
- **nvim-lspconfig** has configs for other SystemVerilog servers (verible,
  svls, svlangserver, veridian) on the same file types. Don't enable those
  alongside svlsp.
- **Neovim 0.5 to 0.10.** Register the same fields through nvim-lspconfig:
  `require('lspconfig.configs').svlsp = { default_config = { ... } }`,
  with `root_dir = require('lspconfig.util').root_pattern(...)` in place of
  `root_markers`. Then call `require('lspconfig').svlsp.setup({})`.

### Vim

| Client | Needs | Notes |
|---|---|---|
| [vim-lsp](https://github.com/prabirshrestha/vim-lsp) | Vim 8.0+ (`+job +lambda +timers`) | Hover opens in the preview window on Vim without popup windows (before 8.1) |
| [yegappan/lsp](https://github.com/yegappan/lsp) | Vim 9.0+ | |
| [coc.nvim](https://github.com/neoclide/coc.nvim) | Vim 8.1.2269+ or Neovim, Node.js | |
| [ALE](https://github.com/dense-analysis/ale) | Vim 8.0+ | Diagnostics and basic navigation |

vim-lsp:

```vim
au User lsp_setup call lsp#register_server({
  \ 'name': 'svlsp',
  \ 'cmd': {_ -> ['svlsp']},
  \ 'allowlist': ['verilog', 'systemverilog'],
  \ 'root_uri': {_ -> lsp#utils#path_to_uri(lsp#utils#find_nearest_parent_file_directory(
  \     lsp#utils#get_buffer_path(), ['.svlsp.json', '.svlsp.f', '.git']))},
  \ 'initialization_options': {'svlsp': {'fuzzyCompletion': v:true}},
  \ })
command! SvlspRefresh call lsp#ui#vim#execute_command#_execute({
  \ 'server_name': 'svlsp', 'command_name': 'svlsp.refresh', 'command_args': []})
```

coc.nvim (`:CocConfig`):

```json
{
  "languageserver": {
    "svlsp": {
      "command": "svlsp",
      "filetypes": ["verilog", "systemverilog"],
      "rootPatterns": [".svlsp.json", ".svlsp.f", ".git"],
      "initializationOptions": { "svlsp": { "fuzzyCompletion": true } }
    }
  }
}
```

Refresh with `:call CocAction('runCommand', 'svlsp.refresh')`.

## Checking what you actually built: `--version`

```bash
$ svlsp --version
svlsp 0.1.0 (git 307740b, Release build)
```

Prints the project version, the abbreviated commit `tools/build.sh` (or any
`cmake --build`) actually built from, and the build type, then exits
immediately — takes priority over every other flag if combined with any.
`-dirty` is appended to the commit if the source tree had uncommitted changes
to tracked files when it was built (the version is re-read from git on every
build, not only when CMake configures). Answers "is this `--output-dir` copy
actually the binary I think it is" in one command, instead of having to
rebuild from scratch and compare timestamps to rule out a stale copy.

## Logging parsed files: `--log-files`

Pass `--log-files <path>` on the command line to have `svlsp` log every file
it parses or reuses from cache:

```bash
svlsp --log-files /tmp/svlsp-files.log
```

The file is opened in append mode, so restarting the server doesn't erase
earlier runs' logs. Each `didOpen`/`didChange` compile logs the primary file,
plus one line for every `` `include``d file discovered while parsing it:

```
[parsed] /home/user/proj/top.sv
[parsed]   included: /home/user/proj/defines.svh
[parsed] /home/user/proj/top.sv (cached)
```

`(cached)` means the file's content hash hadn't changed since the last
compile, so it was skipped rather than reparsed. This is mainly useful for
confirming a multi-file project's full expected file set is actually being
parsed — e.g. spotting a misconfigured include path that silently leaves a
file out.

`--build-db` and `--lint` take it too, and log every file the build
compiles, in the same format:

```bash
svlsp --build-db vip.f --output vip.db --log-files /tmp/vip-files.log
```

## Timing requests: `--log-requests`

Pass `--log-requests <path>` to log how long the server itself spends on
each request and compile (appending, like `--log-files`):

```bash
svlsp --log-requests /tmp/svlsp-requests.log
```

```
[request] compile /home/user/proj/tb.sv wait 0.002 ms, run 812.440 ms
[request] textDocument/completion /home/user/proj/tb.sv:21:13 wait 0.001 ms, run 41.212 ms
[request] completionItem/resolve wait 0.001 ms, run 0.310 ms
```

Positions are the request's own, 0-based. `wait` is the time spent waiting
for another request or a background compile to finish; `run` is the
server's own work, excluding JSON (de)serialization and transport -- so the
latency the editor sees, minus `wait + run`, is transport and client-side
time. `compile` lines cover `didOpen`/`didChange`/`didSave` compiles (the
first one in a project also loads its library DBs and project files);
`recompile` lines are files recompiled because an `` `include``d file
was saved.

## The parse worker: `--parse-worker-max-rss`, `--parse-worker-idle`, `--in-process-parse`

The server parses in a separate process, a second `svlsp` it starts itself
(`svlsp --internal-parse-worker`, visible in `ps`). The parser keeps what
it learns in memory it never gives back: compiling a large unit live (UVM
as project sources, not as a `libraryDbs` database) grows it to ~7 GB.
In the worker that memory is released when the worker is replaced, so the
server's own memory stays small whatever it has compiled.

The worker stays alive between compiles (later parses are faster with
what it has learned). After a compile that leaves it above
`--parse-worker-max-rss <MB>` (default 1024; `0` = never replace it), it
is replaced once no compile has run for `--parse-worker-idle <seconds>`
(default 60; `0` = right after that compile). So while you edit, the
warm worker keeps recompiles fast (UVM compiled live: ~10 s per edit,
~19 s with a fresh worker), and when you stop, the memory goes back. The
peak of a large compile is the same either way; what the limit bounds is
what stays resident in an idle session. A worker that crashes is restarted and
the parse retried once; if that fails too, the file gets one error
diagnostic on line 1 ("the parser worker failed").

`--in-process-parse` parses inside the server instead (the behavior
before the worker). `--build-db` always parses in-process: it is a
one-shot run whose memory goes when it exits. `--log-files` logs each
worker start, each parse's time and size, and each replacement:

```
[worker] started pid 41203
[worker] pid 41203 walk 894581 ms (8650 KB in, 3601 KB out)
[worker] pid 41203 at 6626 MB > 1024 MB, recycled once idle 60 s
[worker] pid 41203 walk 9685 ms (299 KB in, 166 KB out)
[worker] pid 41203 at 6666 MB > 1024 MB, recycled once idle 60 s
[worker] pid 41203 idle 60 s, recycled
```

## A server that outlives the editor: `--socket`, `--daemon`

By default the editor starts `svlsp` and talks to it over stdin/stdout,
and the server exits with the editor. With `--socket` the server keeps
running after the editor closes, so the next editor session attaches to a
server that has already loaded the project.

- `svlsp` talks over stdin/stdout, as before.
- `svlsp --socket` is what the editor starts instead. It reads the
  editor's `initialize` to find the project root, connects to that
  project's server, starts one in the background if none is running, and
  passes messages between the editor and the server. The editor still
  talks over stdin/stdout, so only the command changes:

  ```elisp
  (lsp-register-client
   (make-lsp-client
    :new-connection (lsp-stdio-connection '("svlsp" "--socket"))
    :major-modes     '(verilog-mode)
    :server-id       'svlsp))
  ```
- `svlsp --daemon` runs the server itself in the foreground, for the
  current directory's project (`--root DIR` for another). Run it in a
  shell or tmux to load a project before you open the editor: it builds
  the project database at once (as `--build-db` would, in a child
  process), and the first editor session finds it ready.

How the server behaves:
- **One project, one editor at a time.** A second editor connecting while
  one is attached waits up to 5 s for that session to end, then gets the
  error "the server for DIR is in use by another editor". An editor whose
  project root isn't the server's is refused with an error naming the
  server's project.
- **Closing the editor ends the session, not the server.** The open
  buffers are forgotten; the parse worker and the project database stay,
  so reattaching costs a refresh, not a load.
- **It exits after 24 hours with no editor attached** (counted from the
  last detach, or from the start). `--idle-timeout 30m` (also `45s`, `8h`,
  `2d`; `0` = never) changes that. Close the editor after a work day and
  the server is still there the next morning.
- **It stops** on Ctrl-C, `kill` (SIGTERM) or a closed terminal (SIGHUP),
  and when its socket file is removed; it removes the file when it stops.
- **Memory while idle** is the server's own, ~50 MB, plus the parse
  worker until it is replaced (see the parse worker above).

The socket is `/tmp/svlsp-<uid>/<hash>.sock`, one per project root;
`svlsp --socket-path [DIR]` prints it. The directory is created mode 0700
and refused if another user owns it or can access it; the socket is mode
0600, and the server also refuses a connection from another user. `/tmp`
rather than `$XDG_RUNTIME_DIR`: systemd removes the latter when you log
out, which would cut off a server meant to outlive a logout. Give a path
of your own as `--socket PATH` / `--daemon PATH` (at most 107 bytes). A
server started by `--socket` logs to the socket's path with `.log` for
`.sock`; the flags given to `--socket` (`--log-files`, `--idle-timeout`,
the parse-worker flags, ...) are passed on to the server it starts. The
log says when an editor attaches or detaches, when the server will exit,
and why it stopped:

```
2026-11-15 21:39:50 [daemon] listening on /tmp/svlsp-1001/a42415aac0fb110f.sock (pid 10086) for /home/me/proj; idle timeout 24h
2026-11-15 21:39:52 [daemon] editor attached (connection from pid 10099)
2026-11-15 21:39:52 [daemon] editor detached (pid 10099); exits in 24h if none attaches
```

The socket is local to the machine; editors on other hosts can't reach
it.

## Background indexing

A project loads in the background. Opening a file starts its project's load
and returns at once. The load goes in this order:
1. the files that `` `include `` the opened file (its package);
2. the opened file itself;
3. the files declaring what it imports or extends;
4. the rest, in config order.

A request on an open file waits only for that file's own compile, not for
the whole project.

While the project indexes:
- Answers that need other files may be incomplete. Completion says so
  (`isIncomplete`), so the client asks again as you type.
- Diagnostics that depend on other files are held back until the load ends,
  so no false warnings appear. These are unknown declared types, missing
  call arguments and unresolved instantiations. Parse errors are published
  at once.
- Clients that support work-done progress (lsp-mode does) show
  "svlsp: indexing 12/120 units" in the mode line.

The `svlsp.waitForIndexing` command (`workspace/executeCommand`) answers
once no load or refresh is queued or running. It is meant for scripts and
tests.

## Include and preprocessor errors

In a file that belongs to a project, an `` `include `` that svlsp can't
follow is a diagnostic on the directive. It is reported in the file that
holds the directive, even when that file is itself included and never
opened. The squiggle runs from the backtick to the end of the file name.

| Message | Severity | Meaning |
|---|---|---|
| `` `include: cannot find "x.svh" `` | Error | Not beside the including file, and not in any `includeDirs`. |
| `` `include: cycle detected for "/path/a.svh" `` | Error | The file includes itself, directly or through others, with no include guard to stop it. |
| `` `include: depth limit exceeded (cycle?) `` | Error | Includes are nested more than 17 levels deep. |
| `` `include: cannot open "/path/x.svh" `` | Error | The file exists but can't be read. |
| `` `include: missing or malformed filename `` | Error | No `"name"` or `<name>` after `` `include ``. |
| `` `include: macro `HDR is not defined `` | Error | `` `include `HDR `` with no `` `define HDR `` before it. |
| `` `include: `HDR does not expand to a file name (...) `` | Error | `HDR`'s text is not exactly one `"name"` or `<name>`. |

A name with a directory in it is looked up with that directory kept: with
`+incdir+a`, `` `include "b/c.sv" `` first tries `b/c.sv` beside the
including file, then `a/b/c.sv`. It never reads `a/c.sv`. Headers that `c.sv` includes by
bare name are then found beside it, in `a/b/`.

The file name may come from a macro (`` `define HDR "agent_cfg.svh" ``,
then `` `include `HDR ``; function-like macros work too). The macro is
expanded with the definitions in force at the directive, so redefining it
between two includes picks two files. The macro can be defined in the file,
in a header included before, or in the project's `defines`.

The rest of the file is still compiled without the included text, as a
simulator would. Symbols that file would have declared are therefore
missing, and their uses may be flagged as well.

A file svlsp compiles on its own, outside any project, gets no include
errors. It has no `includeDirs`, so every library `` `include `` (such as
`uvm_macros.svh`) would be reported. Add the file to a project's `files`,
with the right `includeDirs`, to see them.

The error goes away when the file appears. That happens on the next compile
of the including file, or on a refresh when files change on disk (see
[Branch switches](#branch-switches-file-watching-and-svlsprefresh)). It
comes back when the file is removed.

Other preprocessor errors in a project file are reported the same way, on
the line where they are found:

| Message (examples) | Severity |
|---|---|
| `` undefined macro `NAME` `` | Error |
| `` `endif without `ifdef ``, `` `else without `ifdef ``, `` duplicate `else ``, `` unterminated `ifdef/`ifndef block `` | Error |
| `` macro `M`: missing required argument `B` ``, `` macro `M`: expected at most 2 args, got 3 `` | Error |
| `` `define: malformed parameter list for `M` ``, `` unterminated stringification `" `` | Error |

An undefined macro is often a define that the build passes but the
project's `defines` doesn't list. Add it there. If the macro comes from a
header the simulator reads earlier in the filelist (often
`uvm_macros.svh`), see [Pre-includes](#headers-read-before-every-file-preincludes).

### A note at the `` `include `` in the file you have open

Errors in an included file are reported on that file, and an editor shows
a file's diagnostics only while it is open. So the file you are editing
gets a note as well. Each `` `include `` in it whose file has include or
preprocessor errors, or reads another file that does, is marked with an
Information diagnostic:

```
this `include reads a file with an error: common.svh:3: `include: cannot find "uvm_macros.svh"
this `include reads files with 5 errors: common.svh:3: ...; deep.svh:7: ...; and 3 more
```

When the error is nested, the note goes on the outermost `` `include ``, the
one in your file. Include errors are named first, since they usually cause
the rest. The note goes away when the errors are fixed.

## Macros across files: one compilation unit, in file order

svlsp compiles a project's files as one compilation unit, in the order its
config lists them, the way a simulator compiles a filelist (IEEE 1800-2017
3.12.1, the "all files on a command line" model). A `` `define `` holds
from where it is read: in the rest of its file, and in every file listed
after it. It holds until an `` `undef `` or `` `undefineall `` ends it.
Packages, modules and classes don't limit it: a `` `define `` inside
`package ... endpackage` is still defined after `endpackage`, and in later
files that don't import the package.

So:
- A file that uses a macro an earlier file defines, without including that
  file, is not an error, and the macro expands there.
- A file listed *before* the define still gets `` undefined macro ``, as
  it would in the simulator.
- `` `ifdef `` / `` `ifndef `` see the same macros. A header with an
  include guard is read by the first file that includes it. Later files
  that include it skip its text and still have its macros.
- When several files share one guard name, the first file in the list
  takes the guarded text. Reordering the list changes which file that is.
- Go-to-definition, hover and signature help on a macro open the
  `` `define `` in effect where it is used: the last one read before it in
  the file order.

**The order matters.** Keep `files` (or the `.f`) in the order your
simulator compiles. Reordering the list, or editing or removing a
`` `define ``, recompiles only the later files that used one of the macros
whose meaning changed.

What is not in the order: a file opened outside any project, and files
added by `-y` / `-v` library resolution. These are compiled on their own
as before, with the config's `defines` and `preincludes` only.

## Headers read before every file: `preincludes`

Use pre-includes for headers no file of the list reads. A typical one is
`uvm_macros.svh` from a UVM install, when no listed file includes it
before the files that use its macros. A header read by an earlier file of
the list needs no pre-include (see above).

List those headers as pre-includes. Each is read before every file of the
project, as if the file started with an `` `include `` of it (like
`gcc -include`):

```json
{ "files": ["tb.sv"], "includeDirs": ["uvm/src"], "preincludes": ["uvm_macros.svh"] }
```

In a `.f` filelist, use one `-svlsp_preinclude` per header:

```
+incdir+uvm/src
-svlsp_preinclude uvm_macros.svh
tb.sv
```

A name is looked for beside the config first, then beside each file and in
the `includeDirs`, including those a library DB adds. An absolute path is
used as is. The header's own declarations are stored once, as its own.
Editing the header, or changing the list, recompiles the project's files.

The server reports each pre-include once. The file it is read from goes to
the log (`*lsp-log*` in lsp-mode). One that is not in any include dir is a
warning, and `--build-db` prints it as `svlsp: warning: pre-include ...`.
It is then skipped. It is not reported as an error in each file.

Conditionals inside a `` `define `` body (`` `ifdef ``, `` `ifndef ``,
`` `elsif ``, `` `else ``, `` `endif ``) are evaluated each time the macro is
used, against the macros defined at that point, as a simulator does. An
unbalanced one is reported at the line that uses the macro, with
"in the body of macro `` `M ``". Macros inside a string literal are not
expanded.

## Import errors

In a file that belongs to a project, an `import` or `export` that names
something svlsp can't find is a Warning. The squiggle covers the name it
can't find.

| Message | Meaning |
|---|---|
| `'x' is not declared in package 'p'` | `import p::x;` or `export p::x;`, but `p` declares no `x` and doesn't export one. If another package declares `x`, the message adds "(declared in q)". |
| `unknown package 'p'` | `import p::...;` of a package neither the project nor an attached library DB declares. Often a file the project's `files` doesn't list. |

A name counts as declared by `p` if `p` declares it (any kind: class,
typedef, enum literal, parameter, variable, function, task, covergroup,
sequence, property, `let`, checker, nettype), or if `p` exports it
(`export q::x`, `export q::*` of a package that has it, or `export *::*`).
`import std::*` is never flagged.

Like unknown types, import errors are held back while a project indexes.
A warning goes away as soon as the package, or the name in it, is
compiled. Removing a name from a package re-flags the files that import
it on the next refresh
([Branch switches](#branch-switches-file-watching-and-svlsprefresh)) or
when they are recompiled.

## Covergroup options

`option.` and `type_option.` complete the members the LRM allows where
they are written (IEEE 1800-2017 Tables 19-1 to 19-4): in a covergroup,
a coverpoint or a cross, or procedurally through an instance
(`cg.option.`, `cg.cp.option.`) or the type (`cg_t::type_option.`),
where the members only a covergroup definition may set are left out.
Hover on a member shows its type, default, the levels it may be set at
and the LRM's description.

These are reported as errors, with the diagnostic code `coverage`:

- a member that isn't an option (`option.bogus`), or isn't one of this
  kind (`type_option.at_least`);
- a member set where its level doesn't allow it (`option.auto_bin_max`
  in a cross);
- the same option set twice in one covergroup, coverpoint or cross;
- `per_instance`, `get_inst_coverage`, `auto_bin_max`,
  `detect_overlap` or `type_option.strobe` assigned outside the
  covergroup definition.

Coverpoints and crosses are symbols of their own: a labelled one, and an
unlabelled coverpoint of a single variable (named after it), show in
document symbols and resolve in `cg.cp.` and `cg_t::cp::`.

## Functions without a return type; `return` checks

A function written without a return type (`function f(...)`), or with
only signing and packed dimensions (`function [7:0] f`, `function signed
[3:0] f`), returns `logic` with them (IEEE 1800-2017 13.4) -- it is not
`void`, and the `return` statement doesn't change it. Hover shows the
type, `logic [7:0] f(...)`, marked "(implicit return type, LRM 13.4)".
On the function's name inside its own body, hover says it is the
variable holding the return value (13.4.1).

These are errors, with the diagnostic code `return`: `return;` with no
value in a non-void function, and `return` with a value in a `void`
function, a task or a constructor. A `return` in a `randsequence`
production is not checked.

## `bind`

```systemverilog
module tb_binds;
  bind cpu cpu_checker u_chk (.clk(clk), .busy(state == BUSY));
  bind cpu cpu_cov #(.W(DATA_W)) u_cov (.*);
endmodule
```

The names in a bound instance's parameter and port connections are the
target's (IEEE 1800-2017 23.11): `clk`, `state`, `BUSY` and `DATA_W`
above are `cpu`'s, as if the instance were written at the end of `cpu`
-- its ports, declarations and imports, not `$unit`'s and not anything
`tb_binds` declares with the same name. Definition, hover, completion,
signature help, references and rename follow that. A target signal's
references include its uses in every bind into its module. The target
may be a module, an interface, an instance list (`bind cpu : u1, u2
...`) or an instance path (`bind top.u_cpu ...`), resolved through the
instances' module types. The bound instance belongs to a module target:
`u_chk` is found as a member of `cpu`. A target svlsp knows nowhere
leaves the connections resolved where the `bind` is written.

These are reported with the diagnostic code `bind`:
- a target that names no module, interface or instance (a warning);
- a bound instance name the target already declares, or that another
  bind adds to it too (an error);
- a module or program bound into an interface, where only an interface
  or a checker may go (an error).

`.*` connections are not navigable yet.

## Names svlsp can't follow

Sometimes svlsp can't tell what a name refers to: the receiver's type is
unknown (`unknown_t h; h.cnt`), the package wasn't imported, or the name is
inside a macro body whose arguments could be anything. In that case it
guesses: it takes the best declaration with that name anywhere. What each
feature does with that guess:

- Hover, go to definition, type definition, implementation, call and type
  hierarchy, references, highlights, signature help and inlay hints all
  show the guess.
- Diagnostics never act on a guess. For example, the missing-argument
  check skips any call whose function it can't find exactly.
- Rename won't start from a guessed name; it says why instead. Started
  from a real declaration, it also renames a guessed use, but only if go
  to definition on that use lands on the symbol being renamed (or a
  method it overrides).

A member of a built-in type (`q.size()`, `s.len()`, `mbx.put(x)`) is never
taken for a user method of the same name. Hover shows the built-in member,
and signature help and inlay hints show its arguments. `$display` and the
other system tasks get a hover as well.

References, rename, incoming calls and workspace symbols stop if the
editor sends `$/cancelRequest`. After a file is compiled, svlsp asks
clients that support it to refresh semantic tokens, inlay hints and code
lenses (`workspace/*/refresh`), so other open files catch up.

## Protected (encrypted) code: `` `pragma protect ``

Vendor IP often comes encrypted (IEEE 1800 §34):

```systemverilog
package ip_pkg;
`pragma protect begin_protected
`pragma protect key_block
...base64...
`pragma protect data_block
...base64...
`pragma protect end_protected
endpackage
```

svlsp skips everything from `` `pragma protect begin_protected `` to
`` `pragma protect end_protected `` (and VCS's `` `protected `` ...
`` `endprotected ``): the encrypted lines are no syntax error. An envelope
with no end is an Error at its begin. `` `pragma protect begin `` / `end``
(plain code marked for encryption) is parsed as usual.

Names declared inside an envelope can't be seen, so a use of one doesn't
resolve. Where protected code could declare the name, svlsp gives an
**Information** note instead of the Warning:

```
unknown type 'hidden_t'; it may be declared in protected code (ip_pkg.sv:2)
```

| The unresolved name | Protected code in reach |
|---|---|
| a type `T` | an envelope in a scope around the use (the module, class, package), in a package imported there, or at file level (outside any module or package) |
| a qualified type `p::T` | an envelope in `p`; at file level, when `p` itself is unknown |
| `import p::x` | an envelope in `p` |
| `import p::*` of an unknown `p`, an unknown module | an envelope at file level |

An envelope at file level (a whole encrypted file) can declare any
package, module or class, so it turns every unknown type in the project
into a note. The note names the envelope.

Encrypted code rarely changes, which makes it a good fit for a
[pre-built library database](#pre-building-a-library-database---build-db):
the envelopes are recorded there too, and a project attaching it gets the
same notes.

To get no diagnostic at all for such names instead of the note:

```json
{ "initializationOptions": { "svlsp": { "protectedNotes": false } } }
```

and `svlsp --build-db ... --no-protected-notes` for a database built
ahead.

## Lint rules: `.svlsp-lint.json`

A project can add its own checks. Put a `.svlsp-lint.json` beside the
project config (`.svlsp.json` or `.svlsp.f`), or name another file with
the config's `"lintRules"` key. Its findings show as diagnostics while
you type, a moment after the compile's own. An edit to the rules file
takes effect without a restart: the server watches files named
`*lint*.json`, and `svlsp.refresh` rereads it too.

```json
{
  "rules": [
    { "id": "class-name", "match": "declaration", "kind": "Class",
      "name": "^(?![a-z][a-z0-9_]*_c$)", "severity": "warning",
      "message": "class '{name}' should be snake_case and end in _c" },
    { "id": "no-display", "match": "text", "pattern": "\\$display\\b",
      "within": ["Class"], "severity": "warning",
      "message": "use `uvm_info, not $display, in a class" },
    { "id": "active-low", "match": "declaration", "kind": "Port",
      "name": "(rst|reset)(?!_n$)", "severity": "info",
      "message": "active-low port '{name}' should end in _n" },
    { "id": "no-set-config", "match": "call",
      "name": "^set_config_(int|string|object)$", "severity": "warning",
      "message": "{name} is deprecated: use uvm_config_db" },
    { "id": "internal-imp", "match": "type", "name": "^uvm_.*_imp$",
      "excludeFiles": ["env/**"], "severity": "info",
      "message": "'{name}' is meant for env/ only" },
    { "id": "begin-end", "match": "text", "severity": "warning",
      "pattern": "\\b(?:(?:if|for|foreach|while|repeat)\\s*\\(|forever\\b|else\\b(?!\\s*(?:if\\b|\\$)))(?!.*(?:\\bbegin\\s*(?::\\s*\\w+\\s*)?|\\{)\\s*$)",
      "message": "use begin ... end here" }
  ],
  "overrides": [
    { "source": "reference", "files": ["legacy/**"], "severity": "info" },
    { "source": "call", "message": "missing argument 'phase'", "severity": "off" }
  ]
}
```

Every rule has:
- `id` (unique), `severity` (`error`, `warning`, `info` or `hint`;
  default `warning`) and `message`.
- `match`, what the rule looks at:
  - `declaration`: each name the file declares. Filters: `kind`
    (`Class`, `Port`, `Signal`, `Function`, ...; one or a list),
    `name`, `type` (the declared type as written) and `scope` (where
    it is, `pkg::cls`). All the given ones must match.
  - `text`: a regex over each line. `in` is `code` (the default:
    comments and strings are blanked first), `comments` or `any`.
  - `call`: each function or task call. `name` is the callee;
    `qualifier` the `C::` or `pkg::` before it.
  - `type`: each use of a type name, as `name` and `qualifier`. Type
    uses are recorded where svlsp checks declared types, so a file it
    doesn't check that way has none.
- `within` (optional): the kinds of the innermost enclosing scope where
  the rule applies: Module, Interface, Program, Package, Class,
  Function, Task, Sequence or Property.
- `files` / `excludeFiles` (optional): globs relative to the config's
  directory (`*`, `**`, `?`), or absolute. Without `files`, a rule
  looks at the files under the config's directory. A UVM checkout
  outside it is left alone unless a rule's `files` names it.
- `enabled: false` turns a rule off.

The message can use `{name}`, `{kind}`, `{type}`, `{scope}`, `{match}`
(the matched text) and `{1}` ... `{9}` (the pattern's groups). Regexes
are ECMAScript, so lookahead works and lookbehind doesn't. Text rules
read one line at a time: the `begin-end` rule above wants `begin` on the
`if`'s own line. A file's text rules stop after 50 ms, with a note on
line 1 saying so; lines longer than 4 KB are skipped.

A rule that doesn't load (a bad regex, a missing field, an unknown
kind) is an error on the rules file, at the rule; the other rules still
run.

**Overrides** change the severity of any diagnostic, svlsp's own
included, or turn it `off`. Each matches on any of `source` (`syntax`,
`call`, `reference`, `import`, `library`, `coverage`, `return`, `bind`, `lint`), `rule` (a lint rule
id), `message` (a regex) and `files` / `excludeFiles` (here, without
`files`, every file). When several match, the last one wins.

**Comments** silence diagnostics where they are:

```systemverilog
x = y; // svlsp-disable-line
// svlsp-disable-next-line begin-end, call
if (a) x = 1;
/* svlsp-disable reference -- generated code */
...
// svlsp-enable reference
```

Each takes rule ids or source names, separated by spaces or commas, and
none means all. `svlsp-disable` lasts until a matching `svlsp-enable`,
or to the end of the file. A `--` ends the list, so a reason can follow
it.

Overrides and comments apply when diagnostics are shown. The database
keeps what the checks found (`v_diagnostics`, with the rule id in
`rule`).

**In CI: `svlsp --lint`.**

```sh
svlsp --lint .svlsp.json                    # exit 1 on any error
svlsp --lint .svlsp.json --fail-on warning  # ... or warning
svlsp --lint .svlsp.json --output proj.db   # keep (and reuse) the database
```

It loads the project as `--build-db` does, then prints each diagnostic
of the project's files as the editor shows it, sorted, one per line:

```
/work/env/drv.sv:12:7: warning: class 'Driver' should be snake_case and end in _c [class-name]
/work/env/drv.sv:40:5: warning: use begin ... end here [begin-end]
```

The bracket holds the rule id, or the source of a built-in check. The
exit code is 1 when a diagnostic is at the `--fail-on` severity
(`error`, `warning`, `info`, `hint` or `none`) or worse, 2 when the
project can't be loaded, else 0. `--build-db` lints too, so a
pre-built database has the findings.

## Formatting: `formatter`

svlsp has no formatter of its own. `lsp-format-buffer` and
`lsp-format-region` (`textDocument/formatting`, `rangeFormatting`) run the
one named in `.svlsp.json`:

```json
{
  "files": ["top.sv"],
  "formatter": {
    "command": ["verible-verilog-format", "-"],
    "rangeArgs": ["--lines", "{startLine}-{endLine}"]
  }
}
```

- `command` gets the buffer's text on stdin and writes the formatted text
  on stdout. It runs in the config's directory, with a 5 s limit.
- `rangeArgs` are added for a region; `{startLine}` and `{endLine}` become
  its 1-based lines. Without them only whole buffers are formatted.
- The result is applied as line edits: unchanged lines keep their place,
  so the cursor and markers stay put.
- A failure (a non-zero exit, a timeout, no output) leaves the buffer
  alone and shows the formatter's stderr.

**The command is the project's.** Opening a project never runs it: it runs
only when you ask to format. Look at a project's `formatter` before
formatting in a checkout you don't trust, as you would its build scripts.

## Code lens: `codeLens`

With `"codeLens": true` in `.svlsp.json`, a class with subclasses shows
"N subclasses" above it, and a method a subclass overrides "overridden in
N". It is off by default: lsp-mode shows lenses whenever a server offers
them (`lsp-lens-enable`), and they push lines down.

A lens runs the command `svlsp.showImplementations` with three arguments:
the file's URI, the position, and the locations (VS Code's
`editor.action.showReferences` shape). An editor with a handler for it
can list them; lsp-mode, for example:

```elisp
(lsp-register-client
 (make-lsp-client
  ;; ... :new-connection, :major-modes, :server-id as before ...
  :action-handlers
  (ht ("svlsp.showImplementations"
       (lambda (command)
         (let ((locations (elt (gethash "arguments" command) 2)))
           (lsp-show-xrefs (lsp--locations-to-xref-items locations) nil t)))))))
```

Without a handler the server goes to the first one (`window/showDocument`).

## A project database built ahead: `database`

A project's database is a file, so it lasts between sessions. By default
it is `$XDG_CACHE_HOME/svlsp/<hash of the config's path>.db` (`~/.cache`
when `XDG_CACHE_HOME` is unset), so nothing appears in your tree, and two
checkouts of one repo get two databases. To choose the file yourself:
- `"database": "project.db"` in `.svlsp.json`, relative to the config;
- `-svlsp_db project.db` in a `.f` filelist;
- `initializationOptions.svlsp.database`, which wins over the config.

`"database": ":memory:"` (or `-svlsp_db :memory:`) keeps the project in
memory, as before: it is compiled from scratch every session. A file
opened outside any project is always compiled into memory.

With a database file:
- The next start reads it and compiles only the files whose contents
  changed. Each file is checked by size and mtime, and its hash only when
  those differ.
- It can be built outside the editor, before you start one, with the same
  command as a library database:

  ```sh
  svlsp --build-db .svlsp.json --output project.db
  ```

  Rerunning it updates the file in place, and only what changed is
  recompiled.

One process writes a database at a time. A lock file, `project.db.lock`,
sits beside it:
- **A `--build-db` is still writing it when the server starts.** The server
  answers from what the build has committed so far. Once the build is done,
  the server takes the file over and refreshes it.
- **Another server has it open.** The second server copies it into memory
  and never writes the file.
- **`--build-db` while a server has it open.** It exits at once ("svlsp pid
  N has it open; it refreshes it itself"). `--wait` makes it wait instead.

Other notes:
- Text you haven't saved is compiled into the database as it is. The next
  start recompiles that file from disk.
- A database written by another svlsp build is reset and rebuilt.
- A server uses one database. A second project with a different
  `database` setting shares the first one, and a message is logged.

## Reading the database from other tools

A project's database, and a library's, is a plain SQLite file. Other
programs can read it, read-only, while svlsp runs. Read it through its
`v_*` views (schema 22 and later): design units, instances, ports, classes,
class members, imports, diagnostics. [db-schema.md](db-schema.md)
describes them, with example queries.

`tools/svlsp_graph.py` is one such reader. Give it a project's config, and
it writes an HTML page of the design's module hierarchy and the
testbench's UVM structure:

```sh
python3 tools/svlsp_graph.py .svlsp.json -o design.html
```

## Branch switches: file watching and `svlsp.refresh`

When files change outside the editor, as on a `git checkout`, the server
refreshes the project: it rereads the config and recompiles only the files
whose inputs changed. Files gone from the config or from disk lose their
rows, and the cross-file checks re-run where declarations changed.

The server learns about the change in one of three ways:
- **File watching.** The server asks the client to watch `*.sv`, `*.svh`,
  `*.v`, `*.vh`, `*.svi` and `*.f` files and the config files. The events of
  one checkout are coalesced into one refresh, half a second after they
  stop. Events for files you have open are ignored, because the buffer is
  the truth. lsp-mode watches with file-notify. On a large tree it may ask
  before watching more than `lsp-file-watch-threshold` directories, and
  Linux's `fs.inotify.max_user_watches` may need raising.
- **The `svlsp.refresh` command** (`workspace/executeCommand`) refreshes
  every loaded project. With the argument `"--rehash"` it reads every file
  instead of trusting size and mtime. In Emacs:
  `(lsp-request "workspace/executeCommand" '(:command "svlsp.refresh"))`.
- **A `post-checkout` git hook** keeps a project database fresh with no
  editor open:

  ```sh
  #!/bin/sh
  # .git/hooks/post-checkout
  svlsp --build-db .svlsp.json --output project.db >/dev/null 2>&1 &
  ```

  When a server has the database open, the hook's `--build-db` leaves it to
  the server.

## Pre-building a library database: `--build-db`

For a large, rarely-changing dependency (UVM, verification IP) that's
reused unmodified across many projects, you can compile it once into a
standalone database file instead of paying that compile cost inside every
project's own server session:

```bash
svlsp --build-db /path/to/uvm.f --output /path/to/uvm.db
```

`<config-path>` is either a `.svlsp.json` manifest or a `.f`/`.svlsp.f`
filelist — the same two formats a live project already uses, dispatched by
extension. `svlsp` compiles every file it resolves (including anything
pulled in via `-y`/`-v` library resolution) into a fresh SQLite database at
`<db-path>`, prints a one-line summary, and exits — it never enters the
normal `initialize`/stdio server loop in this mode.

While it works, a single in-place counter on stderr tracks progress —
`compiled/total` files seen so far. The total file count isn't known
upfront (transitive `` `include ``s and -v/-y library resolution both
discover more files as compilation proceeds), so it starts at the
project's own explicit file count and grows to match once that's
exceeded:

```
svlsp: compiling... 87/143 files
svlsp: built '/path/to/uvm.db' -- 143 files compiled, 0 diagnostics
```

Each `` `include ``d file counts the moment it's actually resolved, not only
once its enclosing top-level file finishes compiling — this matters for a
library like UVM whose whole source tree is reached through one top-level
file (`uvm_pkg.sv`) that `` `include ``s everything else: the counter still
ticks up file by file as each one is discovered, rather than sitting at
`1/1` for the entire build and then jumping straight to the final count.

Add `--no-doc-comments` to leave doc comments (see
[`docComments`](#doc-comments-doccomments)) out of the database, for a
smaller file:

```bash
svlsp --build-db /path/to/uvm.f --output /path/to/uvm.db --no-doc-comments
```

**Resources.** Building the full UVM library takes about 14 minutes and
peaks at about 7 GB of memory (one job; don't run several at once on a
small machine). A project that uses the finished database instead is
cheap: a server for a UVM testbench with `libraryDbs` peaks at ~55 MB.
Opening a large library's own sources as a live project (no database)
costs the server the same as building it, and the server keeps that
memory until it exits -- see plan.md §6.33.

The setting is recorded in the database with the building binary's version,
so rebuilding into the same `<db-path>` with the flag added or removed
recompiles every file rather than keeping the cached ones as they were.

`--jobs N` parses N files at once (default 1). Commits stay one at a time,
and they take about half the time on a multi-unit project, so the gain is
small: about 10% on a 120-unit testbench with 4 jobs, for 2.5 times the
memory.

`--build-db` requires `--output`; the reverse (`--output` with no
`--build-db`) is ignored and the server starts normally. A bad or
unreadable `<config-path>` exits with status 1 and an error on stderr,
without creating `<db-path>` at all.

**Each flag's value must be the literal argument immediately following
it** — `--build-db` and `--output` can appear in either order relative to
*each other* (`--build-db <config> --output <db>` and `--output <db>
--build-db <config>` both work), but a flag's own value can't be pushed
past another flag. `--build-db --output <db> <config>` (both flags grouped
before their values) is rejected with a usage error rather than silently
misparsed — it would otherwise consume the literal string `--output` as
`<config-path>`.

## Using a pre-built library database: `libraryDbs`

Once you have a database built with `--build-db`, point your own project's
config at it so its symbols become part of your project's hover/definition/
completion results, without recompiling the library yourself. In
`.svlsp.json`:

```json
{ "files": ["top.sv"], "libraryDbs": ["/path/to/uvm.db"] }
```

Or in a `.f`/`.svlsp.f` filelist, one path per `-svlsp_library_db` (repeat
the switch for more than one library DB):

```
top.sv
-svlsp_library_db /path/to/uvm.db
```

Each path is attached read-only to the project's own database at load time.

**Checking that it was attached.** When a project loads, each library DB
it lists is reported once: an attached one is logged with its counts
(`window/logMessage` -- lsp-mode's `*lsp-log*` buffer -- and stderr),

```
svlsp: attached library DB /vip/uvm/uvm.db (152 files, 4120 symbols) for /proj/.svlsp.f
```

and one that can't be used is a warning (`window/showMessage` -- the echo
area and `*Messages*` -- and stderr) naming the config that lists it:

```
svlsp: library DB /proj/uvm.db (listed in /proj/.svlsp.f) does not exist
```

The other warnings: a file that isn't an svlsp database, an empty one, one
built by a newer svlsp, and one whose recorded include dirs don't exist on
this machine (its macro headers then won't be found -- add a `+incdir+`).
A DB that doesn't exist or can't be read is not attached, and nothing is
created at its path. `--build-db` prints the same warnings for the
library DBs of the config it builds.
Library symbols become visible the same way any other file's top-level
symbols already are — including through a wildcard import
(`import uvm_pkg::*;`) that reaches a package declared entirely inside the
attached database. There's nothing further to configure; hover, go-to-definition,
and completion all pick this up automatically once `libraryDbs` is set.

**Current limitations:** this makes library symbols visible for
name/scope-based lookups (hover, definition, completion), but a module or
interface defined *only* inside an attached library database still won't
resolve if you *instantiate* it directly (library content reused this way
is expected to be `import`'d, not instantiated) — this is a workflow for
sharing packages/classes (UVM-style verification code), not RTL modules.
Opening a library file directly (e.g. by following a definition link into
one) also won't show its own outline or diagnostics yet.

**Stale library databases.** A database built with `--build-db` records
each source file's size, mtime and content hash. Each time the project
loads or refreshes, the server checks an attached `libraryDbs` database
against its files. Only files whose size or mtime changed are read, so
UVM's 166 files take a few milliseconds. svlsp doesn't own this file, so
it never rebuilds it. Instead it warns once per session, with a
`window/showMessage` and on stderr:

```
svlsp: /path/to/uvm.db is stale: 3 of 166 files changed since it was built, e.g. ... (rebuild it with svlsp --build-db)
```

A database built before schema v17 recorded no stat data, so it is
never reported. For CI, `--check` tells without writing anything:

```sh
svlsp --build-db uvm.f --output uvm.db --check   # exit 0 up to date, 1 stale, 2 error
```

## Lazily building and caching a library database: `libraryDbSources`

If you'd rather not run `--build-db` yourself ahead of time, point at the
library's own source config instead of a prebuilt database, and let
`svlsp` build-and-cache it automatically the first time it's needed:

```json
{
  "files": ["top.sv"],
  "libraryDbSources": [
    { "config": "/vip/uvm/uvm.f", "cache": "/var/cache/svlsp/uvm-1.2.db" }
  ]
}
```

Or in a `.f`/`.svlsp.f` filelist:

```
top.sv
-svlsp_library_db_source /vip/uvm/uvm.f /var/cache/svlsp/uvm-1.2.db
```

`config` is another `.svlsp.json`/`.f` describing the library's own files —
exactly what you'd hand to `--build-db` directly. At load time: if `cache`
already exists on disk, it's used as-is (no recompiling); if it doesn't,
`svlsp` builds it from `config` first (the same work `--build-db` does),
writes it to `cache`, and then uses it — so the first project to load pays
the library's compile cost once, and every later load (this project or any
other pointing at the same `cache` path) reuses it for free. From this
point on it behaves exactly like a `libraryDbs` entry pointing at `cache`.

**A stale `cache` is rebuilt.** svlsp owns this file, so when the check
above finds it stale, svlsp rebuilds it in the background before the
project's files compile. The rebuild works on a copy and is incremental:
only the changed files are recompiled. The copy is then renamed into place
and attached again. There's no cycle detection between
`libraryDbSources` chains (library A's source depending on library B, whose
own source points back at A) — keep dependency configs acyclic.
