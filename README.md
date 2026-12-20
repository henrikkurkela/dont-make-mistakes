# Don't Make Mistakes

A simple local network OpenAI endpoint compatible harness for Windows 9x based computers, with CLI and native Win32 GUI frontends. Fully vibe coded with Mistral 5 NemoChonk Nano. The CLI and GUI have both been tested on Windows 98SE; both target the Windows 9x API level.

The name is a joke on prompt engineering: instead of asking a model to "don't make mistakes", this project gives it a small, careful set of tools and lets it get on with the job.

## Idea

Don't Make Mistakes is a C++ harness for an OpenAI-compatible local model endpoint, with CLI and native Win32 GUI frontends. It provides interactive chat, conversation history, an optional system prompt, and native file tools so the model can inspect and modify files on the Windows 98 machine itself.

The harness is written in C++98 and uses Winsock 1.1, avoiding modern Windows APIs and runtime dependencies where possible. Both frontends target Windows 9x and have been tested on Windows 98 Second Edition.

## Features

- Interactive CLI chat with Enter to send and ESC to quit
- Native Win32 GUI with Enter-to-send chat, commands, and the same file-tool workflow
- Optional first message from the command line
- In-memory conversation history across turns
- Optional system prompt from `agents.md`
- Native model tool calling:
  - `list_directory`
  - `search_files`
  - `search_content`
  - `file_info`
  - `read_file`
  - `edit_file`
  - `create_file`
  - `move_file`
  - `copy_file`
  - `create_directory`
  - `delete_file`
  - `delete_directory`
  - `get_os_version`
  - `run_command` (restricted to configured compilers, with no shell)
- Automatic tool-call loop: the model can inspect and change workspace files, receive tool results, and continue until it gives a final answer
- Optional token-based autocompaction of older conversation history
- Token usage statistics with `/stats`
- Dry-run validation and temporary-file-plus-replacement text writes for safer file changes
- Interactive commands and arrow-key input history
- CRLF line-ending normalization for text file writes
- Workspace-confined file-tool paths and protection for local configuration files

Automatic file and command tools require an endpoint that supports OpenAI-compatible function calling.

## Requirements

- Windows 9x, including Windows 98 Second Edition
- An OpenAI-compatible HTTP endpoint; autocompaction additionally requires Basalt's template and tokenization APIs
- A MinGW GCC toolchain with compiler, linker, make, and runtime libraries; Dev-C++ is optional
- A model name and API key for the endpoint

## Setup

