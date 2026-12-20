#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <winsock.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include "harness_core.h"

#define GUI_ID_HISTORY 1000
#define GUI_ID_INPUT 1001
#define GUI_ID_SEND 1002
#define GUI_ID_CLEAR 1003
#define GUI_ID_HISTORY_COMMAND 1004
#define GUI_ID_COMPACT 1005
#define GUI_ID_STATS 1006
#define GUI_ID_HELP 1007
#define GUI_ID_WORKSPACE 1008
#define GUI_ID_WORKSPACE_BROWSE 1009
#define GUI_WM_OUTPUT (WM_APP + 1)
#define GUI_WM_DONE (WM_APP + 2)

struct GuiState;

static void GuiSubmit(GuiState *state);
static void GuiRequestClose(GuiState *state);
static LRESULT CALLBACK GuiInputProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

struct GuiState
{
    HWND hwnd;
    HWND historyEdit;
    HWND inputEdit;
    HWND sendButton;
    HWND clearButton;
    HWND historyButton;
    HWND compactButton;
    HWND statsButton;
    HWND helpButton;
    HWND workspaceLabel;
    HWND workspaceEdit;
    HWND workspaceButton;
    HWND statusLabel;
    WNDPROC inputProc;
    std::string host;
    int port;
    std::string path;
    std::string model;
    std::string apiKey;
    std::string systemPrompt;
    std::string workspace;
    CompilerToolList compilerTools;
    bool autoMode;
    int maxToolRounds;
    int autoCompactContextLimit;
    std::vector<ChatMessage> history;
    TokenUsage lastUsage;
    TokenUsage sessionUsage;
    TokenUsage totalUsage;
    std::vector<std::string> inputHistory;
    size_t inputHistoryIndex;
    std::string savedInput;
    bool busy;
    bool closeAfterWork;

    GuiState() : hwnd(NULL), historyEdit(NULL), inputEdit(NULL), sendButton(NULL),
                 clearButton(NULL), historyButton(NULL), compactButton(NULL),
                 statsButton(NULL), helpButton(NULL), workspaceLabel(NULL),
                 workspaceEdit(NULL), workspaceButton(NULL), statusLabel(NULL), inputProc(NULL),
                 port(9931), autoMode(false), maxToolRounds(32), autoCompactContextLimit(0),
                 inputHistoryIndex(0), busy(false), closeAfterWork(false)
    {
    }
};

enum GuiWorkerKind
{
    GUI_WORKER_CHAT,
    GUI_WORKER_COMPACT
};

struct GuiWorkerRequest
{
    GuiState *state;
    GuiWorkerKind kind;
    std::string prompt;
};

struct GuiWorkerResult
{
    GuiWorkerKind kind;
    bool success;
    bool compacted;
    std::string error;
};

struct GuiOutputMessage
{
    std::string text;
    int kind;
};

static void GuiAppendUtf8(std::string &value, unsigned long codePoint)
{
    if (codePoint <= 0x7F) {
        value += (char)codePoint;
    } else if (codePoint <= 0x7FF) {
        value += (char)(0xC0 | (codePoint >> 6));
        value += (char)(0x80 | (codePoint & 0x3F));
    } else if (codePoint <= 0xFFFF) {
        value += (char)(0xE0 | (codePoint >> 12));
        value += (char)(0x80 | ((codePoint >> 6) & 0x3F));
        value += (char)(0x80 | (codePoint & 0x3F));
    } else {
        value += (char)(0xF0 | (codePoint >> 18));
        value += (char)(0x80 | ((codePoint >> 12) & 0x3F));
        value += (char)(0x80 | ((codePoint >> 6) & 0x3F));
        value += (char)(0x80 | (codePoint & 0x3F));
    }
}

static std::string GuiAnsiToUtf8(const std::string &text)
{
    if (text.empty()) {
        return std::string();
    }
    if (text.size() > 0x7FFFFFFF) {
        return text;
    }
    int wideLength = MultiByteToWideChar(CP_ACP, 0, text.data(), (int)text.size(), NULL, 0);
    if (wideLength <= 0) {
        return text;
    }
    std::vector<WCHAR> wide((size_t)wideLength);
    if (MultiByteToWideChar(CP_ACP, 0, text.data(), (int)text.size(), &wide[0], wideLength) <= 0) {
        return text;
    }
    std::string result;
    for (int i = 0; i < wideLength; ++i) {
        unsigned long codePoint = (unsigned long)wide[i];
        if (codePoint >= 0xD800 && codePoint <= 0xDBFF && i + 1 < wideLength) {
            unsigned long low = (unsigned long)wide[i + 1];
            if (low >= 0xDC00 && low <= 0xDFFF) {
                codePoint = 0x10000 + ((codePoint - 0xD800) << 10) + (low - 0xDC00);
                ++i;
            }
        }
        GuiAppendUtf8(result, codePoint);
    }
    return result;
}

