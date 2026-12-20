#ifndef HARNESS_CORE_H
#define HARNESS_CORE_H

#include <windows.h>
#include <string>
#include <vector>

struct ChatMessage
{
    std::string role;
    std::string content;
    std::string rawJson;
    std::string toolCallId;
};

struct TokenUsage
{
    size_t promptTokens;
    size_t completionTokens;
    size_t totalTokens;
    bool present;

    TokenUsage() : promptTokens(0), completionTokens(0), totalTokens(0), present(false)
    {
    }
};

struct CompilerToolConfig
{
    std::string id;
    std::string binDirectory;
    std::string executable;
    bool pathFallback;
    bool enabled;

    CompilerToolConfig() : pathFallback(true), enabled(true)
    {
    }
};

typedef std::vector<CompilerToolConfig> CompilerToolList;

enum HarnessOutputKind
{
    HARNESS_OUTPUT_NORMAL,
    HARNESS_OUTPUT_PROMPT,
    HARNESS_OUTPUT_TOOL,
    HARNESS_OUTPUT_STDERR,
    HARNESS_OUTPUT_ERROR
};

typedef void (*HarnessOutputCallback)(const std::string &text, int kind, void *context);
typedef bool (*HarnessApprovalCallback)(const std::string &description, void *context);

void setHarnessOutputCallback(HarnessOutputCallback callback, void *context);
void setHarnessApprovalCallback(HarnessApprovalCallback callback, void *context);
bool harnessUtf8ToWide(const std::string &text, std::vector<WCHAR> &wide);
bool getHarnessFilePath(const std::string &overridePath, const char *defaultName,
                        std::string &path, std::string &error);
bool resolveWorkspaceDirectory(const std::string &workspace, std::string &root,
                               std::string &error);
bool loadConfig(const char *fileName, std::string &host, int &port, std::string &path,
                std::string &model, std::string &apiKey, int &maxToolRounds,
                int &autoCompactContextLimit, std::string &workspace,
                CompilerToolList &compilerTools, bool &autoMode, std::string &error);
bool loadSystemPrompt(const char *fileName, std::string &systemPrompt, std::string &error);
bool compactMessages(const std::string &host, int port, const std::string &path,
                     const std::string &apiKey, const std::string &model,
                     std::vector<ChatMessage> &messages, bool &compacted,
                     TokenUsage &lastUsage, TokenUsage &sessionUsage, TokenUsage &totalUsage,
                     std::string &error);
bool chatTurn(const std::string &host, int port, const std::string &path,
              const std::string &apiKey, const std::string &model,
              const std::string &systemPrompt, const std::string &workspaceRoot,
              const CompilerToolList &compilerTools, bool autoMode,
              std::vector<ChatMessage> &history,
              const std::string &prompt, int maxToolRounds,
              int autoCompactContextLimit, TokenUsage &lastUsage,
              TokenUsage &sessionUsage, TokenUsage &totalUsage, std::string &error);

#endif