1. Copy `config.example.xml` to `config.xml` beside the executable (`harness.exe` or `harness_gui.exe`), or use the CLI's `-c` option to select another config file.
2. Fill in the endpoint's `model` and `api_key` attributes, and adjust `host`, `port`, `path`, and optionally `workspace` if needed.
3. Optionally copy `agents.example.md` to `agents.md` beside the executable (or use the CLI's `-a` option to select another system-prompt file) and add a system prompt.
4. Build from this directory using your MinGW toolchain. The default target builds both frontends:

   ```bat
   mingw32-make.exe
   ```

   Build only the CLI or GUI with `mingw32-make.exe cli` or `mingw32-make.exe gui`. The individual `harness.exe` and `harness_gui.exe` targets also work.

   Build the separate regression executable with `mingw32-make.exe tests`, or build and run it with `mingw32-make.exe test`. The test executable is not linked into either production frontend.

   If your MinGW directory differs from the Makefile default, override it:
   ```bat
   mingw32-make.exe MINGW_DIR=C:/path/to/mingw
   ```
   `GCC_DIR` is detected from the compiler and can also be overridden.

5. Run the executable by its full path or a shortcut; it does not need to be in the workspace:

   ```bat
   harness.exe
   ```

   For the native Windows 9x GUI, run:
   ```bat
   harness_gui.exe
   ```

   If the executable is not on `PATH`, use its full path or a shortcut.

Both frontends look for `config.xml` and `agents.md` beside the executable by default. Configuration is XML only. The CLI can override the configuration location with `-c`, the system-prompt location with `-a`, and select the workspace with `-w`. File tools use the workspace selected by `<workspace>` or `-w`; if that is empty, they use the current working directory. The GUI provides a **Workspace** field and **Browse...** button for choosing it and uses the default config and system-prompt locations. The GUI uses the same configuration values and environment overrides as the CLI; an optional command-line prompt is sent after the window opens.

## Configuration

`config.xml` uses XML elements and attributes:

```xml
<?xml version="1.0" encoding="UTF-8"?>
<harness>
  <endpoint host="example.invalid" port="9931" path="/v1/chat/completions"
            model="your-model-name" api_key="your-api-key"/>
  <workspace value="C:\work\project"/>
  <limits max_tool_rounds="32" auto_compact_context_limit="0"/>
  <approval auto_mode="false"/>
  <tools>
    <tool id="gcc" kind="compiler" bin="C:\Dev-Cpp\bin"
          executable="gcc.exe" path_fallback="true"/>
    <tool id="g++" kind="compiler" bin="C:\Dev-Cpp\bin"
          executable="g++.exe" path_fallback="true"/>
  </tools>
</harness>
```

- `<endpoint>` supports `host`, `port`, `path`, `model`, and `api_key`. The host must be reachable from the Windows 9x machine. `example.invalid` is a non-resolving placeholder; `127.0.0.1` only works when the endpoint runs on that same machine.
- `<workspace value="...">` is the directory used by file tools. It may be absolute or relative to the current directory. If it is empty or omitted, the current working directory is used; the executable directory is not implicitly used as the workspace.
- `<limits>` supports `max_tool_rounds` (default `32`, range `1`-`1000`) and `auto_compact_context_limit` (default `0`, range `0`-`1048576` tokens).
- `<approval auto_mode="...">` controls confirmation prompts. The default is `false`: the CLI or GUI asks before edits/overwrites, moves, deletions, and `run_command`. Set it to `true` for automatic execution without those prompts. Read-only tools, non-destructive creates/copies/directories, and all dry runs remain automatic. No audit trail is written.
- `<tools>` contains repeated compiler entries. Each entry has a unique logical `id`, `kind="compiler"`, an `executable` file name, and optionally `bin`, `path_fallback`, and `enabled`. The `executable` may omit `.exe`. `bin` is its directory; an empty `bin` uses PATH when `path_fallback` is enabled. `path_fallback` defaults to `true`, and `enabled` defaults to `true`.
- If `<tools>` is omitted, the default registry contains `gcc` and `g++` in `C:\Dev-Cpp\bin` with PATH fallback. If `<tools>` is present, its entries replace that default registry; an empty `<tools/>` disables `run_command`.
- Relative compiler directories are resolved from the current directory. An explicitly configured directory is trusted configuration; compiler binaries found through PATH in the workspace or current directory are still rejected.

Configuration is XML only; legacy key=value configuration files are not supported. The XML reader supports standard XML entities but does not process DTDs or external entities.

Environment variables `OPENAI_MODEL` and `OPENAI_API_KEY` can override the file values. Command-line options override both:

```text
-h host       Endpoint host
-p port       Endpoint port
-r path       Endpoint path
-m model      Model name
-c config     Config file path (default: beside the executable)
-a agents     System-prompt file path (default: beside the executable)
-w workspace  Workspace directory for file tools
```

Relative paths supplied through `-c`, `-a`, or `workspace` are resolved from the current working directory; absolute paths are recommended when launching from a shortcut.

An optional command-line prompt is sent as the first message before entering interactive chat.

Precedence: command line > environment variables > configuration file > defaults.

## Autocompaction

Set `auto_compact_context_limit` to a positive token threshold to enable automatic compaction. Before requests, the harness uses Basalt's `/apply-template` and `/api/extra/tokencount` APIs to count the exact rendered prompt. When the count reaches the threshold, it asks the model to summarize older history in bounded chunks, retains recent user turns and their tool-call sequences, and continues. At most one compaction is attempted per chat turn; the threshold is a trigger rather than a hard context cap. Omitting the attribute or setting it to `0` disables compaction.

## File and command tools

File tools use paths relative to the selected workspace directory, not the executable directory. Absolute paths and parent-directory traversal are rejected. Local configuration files and `agents.md` are blocked to avoid exposing local configuration or credentials.

- `list_directory`: list a directory with `D` for directories and `F` for files. Results are sorted and limited to 200 entries.
- `search_files`: recursively find file names containing `query` (case-insensitive). Results are workspace-relative, limited to 100 matches, and skip local configuration files, `agents.md`, and `.git`.
- `search_content`: recursively search file contents for a literal ASCII case-insensitive `query`. `path` is optional and defaults to the workspace root; it may select a directory or one file. Returns up to 100 matching lines as `path:line: snippet`, with sorted results, 200-byte snippets, and a 64 KiB output cap. During recursive traversal, it skips binary, protected, unreadable, reparse-point, and oversized files. Initial limits are 1,000 visited entries, depth 32, and 4 MiB per file. It is read-only, requires no approval prompt, and writes no index or audit data.
- `file_info`: report the type and attributes, including read-only, hidden, and system flags; file size is reported for files when available.
- `read_file`: read a text file and return its contents.
- `edit_file`: replace exactly one occurrence of `old_string`. For an empty file, use an empty `old_string` and put the initial content in `new_string`.
- `create_file`: create a new text file with `content`. It fails if the file already exists.
- `move_file`: move or rename a file using `source_path` and `destination_path`. It fails if the source does not exist or the destination already exists.
- `copy_file`: copy a file using `source_path` and `destination_path` without overwriting an existing destination.
- `create_directory`: create a directory and any missing parent directories. It fails if the path already exists.
- `delete_file`: delete a file. Use carefully; deletion is permanent.
- `delete_directory`: delete an empty directory. It fails if the directory is not empty or is the workspace directory.
- `get_os_version`: report the Windows version and text-file line-ending guidance.
- `run_command`: run an allowlisted compiler directly, without a shell.

All mutating file tools and `run_command` accept `dry_run=true` to validate the operation without changing anything or requesting approval. Text writes normalize line breaks to CRLF and use a temporary file plus replacement to reduce the risk of corrupting the original. Text file tools currently accept files up to 4 MiB.

`run_command` accepts `tool` (a configured compiler ID), an optional `args` array of strings, an optional workspace-relative `cwd`, `timeout_ms` (default `60000`, maximum `300000`), and `dry_run`. When `auto_mode` is `false`, execution requires user approval; `true` suppresses that prompt. Only enabled `<tool kind="compiler">` entries are advertised to the model; linker entries are not supported. The legacy `executable` field is also accepted for the old `gcc`, `gcc.exe`, `g++`, and `g++.exe` aliases. The harness invokes the selected compiler directly without a shell; command arguments reject control characters and `|`, `>`, `<`, `&`, and `;`. Compiler binaries found through PATH in the workspace or current directory are rejected; an explicitly configured `bin` directory is trusted configuration. Output is capped at 64 KiB per stream, and nonzero exits and timeouts are returned to the model. Compiler commands can still modify files, so use dry runs and backups.

Keep backups or version control around important files, especially when using `edit_file`, `move_file`, `delete_file`, or `delete_directory`.

## Interactive commands

- `/help`: show commands and available file tools.
- `/clear`: clear the conversation history and screen, and reset current-session token usage.
- `/history`: show the conversation history.
- `/compact`: manually compact the current conversation history using the same model-based summarization as autocompaction.
- `/stats`: show the last chat response’s prompt, completion, and total tokens, current-session usage since the last `/clear`, and cumulative total usage.
- `/quit`: quit the harness.

Use the up and down arrow keys to recall submitted input. ESC also quits the CLI; the GUI supports the same commands through its input and buttons. The GUI workspace field can be changed between chat turns; the new directory is validated before the next request.

## Project files

- `main.cpp`: shared harness core and CLI frontend
- `harness_core.h`: shared core API used by both frontends
- `gui.cpp`: native Win32 GUI frontend
- `Makefile`: MinGW build rules for CLI, GUI, and the separate regression executable
- `tests/test_main.cpp`: reusable C++98 regression tests
- `tests/README.md`: regression-test build, run, and manual-testing notes
- `config.example.xml`: unfilled XML configuration template
- `agents.example.md`: empty system-prompt template
- `.gitignore`: ignores local configuration, build artifacts, and test fixtures

Local `config.xml` and `agents.md` files are intentionally ignored by Git so secrets and personal prompts are not committed accidentally.