static std::string GuiAsciiFallback(const std::string &text)
{
    std::string result;
    for (size_t i = 0; i < text.size(); ++i) {
        unsigned char c = (unsigned char)text[i];
        if (c == '\r' || c == '\n' || c == '\t') {
            result += (char)c;
        } else if (c >= 32 && c <= 126) {
            result += (char)c;
        } else {
            result += '?';
        }
    }
    return result;
}

static std::string GuiWideAsciiFallback(const std::vector<WCHAR> &wide)
{
    std::string result;
    for (size_t i = 0; i < wide.size(); ++i) {
        WCHAR c = wide[i];
        if (c == '\r' || c == '\n' || c == '\t') {
            result += (char)c;
        } else if (c >= 32 && c <= 126) {
            result += (char)c;
        } else {
            result += '?';
        }
    }
    return result;
}

static void GuiReplacePunctuation(std::vector<WCHAR> &wide)
{
    std::vector<WCHAR> result;
    for (size_t i = 0; i < wide.size(); ++i) {
        WCHAR c = wide[i];
        if (c == 0x2018 || c == 0x2019 || c == 0x201A || c == 0x201B) {
            result.push_back('\'');
        } else if (c == 0x201C || c == 0x201D || c == 0x201E || c == 0x201F) {
            result.push_back('"');
        } else if (c == 0x2010 || c == 0x2011 || c == 0x2012 || c == 0x2013 ||
                   c == 0x2014 || c == 0x2015 || c == 0x2212) {
            result.push_back('-');
        } else if (c == 0x2026) {
            result.push_back('.');
            result.push_back('.');
            result.push_back('.');
        } else if (c == 0x00A0 || c == 0x2007 || c == 0x202F || c == 0x200B) {
            result.push_back(' ');
        } else if (c == 0x2022) {
            result.push_back('*');
        } else {
            result.push_back(c);
        }
    }
    wide = result;
}

static std::string GuiUtf8ToAnsi(const std::string &text)
{
    if (text.empty()) {
        return std::string();
    }
    std::vector<WCHAR> wide;
    if (!harnessUtf8ToWide(text, wide) || wide.empty() || wide.size() > 0x7FFFFFFF) {
        return GuiAsciiFallback(text);
    }
    GuiReplacePunctuation(wide);
    CHAR defaultChar = '?';
    BOOL usedDefaultChar = FALSE;
    int convertedLength = WideCharToMultiByte(CP_ACP, 0, &wide[0], (int)wide.size(),
                                               NULL, 0, &defaultChar, &usedDefaultChar);
    if (convertedLength <= 0) {
        return GuiWideAsciiFallback(wide);
    }
    std::vector<char> converted((size_t)convertedLength);
    usedDefaultChar = FALSE;
    if (WideCharToMultiByte(CP_ACP, 0, &wide[0], (int)wide.size(), &converted[0], convertedLength,
                            &defaultChar, &usedDefaultChar) <= 0) {
        return GuiWideAsciiFallback(wide);
    }
    return std::string(&converted[0], (size_t)convertedLength);
}

static std::string GuiGetInput(GuiState *state)
{
    int length = GetWindowTextLengthA(state->inputEdit);
    if (length <= 0) {
        return std::string();
    }
    std::vector<char> buffer((size_t)length + 1);
    int copied = GetWindowTextA(state->inputEdit, &buffer[0], length + 1);
    return std::string(&buffer[0], (size_t)copied);
}

static std::string GuiNormalizeLineBreaks(const std::string &input)
{
    std::string result;
    for (size_t i = 0; i < input.size(); ++i) {
        char c = input[i];
        if (c == '\r') {
            if (i + 1 < input.size() && input[i + 1] == '\n') {
                ++i;
            }
            result += "\r\n";
        } else if (c == '\n') {
            result += "\r\n";
        } else {
            result += c;
        }
    }
    return result;
}

static void GuiSetInput(GuiState *state, const std::string &text)
{
    std::string normalized = GuiNormalizeLineBreaks(text);
    SetWindowTextA(state->inputEdit, normalized.c_str());
    int length = GetWindowTextLengthA(state->inputEdit);
    SendMessageA(state->inputEdit, EM_SETSEL, (WPARAM)length, (LPARAM)length);
}

