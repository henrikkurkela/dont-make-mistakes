#define HARNESS_GUI
#include "../main.cpp"

static int failures = 0;
static int checks = 0;

static void checkResult(const char *name, bool condition, const std::string &error = std::string())
{
    ++checks;
    if (condition) {
        printf("PASS %s\n", name);
    } else {
        printf("FAIL %s\n%s\n", name, error.c_str());
        ++failures;
    }
}

static size_t countOccurrences(const std::string &text, const std::string &needle)
{
    if (needle.empty()) {
        return 0;
    }
    size_t count = 0;
    size_t position = 0;
    while ((position = text.find(needle, position)) != std::string::npos) {
        ++count;
        position += needle.size();
    }
    return count;
}

static bool writeTestFile(const std::string &path, const std::string &content)
{
    FILE *file = fopen(path.c_str(), "wb");
    if (file == NULL) {
        return false;
    }
    bool ok = fwrite(content.data(), 1, content.size(), file) == content.size();
    if (fclose(file) != 0) {
        ok = false;
    }
    return ok;
}

static bool makeTestDirectory(const std::string &path)
{
    DWORD attributes = GetFileAttributesA(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES) {
        return (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    }
    return CreateDirectoryA(path.c_str(), NULL) != 0;
}

static void removeTestTree(const std::string &path)
{
    DWORD attributes = GetFileAttributesA(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        return;
    }
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) == 0 || isReparseToolEntry(attributes)) {
        DeleteFileA(path.c_str());
        return;
    }
    std::string pattern = joinToolPath(path, "*");
    WIN32_FIND_DATAA data;
    HANDLE findHandle = FindFirstFileA(pattern.c_str(), &data);
    if (findHandle != INVALID_HANDLE_VALUE) {
        for (;;) {
            std::string name = data.cFileName;
            if (name != "." && name != "..") {
                removeTestTree(joinToolPath(path, name));
            }
            if (!FindNextFileA(findHandle, &data)) {
                break;
            }
        }
        FindClose(findHandle);
    }
    RemoveDirectoryA(path.c_str());
}

struct TestWorkspace
{
    std::string root;
    bool ok;

    TestWorkspace() : ok(false)
    {
        char currentDirectory[1024];
        DWORD length = GetCurrentDirectoryA((DWORD)sizeof(currentDirectory), currentDirectory);
        if (length == 0 || length >= sizeof(currentDirectory)) {
            return;
        }
        std::string current(currentDirectory, (size_t)length);
        for (int attempt = 0; attempt < 100; ++attempt) {
            char name[128];
            sprintf(name, "dmm_test_%lu_%d", (unsigned long)GetCurrentProcessId(), attempt);
            std::string candidate = joinToolPath(current, name);
            if (CreateDirectoryA(candidate.c_str(), NULL)) {
                root = candidate;
                ok = true;
                return;
            }
            if (GetLastError() != ERROR_ALREADY_EXISTS) {
                return;
            }
        }
    }

    ~TestWorkspace()
    {
        if (!root.empty()) {
            removeTestTree(root);
        }
    }
};

struct ConfigValues
{
    std::string host;
    int port;
    std::string path;
    std::string model;
    std::string apiKey;
    int maxToolRounds;
    int autoCompact;
    std::string workspace;
    CompilerToolList tools;
    bool autoMode;
    std::string error;

    ConfigValues() : host("example.invalid"), port(9931), path("/v1/chat/completions"),
                     maxToolRounds(32), autoCompact(0), autoMode(true)
    {
    }
};

static bool loadValues(const std::string &name, ConfigValues &values)
{
    values.error.clear();
    return loadConfig(name.c_str(), values.host, values.port, values.path, values.model,
                      values.apiKey, values.maxToolRounds, values.autoCompact, values.workspace,
                      values.tools, values.autoMode, values.error);
}

static bool approvalResponse = false;
static int approvalCalls = 0;
static std::string lastDescription;

static bool testApprovalCallback(const std::string &description, void *context)
{
    (void)context;
    ++approvalCalls;
    lastDescription = description;
    return approvalResponse;
}

static ToolCall makeCall(const char *name, const std::string &arguments)
{
    ToolCall call;
    call.name = name;
    call.arguments = arguments;
    return call;
}

