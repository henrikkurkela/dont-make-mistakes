# Don't Make Mistakes

A small local-model chat harness for Windows 98 and other Windows 9x systems.

The name is a joke on prompt engineering: instead of asking a model to "don't make mistakes", this project gives it a small, careful set of tools and lets it get on with the job.

## Idea

Don't Make Mistakes is a C++ command-line harness for an OpenAI-compatible local model endpoint. It provides interactive chat, conversation history, an optional system prompt, and native file tools so the model can inspect and modify files on the Windows 98 machine itself.

The harness is written in C++98 and uses Winsock 1.1, avoiding modern Windows APIs and runtime dependencies where possible. It has been tested on Windows 98 Second Edition.

## Features

- Interactive chat with Enter to send and ESC to quit
- Optional first message from the command line
- Conversation history across turns
- Optional system prompt from `agents.md`
- Native model tool calling:
  - `read_file`
  - `edit_file`
  - `create_file`
  - `move_file`
  - `delete_file`
  - `get_os_version`
- Automatic tool-call loop: the model can read a file, receive its contents, edit it, and continue until it gives a final answer
- CRLF line-ending normalization for text file writes
- Workspace-confined file paths and protection for local config files

Automatic file tools require an endpoint that supports OpenAI-compatible function calling.

## Requirements

- Windows 9x, including Windows 98 Second Edition
- An OpenAI-compatible HTTP endpoint
- Dev-C++/MinGW at `C:\Dev-cpp` for building
- A model name and API key for the endpoint

## Setup

1. Copy `config.example.txt` to `config.txt`.
2. Fill in `model` and `api_key`, and adjust `host`, `port`, and `path` if needed.
3. Optionally copy `agents.example.md` to `agents.md` and add a system prompt.
4. Build from this directory:

   ```bat
   C:\Dev-cpp\bin\mingw32-make.exe
   ```

5. Run the harness from this directory:

   ```bat
   harness.exe
   ```

Running from the project directory lets the harness find `config.txt` and `agents.md`, and keeps file tools confined to that workspace.

## Configuration

`config.txt` uses `key=value` lines:

```text
host=192.168.1.106
port=9931
path=/v1/chat/completions
model=your-model-name
api_key=your-api-key
```

Supported keys are `host`, `port`, `path`, `model`, and `api_key`.

Environment variables `OPENAI_MODEL` and `OPENAI_API_KEY` can override the file values. Command-line options override both:

```text
-h host       Endpoint host
-p port       Endpoint port
-r path       Endpoint path
-m model      Model name
```

An optional command-line prompt is sent as the first message before entering interactive chat.

Precedence: command line > environment variables > `config.txt` > defaults.

## File tools

File tools use paths relative to the harness working directory. Absolute paths and parent-directory traversal are rejected. `config.txt` and `agents.md` are blocked to avoid exposing local configuration.

- `read_file`: read a text file and return its contents.
- `edit_file`: replace exactly one occurrence of `old_string`. For an empty file, use an empty `old_string` and put the initial content in `new_string`.
- `create_file`: create a new text file with `content`. It fails if the file already exists.
- `move_file`: move or rename a file using `source_path` and `destination_path`. It fails if the source does not exist or the destination already exists.
- `delete_file`: delete a file. Use carefully; deletion is permanent.
- `get_os_version`: report the Windows version and text-file line-ending guidance.

Text writes normalize line breaks to CRLF. File tools currently accept files up to 4 MiB.

Keep backups or version control around important files, especially when using `edit_file` and `delete_file`.

## Project files

- `main.cpp`: harness source
- `Makefile`: MinGW build rules
- `config.example.txt`: unfilled configuration template
- `agents.example.md`: empty system-prompt template
- `.gitignore`: ignores local configs and build artifacts

Local `config.txt` and `agents.md` files are intentionally ignored by Git so secrets and personal prompts are not committed accidentally.