static void GuiSetText(HWND control, const std::string &text)
{
    std::string ansi = GuiUtf8ToAnsi(GuiNormalizeLineBreaks(text));
    SetWindowTextA(control, ansi.c_str());
}

static void GuiAppendText(GuiState *state, const std::string &text)
{
    if (text.empty()) {
        return;
    }
    std::string ansi = GuiUtf8ToAnsi(GuiNormalizeLineBreaks(text));
    LONG style = GetWindowLong(state->historyEdit, GWL_STYLE);
    SetWindowLong(state->historyEdit, GWL_STYLE, style & ~ES_READONLY);
    int length = GetWindowTextLengthA(state->historyEdit);
    SendMessageA(state->historyEdit, EM_SETSEL, (WPARAM)length, (LPARAM)length);
    SendMessageA(state->historyEdit, EM_REPLACESEL, FALSE, (LPARAM)ansi.c_str());
    SetWindowLong(state->historyEdit, GWL_STYLE, style);
    int end = GetWindowTextLengthA(state->historyEdit);
    SendMessageA(state->historyEdit, EM_SETSEL, (WPARAM)end, (LPARAM)end);
}

static void GuiSetStatus(GuiState *state, const std::string &text)
{
    GuiSetText(state->statusLabel, text);
}

static void GuiShowError(HWND hwnd, const std::string &text)
{
    std::string ansi = GuiUtf8ToAnsi(GuiNormalizeLineBreaks(text));
    MessageBoxA(hwnd, ansi.c_str(), "Don't Make Mistakes", MB_OK | MB_ICONERROR);
}

static bool GuiApprovalCallback(const std::string &description, void *context)
{
    GuiState *state = (GuiState *)context;
    if (state == NULL || state->hwnd == NULL) {
        return false;
    }
    std::string ansi = GuiUtf8ToAnsi(GuiNormalizeLineBreaks(description));
    int response = MessageBoxA(state->hwnd, ansi.c_str(), "Approval required",
                               MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2 | MB_SETFOREGROUND);
    return response == IDYES;
}

static std::string GuiGetWorkspace(GuiState *state)
{
    int length = GetWindowTextLengthA(state->workspaceEdit);
    if (length <= 0) {
        return std::string();
    }
    std::vector<char> buffer((size_t)length + 1);
    int copied = GetWindowTextA(state->workspaceEdit, &buffer[0], length + 1);
    return std::string(&buffer[0], (size_t)copied);
}

static void GuiSetWorkspace(GuiState *state, const std::string &path)
{
    SetWindowTextA(state->workspaceEdit, path.c_str());
}

static bool GuiUpdateWorkspace(GuiState *state, std::string &error)
{
    std::string root;
    if (!resolveWorkspaceDirectory(GuiGetWorkspace(state), root, error)) {
        return false;
    }
    state->workspace = root;
    GuiSetWorkspace(state, root);
    return true;
}

static void GuiBrowseWorkspace(GuiState *state)
{
    char displayPath[MAX_PATH];
    memset(displayPath, 0, sizeof(displayPath));
    BROWSEINFOA browse;
    memset(&browse, 0, sizeof(browse));
    browse.hwndOwner = state->hwnd;
    browse.pszDisplayName = displayPath;
    browse.lpszTitle = "Select workspace directory";
    browse.ulFlags = BIF_RETURNONLYFSDIRS | BIF_STATUSTEXT;
    LPITEMIDLIST item = SHBrowseForFolderA(&browse);
    if (item == NULL) {
        return;
    }
    char selectedPath[MAX_PATH];
    if (SHGetPathFromIDListA(item, selectedPath)) {
        std::string error;
        std::string root;
        if (resolveWorkspaceDirectory(selectedPath, root, error)) {
            state->workspace = root;
            GuiSetWorkspace(state, root);
        } else {
            GuiShowError(state->hwnd, error);
        }
    }
    IMalloc *shellMalloc = NULL;
    if (SUCCEEDED(SHGetMalloc(&shellMalloc))) {
        shellMalloc->Free(item);
        shellMalloc->Release();
    }
}

static void GuiSetBusy(GuiState *state, bool busy)
{
    EnableWindow(state->inputEdit, !busy);
    EnableWindow(state->sendButton, !busy);
    EnableWindow(state->clearButton, !busy);
    EnableWindow(state->historyButton, !busy);
    EnableWindow(state->compactButton, !busy);
    EnableWindow(state->statsButton, !busy);
    EnableWindow(state->helpButton, !busy);
    EnableWindow(state->workspaceEdit, !busy);
    EnableWindow(state->workspaceButton, !busy);
}