static void checkRequirement(const char *name, const ToolCall &call, int expected)
{
    std::string error;
    checkResult(name, toolApprovalRequirement(call, error) == expected, error);
}

static void expectInvalidXml(const TestWorkspace &workspace, const char *name,
                             const std::string &text)
{
    std::string path = joinToolPath(workspace.root, name);
    if (!writeTestFile(path, text)) {
        checkResult(name, false, "Could not create test input.");
        return;
    }
    ConfigValues values;
    bool ok = loadValues(path, values);
    DeleteFileA(path.c_str());
    checkResult(name, !ok, values.error);
}

int main()
{
    TestWorkspace workspace;
    if (!workspace.ok) {
        printf("Could not create test workspace.\n");
        return 2;
    }

    const std::string autoTrue = joinToolPath(workspace.root, "auto_true.xml");
    writeTestFile(autoTrue, "<harness><approval auto_mode=\"true\"/></harness>");
    ConfigValues values;
    bool ok = loadValues(autoTrue, values);
    checkResult("XML auto mode true", ok && values.autoMode, values.error);

    const std::string autoFalse = joinToolPath(workspace.root, "auto_false.xml");
    writeTestFile(autoFalse, "<harness><approval auto_mode=\"false\"/></harness>");
    ok = loadValues(autoFalse, values);
    checkResult("XML auto mode false", ok && !values.autoMode, values.error);

    const std::string autoDefault = joinToolPath(workspace.root, "auto_default.xml");
    writeTestFile(autoDefault, "<harness/>");
    ok = loadValues(autoDefault, values);
    checkResult("XML default is false", ok && !values.autoMode, values.error);

    expectInvalidXml(workspace, "approval_invalid.xml",
                     "<harness><approval auto_mode=\"yes\"/></harness>");
    expectInvalidXml(workspace, "approval_duplicate.xml",
                     "<harness><approval/><approval/></harness>");
    expectInvalidXml(workspace, "approval_audit.xml",
                     "<harness><approval auto_mode=\"false\" audit=\"true\"/></harness>");

    checkRequirement("Delete requires approval",
                     makeCall("delete_file", "{\"path\":\"folder/file.txt\"}"), 1);
    checkRequirement("Delete dry run bypasses approval",
                     makeCall("delete_file", "{\"path\":\"folder/file.txt\",\"dry_run\":true}"), 0);
    checkRequirement("Edit requires approval",
                     makeCall("edit_file", "{\"path\":\"file.txt\",\"old_string\":\"a\",\"new_string\":\"b\"}"), 1);
    checkRequirement("Move requires approval",
                     makeCall("move_file", "{\"source_path\":\"a\",\"destination_path\":\"b\"}"), 1);
    checkRequirement("Compiler command requires approval",
                     makeCall("run_command", "{\"tool\":\"gcc\"}"), 1);
    checkRequirement("Compiler dry run bypasses approval",
                     makeCall("run_command", "{\"tool\":\"gcc\",\"dry_run\":true}"), 0);
    checkRequirement("Create remains automatic",
                     makeCall("create_file", "{\"path\":\"new.txt\",\"content\":\"x\"}"), 0);
    checkRequirement("Read remains automatic",
                     makeCall("read_file", "{\"path\":\"file.txt\"}"), 0);
    checkRequirement("Invalid dry run is rejected",
                     makeCall("delete_file", "{\"path\":\"file.txt\",\"dry_run\":\"yes\"}"), -1);

    ToolCall approvalCall = makeCall("delete_file", "{\"path\":\"folder/file.txt\"}");
    std::string error;
    approvalCalls = 0;
    approvalResponse = false;
    setHarnessApprovalCallback(testApprovalCallback, NULL);
    ok = requestToolApproval(approvalCall, error);
    checkResult("Approval denial is returned", !ok && approvalCalls == 1 &&
                error.find("Approval denied") != std::string::npos &&
                lastDescription.find("delete_file") != std::string::npos &&
                lastDescription.find("folder/file.txt") != std::string::npos, error);
    approvalResponse = true;
    ok = requestToolApproval(approvalCall, error);
    checkResult("Approval acceptance is returned", ok && approvalCalls == 2, error);
    setHarnessApprovalCallback(NULL, NULL);
    ok = requestToolApproval(approvalCall, error);
    checkResult("Missing approval handler denies safely", !ok &&
                error.find("no approval handler") != std::string::npos, error);

    checkResult("Create nested fixture directory",
                makeTestDirectory(joinToolPath(workspace.root, "nested")));
    checkResult("Create git fixture directory",
                makeTestDirectory(joinToolPath(workspace.root, ".git")));
    checkResult("Write text fixture A", writeTestFile(joinToolPath(workspace.root, "a.txt"),
                "Hello world\r\nsecond TODO line\r\nthird todo line\r\n"));
    checkResult("Write text fixture B", writeTestFile(joinToolPath(workspace.root, "nested\\b.txt"),
                "TODO first\nNo match\rTODO last\r"));
    std::string binary = "TODO";
    binary += '\0';
    binary += "HIDDEN";
    checkResult("Write binary fixture", writeTestFile(joinToolPath(workspace.root, "binary.dat"), binary));
    checkResult("Write protected config fixture",
                writeTestFile(joinToolPath(workspace.root, "config.xml"), "TODO secret"));
    checkResult("Write protected agents fixture",
                writeTestFile(joinToolPath(workspace.root, "agents.md"), "TODO agent"));
    checkResult("Write git fixture", writeTestFile(joinToolPath(workspace.root, ".git\\hidden.txt"),
                "TODO git"));

    CompilerToolList compilerTools = defaultCompilerTools();
    std::string result;
    ok = searchContentTool(workspace.root, ".", "todo", result, error);
    checkResult("Content search recursive and case-insensitive", ok &&
                result.find("a.txt:2:") != std::string::npos &&
                result.find("a.txt:3:") != std::string::npos &&
                result.find(joinToolPath("nested", "b.txt") + ":1:") != std::string::npos &&
                result.find(joinToolPath("nested", "b.txt") + ":3:") != std::string::npos &&
                result.find("second TODO line") != std::string::npos &&
                result.find("third todo line") != std::string::npos, error + result);
    checkResult("Content search skips protected and binary files",
                result.find("binary.dat") == std::string::npos &&
                result.find("config.xml") == std::string::npos &&
                result.find("agents.md") == std::string::npos &&
                result.find("hidden.txt") == std::string::npos &&
                result.find("TODO secret") == std::string::npos &&
                result.find("TODO agent") == std::string::npos &&
                result.find("TODO git") == std::string::npos, result);
    checkResult("Content search sorts results",
                result.find("a.txt:2:") < result.find(joinToolPath("nested", "b.txt") + ":1:"),
                result);

    ok = searchContentTool(joinToolPath(workspace.root, "a.txt"), "a.txt", "hello", result, error);
    checkResult("Content search single file", ok && result.find("a.txt:1:") != std::string::npos,
                error + result);
    ok = searchContentTool(joinToolPath(workspace.root, "binary.dat"), "binary.dat", "TODO",
                           result, error);
    checkResult("Content search binary file is skipped", ok &&
                result.find("(no matches)") != std::string::npos, error + result);

    ToolCall searchCall = makeCall("search_content", "{\"query\":\"todo\",\"path\":\"nested\"}");
    ok = executeHarnessTool(searchCall, workspace.root, compilerTools, result, error);
    checkResult("Content search optional path", ok &&
                result.find(joinToolPath("nested", "b.txt") + ":1:") != std::string::npos &&
                result.find("a.txt:") == std::string::npos, error + result);
    searchCall.arguments = "{\"query\":\"hello\"}";
    ok = executeHarnessTool(searchCall, workspace.root, compilerTools, result, error);
    checkResult("Content search default path", ok && result.find("a.txt:1:") != std::string::npos,
                error + result);
    searchCall.arguments = "{\"query\":\"not-present\"}";
    ok = executeHarnessTool(searchCall, workspace.root, compilerTools, result, error);
    checkResult("Content search no matches", ok && result.find("(no matches)") != std::string::npos,
                error + result);

    searchCall.arguments = "{\"query\":\"\"}";
    ok = executeHarnessTool(searchCall, workspace.root, compilerTools, result, error);
    checkResult("Content search rejects empty query", !ok && !error.empty(), error);
    searchCall.arguments = "{\"query\":\"bad\nquery\"}";
    ok = executeHarnessTool(searchCall, workspace.root, compilerTools, result, error);
    checkResult("Content search rejects control query", !ok && !error.empty(), error);
    searchCall.arguments = "{\"query\":\"x\",\"path\":\"../outside\"}";
    ok = executeHarnessTool(searchCall, workspace.root, compilerTools, result, error);
    checkResult("Content search rejects parent path", !ok && !error.empty(), error);
    searchCall.arguments = "{\"query\":\"x\",\"path\":\"config.xml\"}";
    ok = executeHarnessTool(searchCall, workspace.root, compilerTools, result, error);
    checkResult("Content search rejects protected path", !ok && !error.empty(), error);
    searchCall.arguments = "{\"query\":\"x\",\"path\":\".git\"}";
    ok = executeHarnessTool(searchCall, workspace.root, compilerTools, result, error);
    checkResult("Content search rejects explicit git directory", !ok && !error.empty(), error);
    searchCall.arguments = "{\"query\":\"x\",\"path\":\".git\\\\hidden.txt\"}";
    ok = executeHarnessTool(searchCall, workspace.root, compilerTools, result, error);
    checkResult("Content search rejects git file path", !ok && !error.empty(), error);
    searchCall.arguments = "{\"path\":\".\"}";
    ok = executeHarnessTool(searchCall, workspace.root, compilerTools, result, error);
    checkResult("Content search requires query", !ok && !error.empty(), error);
    searchCall.arguments = "{\"query\":\"" + std::string(257, 'x') + "\"}";
    ok = executeHarnessTool(searchCall, workspace.root, compilerTools, result, error);
    checkResult("Content search rejects long query", !ok && !error.empty(), error);

    std::string many;
    for (int i = 0; i < 105; ++i) {
        many += "MANY\n";
    }
    writeTestFile(joinToolPath(workspace.root, "many.txt"), many);
    ok = searchContentTool(workspace.root, ".", "many", result, error);
    checkResult("Content search match limit", ok && countOccurrences(result, "MANY") == 100 &&
                result.find("(truncated)") != std::string::npos, error + result);

    std::string longLine(300, 'x');
    std::string snippet = contentSearchSnippet(longLine);
    checkResult("Content snippet limit", snippet.size() == 200 &&
                snippet.substr(snippet.size() - 3) == "...", snippet);
    snippet = contentSearchSnippet("a\nb\tc");
    checkResult("Content snippet sanitizes controls",
                snippet.find('\n') == std::string::npos && snippet.find('\t') == std::string::npos,
                snippet);

    ContentSearchContext synthetic;
    for (int i = 0; i < 100; ++i) {
        ContentSearchMatch match;
        match.path = std::string(1000, 'p');
        match.line = (size_t)i + 1;
        match.snippet = std::string(200, 'x');
        synthetic.matches.push_back(match);
    }
    std::string formatted = formatContentSearchResult(synthetic);
    checkResult("Content result output cap", formatted.size() <= 64 * 1024 &&
                synthetic.truncated && formatted.find("(truncated)") != std::string::npos,
                formatted);
    ContentSearchContext skippedContext;
    skippedContext.skipped = 2;
    formatted = formatContentSearchResult(skippedContext);
    checkResult("Content skipped marker", formatted.find("(some files were skipped)") != std::string::npos,
                formatted);

    ContentSearchContext limitContext;
    limitContext.visited = 1000;
    checkResult("Content visited limit", contentSearchStopped(limitContext, 0));
    ContentSearchContext depthContext;
    checkResult("Content depth limit", contentSearchStopped(depthContext, 33));

    ok = searchFilesTool(workspace.root, ".", "a.txt", result, error);
    checkResult("Filename search regression", ok && result.find("a.txt") != std::string::npos,
                error + result);
    ToolCall filenameSearchCall = makeCall("search_files", "{\"path\":\".git\",\"query\":\"x\"}");
    ok = executeHarnessTool(filenameSearchCall, workspace.root, compilerTools, result, error);
    checkResult("Filename search rejects explicit git directory", !ok && !error.empty(), error);
    std::string definitions = toolDefinitionsJson(compilerTools);
    checkResult("Content search schema", definitions.find("\"search_content\"") != std::string::npos &&
                findJsonValueEnd(definitions, 0) == definitions.size(), definitions);

    if (failures == 0) {
        printf("All %d checks passed.\n", checks);
        return 0;
    }
    printf("%d of %d checks failed.\n", failures, checks);
    return 1;
}