static void GuiLayout(GuiState *state)
{
    RECT client;
    GetClientRect(state->hwnd, &client);
    int width = client.right - client.left;
    int height = client.bottom - client.top;
    if (width < 320) {
        width = 320;
    }
    if (height < 320) {
        height = 320;
    }
    const int inputHeight = 80;
    int inputY = height - 190;
    if (inputY < 90) {
        inputY = 90;
    }
    int historyHeight = inputY - 50;
    if (historyHeight < 50) {
        historyHeight = 50;
    }
    MoveWindow(state->workspaceLabel, 10, 10, 85, 20, TRUE);
    MoveWindow(state->workspaceEdit, 100, 10, width - 190, 25, TRUE);
    MoveWindow(state->workspaceButton, width - 85, 10, 75, 25, TRUE);
    MoveWindow(state->historyEdit, 10, 40, width - 20, historyHeight, TRUE);
    MoveWindow(state->inputEdit, 10, inputY, width - 190, inputHeight, TRUE);
    MoveWindow(state->sendButton, width - 170, inputY, 160, 25, TRUE);
    MoveWindow(state->clearButton, width - 170, inputY + 35, 160, 25, TRUE);
    BringWindowToTop(state->inputEdit);
    BringWindowToTop(state->sendButton);
    BringWindowToTop(state->clearButton);
    int commandY = height - 80;
    int commandWidth = (width - 35) / 4;
    if (commandWidth < 60) {
        commandWidth = 60;
    }
    MoveWindow(state->historyButton, 10, commandY, commandWidth, 25, TRUE);
    MoveWindow(state->compactButton, 15 + commandWidth, commandY, commandWidth, 25, TRUE);
    MoveWindow(state->statsButton, 20 + commandWidth * 2, commandY, commandWidth, 25, TRUE);
    MoveWindow(state->helpButton, 25 + commandWidth * 3, commandY, commandWidth, 25, TRUE);
    MoveWindow(state->statusLabel, 10, height - 40, width - 20, 20, TRUE);
}

static void GuiOutputCallback(const std::string &text, int kind, void *context)
{
    GuiState *state = (GuiState *)context;
    if (state == NULL) {
        return;
    }
    GuiOutputMessage *message = new GuiOutputMessage;
    message->text = text;
    message->kind = kind;
    if (!PostMessage(state->hwnd, GUI_WM_OUTPUT, (WPARAM)message, 0)) {
        delete message;
    }
}

static DWORD WINAPI GuiWorker(LPVOID parameter)
{
    GuiWorkerRequest *request = (GuiWorkerRequest *)parameter;
    GuiState *state = request->state;
    GuiWorkerResult *result = new GuiWorkerResult;
    result->kind = request->kind;
    result->success = false;
    result->compacted = false;
    std::string error;
    if (request->kind == GUI_WORKER_CHAT) {
        result->success = chatTurn(state->host, state->port, state->path, state->apiKey,
                                   state->model, state->systemPrompt, state->workspace,
                                   state->compilerTools, state->autoMode, state->history,
                                   request->prompt, state->maxToolRounds,
                                   state->autoCompactContextLimit, state->lastUsage,
                                   state->sessionUsage, state->totalUsage, error);
    } else {
        result->success = compactMessages(state->host, state->port, state->path, state->apiKey,
                                          state->model, state->history, result->compacted,
                                          state->lastUsage, state->sessionUsage,
                                          state->totalUsage, error);
    }
    result->error = error;
    delete request;
    if (!PostMessage(state->hwnd, GUI_WM_DONE, (WPARAM)result, 0)) {
        delete result;
    }
    return 0;
}

static void GuiStartWorker(GuiState *state, GuiWorkerKind kind, const std::string &prompt)
{
    if (state->busy) {
        return;
    }
    GuiWorkerRequest *request = new GuiWorkerRequest;
    request->state = state;
    request->kind = kind;
    request->prompt = prompt;
    state->busy = true;
    GuiSetBusy(state, true);
    GuiSetStatus(state, kind == GUI_WORKER_COMPACT ? "Compacting..." : "Working...");
    DWORD threadId = 0;
    HANDLE thread = CreateThread(NULL, 0, GuiWorker, request, 0, &threadId);
    if (thread == NULL) {
        DWORD threadError = GetLastError();
        state->busy = false;
        GuiSetBusy(state, false);
        delete request;
        char errorBuffer[160];
        sprintf(errorBuffer, "Could not start the background task (Win32 error %lu).\n",
                (unsigned long)threadError);
        GuiAppendText(state, errorBuffer);
        GuiSetStatus(state, "Error");
        return;
    }
    CloseHandle(thread);
}

static std::string GuiHistoryText(const GuiState *state)
{
    if (state->history.empty()) {
        return "(no conversation history)\n";
    }
    std::string result;
    for (size_t i = 0; i < state->history.size(); ++i) {
        char number[32];
        sprintf(number, "%lu", (unsigned long)(i + 1));
        result += "[";
        result += number;
        result += "] ";
        result += state->history[i].role;
        result += ": ";
        result += state->history[i].rawJson.empty() ? state->history[i].content : state->history[i].rawJson;
        result += "\n";
    }
    return result;
}

static std::string GuiStatsText(const GuiState *state)
{
    std::string result;
    char line[256];
    if (state->lastUsage.present) {
        sprintf(line, "Last response: prompt=%lu completion=%lu total=%lu tokens\n",
                (unsigned long)state->lastUsage.promptTokens,
                (unsigned long)state->lastUsage.completionTokens,
                (unsigned long)state->lastUsage.totalTokens);
    } else {
        sprintf(line, "Last response: token usage unavailable.\n");
    }
    result += line;
    if (state->sessionUsage.present) {
        sprintf(line, "Current session: prompt=%lu completion=%lu total=%lu tokens\n",
                (unsigned long)state->sessionUsage.promptTokens,
                (unsigned long)state->sessionUsage.completionTokens,
                (unsigned long)state->sessionUsage.totalTokens);
    } else {
        sprintf(line, "Current session: no token usage recorded.\n");
    }
    result += line;
    if (state->totalUsage.present) {
        sprintf(line, "Total: prompt=%lu completion=%lu total=%lu tokens\n",
                (unsigned long)state->totalUsage.promptTokens,
                (unsigned long)state->totalUsage.completionTokens,
                (unsigned long)state->totalUsage.totalTokens);
    } else {
        sprintf(line, "Total: no token usage recorded.\n");
    }
    result += line;
    return result;
}

static std::string GuiHelpText()
{
    return "Workspace: edit the field above or use Browse... before sending.\n"
           "Commands:\n"
           "  /help     Show this help.\n"
           "  /clear    Clear conversation and current-session usage.\n"
           "  /history  Show the conversation history.\n"
           "  /compact  Compact the conversation history.\n"
           "  /stats    Show response, session, and total usage.\n"
           "  /quit     Quit the harness.\n"
           "Use the up and down arrow keys to recall input.\n"
           "Approval: auto_mode=false by default; destructive actions ask for confirmation.\n"
           "File tools: list_directory, search_files, search_content, file_info, read_file, edit_file,\n"
           "create_file, move_file, copy_file, create_directory, delete_file, delete_directory,\n"
           "get_os_version, run_command (allowlisted compilers from the configuration; no shell).\n"
           "File tools and run_command accept dry_run=true.\n";
}

static void GuiRequestClose(GuiState *state)
{
    if (state->busy) {
        state->closeAfterWork = true;
        EnableWindow(state->hwnd, FALSE);
        return;
    }
    DestroyWindow(state->hwnd);
}

static void GuiSubmit(GuiState *state)
{
    if (state->busy) {
        return;
    }
    std::string input = GuiGetInput(state);
    if (input.empty()) {
        return;
    }
    if (input[0] != '/') {
        std::string workspaceError;
        if (!GuiUpdateWorkspace(state, workspaceError)) {
            GuiAppendText(state, workspaceError + "\n");
            GuiSetStatus(state, "Error");
            return;
        }
    }
    if (state->inputHistory.empty() || state->inputHistory.back() != input) {
        state->inputHistory.push_back(input);
    }
    state->inputHistoryIndex = state->inputHistory.size();
    state->savedInput.clear();
    GuiSetInput(state, "");
    std::string prompt = GuiAnsiToUtf8(input);
    GuiAppendText(state, "> " + prompt + "\n");
    if (input[0] == '/') {
        if (input == "/help") {
            GuiAppendText(state, GuiHelpText());
        } else if (input == "/clear") {
            state->history.clear();
            state->lastUsage = TokenUsage();
            state->sessionUsage = TokenUsage();
            state->sessionUsage.present = true;
            SetWindowTextA(state->historyEdit, "");
            GuiSetStatus(state, "Conversation cleared.");
        } else if (input == "/history") {
            GuiAppendText(state, GuiHistoryText(state));
        } else if (input == "/compact") {
            GuiStartWorker(state, GUI_WORKER_COMPACT, "");
        } else if (input == "/stats") {
            GuiAppendText(state, GuiStatsText(state));
        } else if (input == "/quit") {
            GuiRequestClose(state);
        } else {
            GuiAppendText(state, "Unknown command. Type /help for available commands.\n");
        }
        return;
    }
    GuiStartWorker(state, GUI_WORKER_CHAT, prompt);
}

static LRESULT CALLBACK GuiInputProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    GuiState *state = (GuiState *)GetWindowLong(hwnd, GWL_USERDATA);
    if (state != NULL && message == WM_KEYDOWN) {
        if (wParam == VK_RETURN) {
            GuiSubmit(state);
            return 0;
        }
        if (wParam == VK_UP && state->inputHistoryIndex > 0) {
            if (state->inputHistoryIndex == state->inputHistory.size()) {
                state->savedInput = GuiGetInput(state);
            }
            --state->inputHistoryIndex;
            GuiSetInput(state, state->inputHistory[state->inputHistoryIndex]);
            return 0;
        }
        if (wParam == VK_DOWN && state->inputHistoryIndex < state->inputHistory.size()) {
            ++state->inputHistoryIndex;
            GuiSetInput(state, state->inputHistoryIndex == state->inputHistory.size() ?
                        state->savedInput : state->inputHistory[state->inputHistoryIndex]);
            return 0;
        }
    }
    if (state != NULL && message == WM_CHAR && (wParam == VK_RETURN || wParam == '\n')) {
        return 0;
    }
    if (state != NULL && state->inputProc != NULL) {
        return CallWindowProc(state->inputProc, hwnd, message, wParam, lParam);
    }
    return DefWindowProc(hwnd, message, wParam, lParam);
}

static void GuiCreateControls(GuiState *state)
{
    HINSTANCE instance = GetModuleHandle(NULL);
    state->workspaceLabel = CreateWindowExA(0, "STATIC", "Workspace:",
        WS_CHILD | WS_VISIBLE | SS_LEFT, 10, 10, 85, 20,
        state->hwnd, NULL, instance, NULL);
    state->workspaceEdit = CreateWindowExA(0, "EDIT", "",
        WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
        100, 10, 100, 25, state->hwnd, (HMENU)GUI_ID_WORKSPACE, instance, NULL);
    SetWindowTextA(state->workspaceEdit, state->workspace.c_str());
    state->workspaceButton = CreateWindowExA(0, "BUTTON", "Browse...",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 190, 10, 75, 25,
        state->hwnd, (HMENU)GUI_ID_WORKSPACE_BROWSE, instance, NULL);
    state->historyEdit = CreateWindowExA(0, "EDIT", "",
        WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
        10, 10, 100, 100, state->hwnd, (HMENU)GUI_ID_HISTORY, instance, NULL);
    state->inputEdit = CreateWindowExA(0, "EDIT", "",
        WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL,
        10, 100, 100, 80, state->hwnd, (HMENU)GUI_ID_INPUT, instance, NULL);
    state->sendButton = CreateWindowExA(0, "BUTTON", "Send",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 110, 100, 75, 25,
        state->hwnd, (HMENU)GUI_ID_SEND, instance, NULL);
    state->clearButton = CreateWindowExA(0, "BUTTON", "Clear",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 190, 100, 80, 25,
        state->hwnd, (HMENU)GUI_ID_CLEAR, instance, NULL);
    state->historyButton = CreateWindowExA(0, "BUTTON", "History",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 10, 130, 80, 25,
        state->hwnd, (HMENU)GUI_ID_HISTORY_COMMAND, instance, NULL);
    state->compactButton = CreateWindowExA(0, "BUTTON", "Compact",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 95, 130, 80, 25,
        state->hwnd, (HMENU)GUI_ID_COMPACT, instance, NULL);
    state->statsButton = CreateWindowExA(0, "BUTTON", "Stats",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 180, 130, 80, 25,
        state->hwnd, (HMENU)GUI_ID_STATS, instance, NULL);
    state->helpButton = CreateWindowExA(0, "BUTTON", "Help",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 265, 130, 80, 25,
        state->hwnd, (HMENU)GUI_ID_HELP, instance, NULL);
    state->statusLabel = CreateWindowExA(0, "STATIC", "Ready",
        WS_CHILD | WS_VISIBLE | SS_LEFT, 10, 160, 100, 20,
        state->hwnd, NULL, instance, NULL);
    HFONT font = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);
    SendMessageA(state->historyEdit, WM_SETFONT, (WPARAM)font, TRUE);
    font = (HFONT)GetStockObject(SYSTEM_FONT);
    SendMessageA(state->workspaceLabel, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageA(state->workspaceEdit, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageA(state->workspaceButton, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageA(state->inputEdit, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageA(state->sendButton, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageA(state->clearButton, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageA(state->historyButton, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageA(state->compactButton, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageA(state->statsButton, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageA(state->helpButton, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageA(state->statusLabel, WM_SETFONT, (WPARAM)font, TRUE);
    state->inputProc = (WNDPROC)GetWindowLong(state->inputEdit, GWL_WNDPROC);
    SetWindowLong(state->inputEdit, GWL_USERDATA, (LONG)state);
    SetWindowLong(state->inputEdit, GWL_WNDPROC, (LONG)GuiInputProc);
    GuiLayout(state);
}

static LRESULT CALLBACK GuiWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_CREATE) {
        CREATESTRUCTA *create = (CREATESTRUCTA *)lParam;
        GuiState *state = (GuiState *)create->lpCreateParams;
        if (state == NULL) {
            return -1;
        }
        state->hwnd = hwnd;
        SetWindowLong(hwnd, GWL_USERDATA, (LONG)state);
        GuiCreateControls(state);
        return 0;
    }
    GuiState *state = (GuiState *)GetWindowLong(hwnd, GWL_USERDATA);
    if (state == NULL) {
        return DefWindowProc(hwnd, message, wParam, lParam);
    }
    switch (message) {
    case WM_COMMAND:
        if (state->busy) {
            return 0;
        }
        if (HIWORD(wParam) == BN_CLICKED) {
            int id = LOWORD(wParam);
            if (id == GUI_ID_WORKSPACE_BROWSE) {
                GuiBrowseWorkspace(state);
                return 0;
            }
            if (id == GUI_ID_SEND) {
                GuiSubmit(state);
                return 0;
            }
            if (id == GUI_ID_CLEAR) {
                state->history.clear();
                state->lastUsage = TokenUsage();
                state->sessionUsage = TokenUsage();
                state->sessionUsage.present = true;
                SetWindowTextA(state->historyEdit, "");
                GuiSetStatus(state, "Conversation cleared.");
                return 0;
            }
            if (id == GUI_ID_HISTORY_COMMAND) {
                GuiAppendText(state, GuiHistoryText(state));
                return 0;
            }
            if (id == GUI_ID_COMPACT) {
                GuiStartWorker(state, GUI_WORKER_COMPACT, "");
                return 0;
            }
            if (id == GUI_ID_STATS) {
                GuiAppendText(state, GuiStatsText(state));
                return 0;
            }
            if (id == GUI_ID_HELP) {
                GuiAppendText(state, GuiHelpText());
                return 0;
            }
        }
        break;
    case WM_SIZE:
        GuiLayout(state);
        return 0;
    case GUI_WM_OUTPUT: {
        GuiOutputMessage *output = (GuiOutputMessage *)wParam;
        if (output != NULL) {
            GuiAppendText(state, output->text);
            delete output;
        }
        return 0;
    }
    case GUI_WM_DONE: {
        GuiWorkerResult *result = (GuiWorkerResult *)wParam;
        if (result == NULL) {
            return 0;
        }
        state->busy = false;
        if (!state->closeAfterWork) {
            GuiSetBusy(state, false);
        }
        if (result->kind == GUI_WORKER_COMPACT && result->success) {
            GuiAppendText(state, result->compacted ? "[compact]\n" : "Nothing to compact.\n");
        }
        if (!result->success && !result->error.empty()) {
            std::string error = result->error;
            if (error[error.size() - 1] != '\n') {
                error += "\n";
            }
            GuiAppendText(state, error);
        }
        GuiSetStatus(state, result->success ? "Ready" : "Error");
        bool closeAfterWork = state->closeAfterWork;
        delete result;
        if (closeAfterWork) {
            DestroyWindow(state->hwnd);
        }
        return 0;
    }
    case WM_CLOSE:
        GuiRequestClose(state);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    case WM_NCDESTROY:
        SetWindowLong(hwnd, GWL_USERDATA, 0);
        break;
    }
    return DefWindowProc(hwnd, message, wParam, lParam);
}

static bool GuiContainsLineBreak(const std::string &value)
{
    return value.find('\r') != std::string::npos || value.find('\n') != std::string::npos;
}

static bool GuiLoadConfiguration(GuiState *state, std::string &error)
{
    std::string configPath;
    if (!getHarnessFilePath(std::string(), "config.xml", configPath, error)) {
        return false;
    }
    if (!loadConfig(configPath.c_str(), state->host, state->port, state->path, state->model,
                    state->apiKey, state->maxToolRounds, state->autoCompactContextLimit,
                    state->workspace, state->compilerTools, state->autoMode, error)) {
        return false;
    }
    const char *environmentModel = getenv("OPENAI_MODEL");
    const char *environmentKey = getenv("OPENAI_API_KEY");
    if (environmentModel != NULL) {
        state->model = environmentModel;
    }
    if (environmentKey != NULL) {
        state->apiKey = environmentKey;
    }
    if (state->apiKey.empty()) {
        error = "Set api_key in config.xml or OPENAI_API_KEY before running the harness.";
        return false;
    }
    if (state->model.empty()) {
        error = "Set model in config.xml or OPENAI_MODEL before running the harness.";
        return false;
    }
    if (GuiContainsLineBreak(state->host) || state->host.find(' ') != std::string::npos) {
        error = "Invalid host.";
        return false;
    }
    if (GuiContainsLineBreak(state->path) || state->path.find(' ') != std::string::npos) {
        error = "Invalid path.";
        return false;
    }
    if (GuiContainsLineBreak(state->apiKey)) {
        error = "Invalid API key.";
        return false;
    }
    if (state->path.empty() || state->path[0] != '/') {
        state->path = std::string("/") + state->path;
    }
    std::string agentsPath;
    if (!getHarnessFilePath(std::string(), "agents.md", agentsPath, error)) {
        return false;
    }
    if (!loadSystemPrompt(agentsPath.c_str(), state->systemPrompt, error)) {
        return false;
    }
    std::string workspaceRoot;
    if (!resolveWorkspaceDirectory(state->workspace, workspaceRoot, error)) {
        return false;
    }
    state->workspace = workspaceRoot;
    return true;
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previousInstance, LPSTR commandLine, int showCommand)
{
    (void)previousInstance;
    GuiState *state = new GuiState;
    std::string error;
    if (!GuiLoadConfiguration(state, error)) {
        GuiShowError(NULL, error);
        delete state;
        return 2;
    }
    WSADATA wsaData;
    int wsaResult = WSAStartup(MAKEWORD(1, 1), &wsaData);
    if (wsaResult != 0) {
        char message[128];
        sprintf(message, "WSAStartup failed with error %d.", wsaResult);
        GuiShowError(NULL, message);
        delete state;
        return 1;
    }
    setHarnessOutputCallback(GuiOutputCallback, state);
    WNDCLASSEXA windowClass;
    memset(&windowClass, 0, sizeof(windowClass));
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = GuiWindowProc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursor(NULL, IDC_ARROW);
    windowClass.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    windowClass.lpszClassName = "DontMakeMistakesGUI";
    if (!RegisterClassExA(&windowClass)) {
        setHarnessOutputCallback(NULL, NULL);
        WSACleanup();
        delete state;
        GuiShowError(NULL, "Could not register the window class.");
        return 1;
    }
    HWND hwnd = CreateWindowExA(0, windowClass.lpszClassName, "Don't Make Mistakes",
                                WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                900, 600, NULL, NULL, instance, state);
    if (hwnd == NULL) {
        setHarnessOutputCallback(NULL, NULL);
        WSACleanup();
        delete state;
        GuiShowError(NULL, "Could not create the window.");
        return 1;
    }
    ShowWindow(hwnd, showCommand);
    UpdateWindow(hwnd);
    SetFocus(state->inputEdit);
    GuiAppendText(state, "Chat with " + state->model + ". Press Enter to send. Type /help for commands.\n");
    GuiSetStatus(state, "Ready");
    setHarnessApprovalCallback(GuiApprovalCallback, state);
    if (commandLine != NULL && commandLine[0] != '\0') {
        GuiSetInput(state, commandLine);
        GuiSubmit(state);
    }
    MSG message;
    int messageResult = 0;
    while ((messageResult = GetMessage(&message, NULL, 0, 0)) > 0) {
        TranslateMessage(&message);
        DispatchMessage(&message);
    }
    setHarnessOutputCallback(NULL, NULL);
    setHarnessApprovalCallback(NULL, NULL);
    WSACleanup();
    delete state;
    return messageResult < 0 ? 1 : (int)message.wParam;
}
