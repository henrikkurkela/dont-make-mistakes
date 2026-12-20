#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <string>
#include <vector>
#include <algorithm>
#include <conio.h>
#include "harness_core.h"

#ifndef CP_UTF8
#define CP_UTF8 65001
#endif

static UINT outputCodePage = CP_UTF8;
#ifndef HARNESS_GUI
static UINT originalConsoleCodePage = 0;
static bool consoleCodePageChanged = false;
#endif
static HarnessOutputCallback harnessOutputCallback = NULL;
static void *harnessOutputContext = NULL;
static HarnessApprovalCallback harnessApprovalCallback = NULL;
static void *harnessApprovalContext = NULL;

void setHarnessOutputCallback(HarnessOutputCallback callback, void *context)
{
    harnessOutputCallback = callback;
    harnessOutputContext = context;
}

void setHarnessApprovalCallback(HarnessApprovalCallback callback, void *context)
{
    harnessApprovalCallback = callback;
    harnessApprovalContext = context;
}

enum ConsoleColor
{
    CONSOLE_COLOR_PROMPT,
    CONSOLE_COLOR_TOOL,
    CONSOLE_COLOR_ERROR,
    CONSOLE_COLOR_HEADING
};

struct ConsoleColorState
{
    HANDLE handle;
    WORD attributes;
    bool enabled;
};

static ConsoleColorState stdoutColorState = { NULL, 0, false };
static ConsoleColorState stderrColorState = { NULL, 0, false };

#ifndef HARNESS_GUI
static void initializeConsoleColorState(ConsoleColorState &state, DWORD handleType)
{
    CONSOLE_SCREEN_BUFFER_INFO info;
    state.handle = GetStdHandle(handleType);
    state.enabled = false;
    if (GetFileType(state.handle) == FILE_TYPE_CHAR &&
        GetConsoleScreenBufferInfo(state.handle, &info)) {
        state.attributes = info.wAttributes;
        state.enabled = true;
    }
}

static void initializeConsoleColors()
{
    initializeConsoleColorState(stdoutColorState, STD_OUTPUT_HANDLE);
    initializeConsoleColorState(stderrColorState, STD_ERROR_HANDLE);
}
#endif

static ConsoleColorState *consoleColorStateFor(FILE *out)
{
    if (out == stdout) {
        return &stdoutColorState;
    }
    if (out == stderr) {
        return &stderrColorState;
    }
    return NULL;
}

static void setConsoleColor(FILE *out, ConsoleColor color)
{
    ConsoleColorState *state = consoleColorStateFor(out);
    if (state == NULL || !state->enabled) {
        return;
    }
    WORD attributes = state->attributes;
    switch (color) {
    case CONSOLE_COLOR_PROMPT:
        attributes = (attributes & 0xF0) | FOREGROUND_GREEN | FOREGROUND_BLUE | FOREGROUND_INTENSITY;
        break;
    case CONSOLE_COLOR_TOOL:
        attributes = (attributes & 0xF0) | FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_INTENSITY;
        break;
    case CONSOLE_COLOR_ERROR:
        attributes = (attributes & 0xF0) | FOREGROUND_RED | FOREGROUND_INTENSITY;
        break;
    case CONSOLE_COLOR_HEADING:
        attributes = (attributes & 0xF0) | FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE | FOREGROUND_INTENSITY;
        break;
    }
    SetConsoleTextAttribute(state->handle, attributes);
}

static void resetConsoleColor(FILE *out)
{
    ConsoleColorState *state = consoleColorStateFor(out);
    if (state != NULL && state->enabled) {
        SetConsoleTextAttribute(state->handle, state->attributes);
    }
}

#ifndef HARNESS_GUI
static void restoreConsoleColors()
{
    if (stdoutColorState.enabled) {
        SetConsoleTextAttribute(stdoutColorState.handle, stdoutColorState.attributes);
        stdoutColorState.enabled = false;
    }
    if (stderrColorState.enabled) {
        SetConsoleTextAttribute(stderrColorState.handle, stderrColorState.attributes);
        stderrColorState.enabled = false;
    }
}
#endif

#ifndef HARNESS_GUI
static void printUsage(FILE *out, const char *program)
{
    fprintf(out, "Usage: %s [-h host] [-p port] [-r path] [-m model] [-c config] [-a agents] [-w workspace] [prompt]\n", program);
    fprintf(out, "Interactive chat: type a message and press Enter; ESC quits.\n");
    fprintf(out, "Config: config.xml beside the executable unless -c is used.\n");
    fprintf(out, "XML sections: endpoint, workspace, limits, approval, and tools (compiler entries only).\n");
    fprintf(out, "System prompt: agents.md beside the executable unless -a is used.\n");
    fprintf(out, "Workspace: file tools use -w or the workspace config value; defaults to the current directory.\n");
    fprintf(out, "Precedence: command line > environment > configuration file > defaults.\n");
    fprintf(out, "Environment: OPENAI_API_KEY and OPENAI_MODEL override the configuration file.\n");
    fprintf(out, "Defaults: host=example.invalid, port=9931, path=/v1/chat/completions, max_tool_rounds=32,\n");
    fprintf(out, "auto_compact_context_limit=0 (disabled), workspace=current directory.\n");
    fprintf(out, "Approval: auto_mode=false (prompts for destructive actions).\n");
    fprintf(out, "Compilers: gcc and g++ in C:\\Dev-Cpp\\bin, with PATH fallback.\n");
}
#endif

static std::string lowerCopy(const std::string &value)
{
    std::string result = value;
    for (size_t i = 0; i < result.size(); ++i) {
        result[i] = (char)tolower((unsigned char)result[i]);
    }
    return result;
}

static std::string trimCopy(const std::string &value)
{
    size_t first = 0;
    size_t last = value.size();
    while (first < last && isspace((unsigned char)value[first])) {
        ++first;
    }
    while (last > first && isspace((unsigned char)value[last - 1])) {
        --last;
    }
    return value.substr(first, last - first);
}

static bool parsePort(const std::string &value, int &port)
{
    char *end = NULL;
    long parsed = strtol(value.c_str(), &end, 10);
    if (end == value.c_str() || *end != '\0' || parsed < 1 || parsed > 65535) {
        return false;
    }
    port = (int)parsed;
    return true;
}

static bool parseToolRoundLimit(const std::string &value, int &limit)
{
    char *end = NULL;
    long parsed = strtol(value.c_str(), &end, 10);
    if (end == value.c_str() || *end != '\0' || parsed < 1 || parsed > 1000) {
        return false;
    }
    limit = (int)parsed;
    return true;
}

static bool parseAutoCompactLimit(const std::string &value, int &limit)
{
    char *end = NULL;
    long parsed = strtol(value.c_str(), &end, 10);
    if (end == value.c_str() || *end != '\0' || parsed < 0 || parsed > 1048576) {
        return false;
    }
    limit = (int)parsed;
    return true;
}

static CompilerToolConfig makeDefaultCompilerTool(const std::string &id,
                                                   const std::string &executable)
{
    CompilerToolConfig tool;
    tool.id = id;
    tool.binDirectory = "C:\\Dev-Cpp\\bin";
    tool.executable = executable;
    return tool;
}

static CompilerToolList defaultCompilerTools()
{
    CompilerToolList tools;
    tools.push_back(makeDefaultCompilerTool("gcc", "gcc.exe"));
    tools.push_back(makeDefaultCompilerTool("g++", "g++.exe"));
    return tools;
}

static void appendUtf8(std::string &value, unsigned long codePoint);

struct XmlAttribute
{
    std::string name;
    std::string value;
};

struct XmlNode
{
    std::string name;
    std::vector<XmlAttribute> attributes;
    std::vector<XmlNode> children;
    std::string text;
};

static bool xmlIsSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool xmlNameStart(char c)
{
    unsigned char value = (unsigned char)c;
    return isalpha(value) != 0 || c == '_';
}

static bool xmlNameCharacter(char c)
{
    unsigned char value = (unsigned char)c;
    return isalnum(value) != 0 || c == '_' || c == '-' || c == '.';
}

static bool xmlDecodeEntities(const std::string &input, std::string &output, std::string &error)
{
    output.clear();
    for (size_t i = 0; i < input.size();) {
        unsigned char c = (unsigned char)input[i];
        if (c == '&') {
            size_t semicolon = input.find(';', i + 1);
            if (semicolon == std::string::npos || semicolon - i > 32) {
                error = "Invalid XML entity.";
                return false;
            }
            std::string entity = input.substr(i + 1, semicolon - i - 1);
            if (entity == "amp") {
                output += '&';
            } else if (entity == "lt") {
                output += '<';
            } else if (entity == "gt") {
                output += '>';
            } else if (entity == "quot") {
                output += '"';
            } else if (entity == "apos") {
                output += '\'';
            } else if (!entity.empty() && entity[0] == '#') {
                size_t position = 1;
                int base = 10;
                if (position < entity.size() && (entity[position] == 'x' || entity[position] == 'X')) {
                    base = 16;
                    ++position;
                }
                if (position == entity.size()) {
                    error = "Invalid numeric XML entity.";
                    return false;
                }
                unsigned long codePoint = 0;
                for (; position < entity.size(); ++position) {
                    char digitCharacter = entity[position];
                    int digit = -1;
                    if (digitCharacter >= '0' && digitCharacter <= '9') {
                        digit = digitCharacter - '0';
                    } else if (base == 16 && digitCharacter >= 'a' && digitCharacter <= 'f') {
                        digit = digitCharacter - 'a' + 10;
                    } else if (base == 16 && digitCharacter >= 'A' && digitCharacter <= 'F') {
                        digit = digitCharacter - 'A' + 10;
                    }
                    if (digit < 0 || digit >= base ||
                        codePoint > (0x10FFFFUL - (unsigned long)digit) / (unsigned long)base) {
                        error = "Invalid numeric XML entity.";
                        return false;
                    }
                    codePoint = codePoint * (unsigned long)base + (unsigned long)digit;
                }
                if (codePoint == 0 || codePoint > 0x10FFFFUL ||
                    (codePoint >= 0xD800UL && codePoint <= 0xDFFFUL) ||
                    (codePoint < 0x20UL && codePoint != 9 && codePoint != 10 && codePoint != 13)) {
                    error = "Invalid XML character reference.";
                    return false;
                }
                appendUtf8(output, codePoint);
            } else {
                error = "Unknown XML entity.";
                return false;
            }
            i = semicolon + 1;
            continue;
        }
        if (c == '<' || c == 0 || (c < 0x20 && c != '\t' && c != '\r' && c != '\n')) {
            error = "Invalid character in XML value.";
            return false;
        }
        output += (char)c;
        ++i;
    }
    return true;
}

struct XmlParser
{
    const std::string &text;
    size_t position;
    std::string error;

    XmlParser(const std::string &input) : text(input), position(0)
    {
    }

    bool fail(const std::string &message)
    {
        if (error.empty()) {
            error = message;
        }
        return false;
    }

    bool consume(const char *token)
    {
        size_t length = strlen(token);
        if (position + length > text.size() || text.compare(position, length, token) != 0) {
            return false;
        }
        position += length;
        return true;
    }

    void skipSpace()
    {
        while (position < text.size() && xmlIsSpace(text[position])) {
            ++position;
        }
    }

    bool skipComment()
    {
        if (!consume("<!--")) {
            return fail("Expected an XML comment.");
        }
        size_t end = text.find("-->", position);
        if (end == std::string::npos) {
            return fail("Unterminated XML comment.");
        }
        size_t doubleHyphen = text.find("--", position);
        if (doubleHyphen != std::string::npos && doubleHyphen < end) {
            return fail("Invalid '--' in XML comment.");
        }
        position = end + 3;
        return true;
    }

    bool skipMisc()
    {
        for (;;) {
            skipSpace();
            if (position + 4 <= text.size() && text.compare(position, 4, "<!--") == 0) {
                if (!skipComment()) {
                    return false;
                }
                continue;
            }
            return true;
        }
    }

    bool parseName(std::string &name)
    {
        if (position >= text.size() || !xmlNameStart(text[position])) {
            return fail("Expected an XML name.");
        }
        size_t start = position++;
        while (position < text.size() && xmlNameCharacter(text[position])) {
            ++position;
        }
        name = text.substr(start, position - start);
        return true;
    }

    bool parseAttributeValue(std::string &value)
    {
        if (position >= text.size() || (text[position] != '"' && text[position] != '\'')) {
            return fail("XML attribute values must be quoted.");
        }
        char quote = text[position++];
        size_t start = position;
        while (position < text.size() && text[position] != quote) {
            unsigned char c = (unsigned char)text[position];
            if (c == '<' || c == 0 || (c < 0x20 && c != '\t' && c != '\r' && c != '\n')) {
                return fail("Invalid character in XML attribute.");
            }
            ++position;
        }
        if (position >= text.size()) {
            return fail("Unterminated XML attribute value.");
        }
        std::string raw = text.substr(start, position - start);
        ++position;
        std::string decodeError;
        if (!xmlDecodeEntities(raw, value, decodeError)) {
            return fail(decodeError);
        }
        return true;
    }

    bool parseNode(XmlNode &node, int depth)
    {
        if (depth > 32) {
            return fail("XML nesting is too deep.");
        }
        node.attributes.clear();
        node.children.clear();
        node.text.clear();
        if (!consume("<") || !parseName(node.name)) {
            return false;
        }
        for (;;) {
            skipSpace();
            if (consume("/>")) {
                return true;
            }
            if (consume(">")) {
                break;
            }
            if (position >= text.size()) {
                return fail("Unterminated XML start tag.");
            }
            XmlAttribute attribute;
            if (!parseName(attribute.name)) {
                return false;
            }
            for (size_t i = 0; i < node.attributes.size(); ++i) {
                if (node.attributes[i].name == attribute.name) {
                    return fail("Duplicate XML attribute.");
                }
            }
            skipSpace();
            if (!consume("=")) {
                return fail("Expected '=' after XML attribute name.");
            }
            skipSpace();
            if (!parseAttributeValue(attribute.value)) {
                return false;
            }
            node.attributes.push_back(attribute);
        }
        for (;;) {
            if (position >= text.size()) {
                return fail("Unterminated XML element.");
            }
            if (consume("</")) {
                std::string closingName;
                if (!parseName(closingName)) {
                    return false;
                }
                skipSpace();
                if (!consume(">")) {
                    return fail("Malformed XML closing tag.");
                }
                if (closingName != node.name) {
                    return fail("Mismatched XML closing tag.");
                }
                return true;
            }
            if (position + 4 <= text.size() && text.compare(position, 4, "<!--") == 0) {
                if (!skipComment()) {
                    return false;
                }
                continue;
            }
            if (text[position] == '<') {
                if (position + 1 < text.size() && (text[position + 1] == '?' || text[position + 1] == '!')) {
                    return fail("Unsupported XML declaration or markup.");
                }
                XmlNode child;
                if (!parseNode(child, depth + 1)) {
                    return false;
                }
                node.children.push_back(child);
                continue;
            }
            size_t start = position;
            while (position < text.size() && text[position] != '<') {
                ++position;
            }
            std::string raw = text.substr(start, position - start);
            if (raw.find("]]>") != std::string::npos) {
                return fail("Invalid CDATA terminator in XML text.");
            }
            std::string decoded;
            std::string decodeError;
            if (!xmlDecodeEntities(raw, decoded, decodeError)) {
                return fail(decodeError);
            }
            node.text += decoded;
        }
    }

    bool parse(XmlNode &root)
    {
        if (text.size() >= 3 && (unsigned char)text[0] == 0xEF &&
            (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) {
            position = 3;
        }
        if (!skipMisc()) {
            return false;
        }
        if (consume("<?xml")) {
            size_t end = text.find("?>", position);
            if (end == std::string::npos) {
                return fail("Unterminated XML declaration.");
            }
            position = end + 2;
            if (!skipMisc()) {
                return false;
            }
        }
        if (position >= text.size() || text[position] != '<') {
            return fail("Expected a root XML element.");
        }
        if (!parseNode(root, 0) || !skipMisc()) {
            return false;
        }
        if (position != text.size()) {
            return fail("Unexpected content after the root XML element.");
        }
        return true;
    }
};

static const XmlAttribute *xmlFindAttribute(const XmlNode &node, const char *name)
{
    for (size_t i = 0; i < node.attributes.size(); ++i) {
        if (node.attributes[i].name == name) {
            return &node.attributes[i];
        }
    }
    return NULL;
}

static bool xmlValidateAttributes(const XmlNode &node, const char *const *allowed,
                                  size_t allowedCount, std::string &error)
{
    for (size_t i = 0; i < node.attributes.size(); ++i) {
        bool found = false;
        for (size_t j = 0; j < allowedCount; ++j) {
            if (node.attributes[i].name == allowed[j]) {
                found = true;
                break;
            }
        }
        if (!found) {
            error = "Unknown attribute '" + node.attributes[i].name + "' on <" + node.name + ">.";
            return false;
        }
    }
    return true;
}

static bool xmlOnlyWhitespace(const std::string &text)
{
    for (size_t i = 0; i < text.size(); ++i) {
        if (!xmlIsSpace(text[i])) {
            return false;
        }
    }
    return true;
}

static bool xmlValidateLeaf(const XmlNode &node, std::string &error)
{
    if (!node.children.empty() || !xmlOnlyWhitespace(node.text)) {
        error = "Element <" + node.name + "> must contain only attributes.";
        return false;
    }
    return true;
}

static bool xmlParseBoolean(const std::string &value, bool &result)
{
    if (value == "true") {
        result = true;
        return true;
    }
    if (value == "false") {
        result = false;
        return true;
    }
    return false;
}

static bool validCompilerId(const std::string &id)
{
    if (id.empty() || (!isalnum((unsigned char)id[0]) && id[0] != '_')) {
        return false;
    }
    bool hasAlphaNumeric = false;
    for (size_t i = 0; i < id.size(); ++i) {
        unsigned char c = (unsigned char)id[i];
        if (isalnum(c)) {
            hasAlphaNumeric = true;
        } else if (c != '_' && c != '+' && c != '-' && c != '.') {
            return false;
        }
    }
    return hasAlphaNumeric;
}

static bool validCompilerDirectory(const std::string &directory)
{
    for (size_t i = 0; i < directory.size(); ++i) {
        unsigned char c = (unsigned char)directory[i];
        if (c < 32 || c == 127) {
            return false;
        }
    }
    return true;
}

static bool normalizeCompilerFileName(const std::string &input, std::string &fileName,
                                      std::string &error)
{
    if (input.empty() || input[0] == '.' ||
        (!isalnum((unsigned char)input[0]) && input[0] != '_')) {
        error = "Compiler executable must be a file name, not a path.";
        return false;
    }
    bool hasAlphaNumeric = false;
    for (size_t i = 0; i < input.size(); ++i) {
        unsigned char c = (unsigned char)input[i];
        if (isalnum(c)) {
            hasAlphaNumeric = true;
        } else if (c != '_' && c != '+' && c != '-' && c != '.') {
            error = "Compiler executable must contain only letters, digits, '.', '_', '+', or '-'.";
            return false;
        }
    }
    if (!hasAlphaNumeric || input[input.size() - 1] == '.') {
        error = "Invalid compiler executable file name.";
        return false;
    }
    std::string lower = lowerCopy(input);
    if (lower.size() >= 4 && lower.substr(lower.size() - 4) == ".exe") {
        fileName = input;
    } else {
        fileName = input + ".exe";
    }
    return true;
}

static bool parseXmlCompilerTool(const XmlNode &node, CompilerToolConfig &tool, std::string &error)
{
    const char *allowed[] = { "id", "kind", "bin", "executable", "path_fallback", "enabled" };
    if (!xmlValidateAttributes(node, allowed, sizeof(allowed) / sizeof(allowed[0]), error) ||
        !xmlValidateLeaf(node, error)) {
        return false;
    }
    const XmlAttribute *idAttribute = xmlFindAttribute(node, "id");
    const XmlAttribute *kindAttribute = xmlFindAttribute(node, "kind");
    const XmlAttribute *executableAttribute = xmlFindAttribute(node, "executable");
    if (idAttribute == NULL || kindAttribute == NULL || executableAttribute == NULL) {
        error = "Each <tool> requires id, kind, and executable attributes.";
        return false;
    }
    if (kindAttribute->value != "compiler") {
        error = "Only kind=\"compiler\" tools are supported.";
        return false;
    }
    if (!validCompilerId(idAttribute->value)) {
        error = "Invalid compiler tool id.";
        return false;
    }
    std::string fileName;
    if (!normalizeCompilerFileName(executableAttribute->value, fileName, error)) {
        return false;
    }
    tool = CompilerToolConfig();
    tool.id = idAttribute->value;
    tool.executable = fileName;
    const XmlAttribute *binAttribute = xmlFindAttribute(node, "bin");
    if (binAttribute != NULL) {
        if (!validCompilerDirectory(binAttribute->value)) {
            error = "Invalid compiler bin directory.";
            return false;
        }
        tool.binDirectory = binAttribute->value;
    }
    const XmlAttribute *fallbackAttribute = xmlFindAttribute(node, "path_fallback");
    if (fallbackAttribute != NULL && !xmlParseBoolean(fallbackAttribute->value, tool.pathFallback)) {
        error = "path_fallback must be true or false.";
        return false;
    }
    const XmlAttribute *enabledAttribute = xmlFindAttribute(node, "enabled");
    if (enabledAttribute != NULL && !xmlParseBoolean(enabledAttribute->value, tool.enabled)) {
        error = "enabled must be true or false.";
        return false;
    }
    if (tool.binDirectory.empty() && !tool.pathFallback) {
        error = "A compiler with an empty bin needs path_fallback=\"true\".";
        return false;
    }
    return true;
}

static bool parseXmlConfig(const std::string &text, std::string &host, int &port, std::string &path,
                           std::string &model, std::string &apiKey, int &maxToolRounds,
                           int &autoCompactContextLimit, std::string &workspace,
                           CompilerToolList &compilerTools, bool &autoMode, std::string &error)
{
    compilerTools = defaultCompilerTools();
    autoMode = false;
    XmlNode root;
    XmlParser parser(text);
    if (!parser.parse(root)) {
        error = parser.error;
        return false;
    }
    if (root.name != "harness") {
        error = "The root element must be <harness>.";
        return false;
    }
    if (!xmlValidateAttributes(root, NULL, 0, error) || !xmlOnlyWhitespace(root.text)) {
        if (error.empty()) {
            error = "The <harness> element cannot contain text.";
        }
        return false;
    }

    bool endpointSeen = false;
    bool workspaceSeen = false;
    bool limitsSeen = false;
    bool approvalSeen = false;
    bool toolsSeen = false;
    CompilerToolList parsedTools;
    for (size_t i = 0; i < root.children.size(); ++i) {
        const XmlNode &node = root.children[i];
        if (node.name == "endpoint") {
            if (endpointSeen) {
                error = "Duplicate <endpoint> element.";
                return false;
            }
            endpointSeen = true;
            const char *allowed[] = { "host", "port", "path", "model", "api_key" };
            if (!xmlValidateAttributes(node, allowed, sizeof(allowed) / sizeof(allowed[0]), error) ||
                !xmlValidateLeaf(node, error)) {
                return false;
            }
            const XmlAttribute *attribute = xmlFindAttribute(node, "host");
            if (attribute != NULL) {
                host = attribute->value;
            }
            attribute = xmlFindAttribute(node, "port");
            if (attribute != NULL && !parsePort(attribute->value, port)) {
                error = "Invalid port in <endpoint>.";
                return false;
            }
            attribute = xmlFindAttribute(node, "path");
            if (attribute != NULL) {
                path = attribute->value;
            }
            attribute = xmlFindAttribute(node, "model");
            if (attribute != NULL) {
                model = attribute->value;
            }
            attribute = xmlFindAttribute(node, "api_key");
            if (attribute != NULL) {
                apiKey = attribute->value;
            }
        } else if (node.name == "workspace") {
            if (workspaceSeen) {
                error = "Duplicate <workspace> element.";
                return false;
            }
            workspaceSeen = true;
            const char *allowed[] = { "value" };
            if (!xmlValidateAttributes(node, allowed, sizeof(allowed) / sizeof(allowed[0]), error) ||
                !xmlValidateLeaf(node, error)) {
                return false;
            }
            const XmlAttribute *attribute = xmlFindAttribute(node, "value");
            if (attribute != NULL) {
                workspace = attribute->value;
            } else {
                workspace.clear();
            }
        } else if (node.name == "limits") {
            if (limitsSeen) {
                error = "Duplicate <limits> element.";
                return false;
            }
            limitsSeen = true;
            const char *allowed[] = { "max_tool_rounds", "auto_compact_context_limit" };
            if (!xmlValidateAttributes(node, allowed, sizeof(allowed) / sizeof(allowed[0]), error) ||
                !xmlValidateLeaf(node, error)) {
                return false;
            }
            const XmlAttribute *attribute = xmlFindAttribute(node, "max_tool_rounds");
            if (attribute != NULL && !parseToolRoundLimit(attribute->value, maxToolRounds)) {
                error = "Invalid max_tool_rounds in <limits> (expected 1-1000).";
                return false;
            }
            attribute = xmlFindAttribute(node, "auto_compact_context_limit");
            if (attribute != NULL && !parseAutoCompactLimit(attribute->value, autoCompactContextLimit)) {
                error = "Invalid auto_compact_context_limit in <limits> (expected 0-1048576).";
                return false;
            }
        } else if (node.name == "approval") {
            if (approvalSeen) {
                error = "Duplicate <approval> element.";
                return false;
            }
            approvalSeen = true;
            const char *allowed[] = { "auto_mode" };
            if (!xmlValidateAttributes(node, allowed, sizeof(allowed) / sizeof(allowed[0]), error) ||
                !xmlValidateLeaf(node, error)) {
                return false;
            }
            const XmlAttribute *attribute = xmlFindAttribute(node, "auto_mode");
            if (attribute != NULL && !xmlParseBoolean(attribute->value, autoMode)) {
                error = "auto_mode must be true or false.";
                return false;
            }
        } else if (node.name == "tools") {
            if (toolsSeen) {
                error = "Duplicate <tools> element.";
                return false;
            }
            toolsSeen = true;
            if (!xmlValidateAttributes(node, NULL, 0, error) || !xmlOnlyWhitespace(node.text)) {
                if (error.empty()) {
                    error = "The <tools> element cannot contain text.";
                }
                return false;
            }
            for (size_t j = 0; j < node.children.size(); ++j) {
                const XmlNode &child = node.children[j];
                if (child.name != "tool") {
                    error = "Only <tool> elements are allowed inside <tools>.";
                    return false;
                }
                CompilerToolConfig tool;
                if (!parseXmlCompilerTool(child, tool, error)) {
                    return false;
                }
                for (size_t k = 0; k < parsedTools.size(); ++k) {
                    if (lowerCopy(parsedTools[k].id) == lowerCopy(tool.id)) {
                        error = "Duplicate compiler tool id '" + tool.id + "'.";
                        return false;
                    }
                }
                parsedTools.push_back(tool);
            }
        } else {
            error = "Unknown element <" + node.name + "> in <harness>.";
            return false;
        }
    }
    if (toolsSeen) {
        compilerTools = parsedTools;
    }
    return true;
}

static bool readConfigText(const char *fileName, std::string &text, std::string &error)
{
    const size_t maximumSize = 1024 * 1024;
    FILE *file = fopen(fileName, "rb");
    if (file == NULL) {
        error = std::string("Could not open ") + fileName + ".";
        return false;
    }
    text.clear();
    char buffer[4096];
    for (;;) {
        size_t count = fread(buffer, 1, sizeof(buffer), file);
        if (count > 0) {
            if (text.size() > maximumSize || count > maximumSize - text.size()) {
                error = std::string(fileName) + " is too large (maximum 1 MiB).";
                fclose(file);
                return false;
            }
            text.append(buffer, count);
        }
        if (count < sizeof(buffer)) {
            if (ferror(file)) {
                error = std::string("Could not read ") + fileName + ".";
                fclose(file);
                return false;
            }
            break;
        }
    }
    fclose(file);
    return true;
}

bool loadConfig(const char *fileName, std::string &host, int &port, std::string &path,
                std::string &model, std::string &apiKey, int &maxToolRounds,
                int &autoCompactContextLimit, std::string &workspace,
                CompilerToolList &compilerTools, bool &autoMode, std::string &error)
{
    autoMode = false;
    DWORD attributes = GetFileAttributesA(fileName);
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        compilerTools = defaultCompilerTools();
        return true;
    }
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        error = std::string("Could not read ") + fileName + " as a configuration file.";
        return false;
    }
    std::string contents;
    if (!readConfigText(fileName, contents, error)) {
        return false;
    }
    if (!parseXmlConfig(contents, host, port, path, model, apiKey, maxToolRounds,
                        autoCompactContextLimit, workspace, compilerTools, autoMode, error)) {
        error = std::string(fileName) + ": " + error;
        return false;
    }
    return true;
}

bool loadSystemPrompt(const char *fileName, std::string &systemPrompt, std::string &error)
{
    FILE *file = fopen(fileName, "rb");
    if (file == NULL) {
        return true;
    }
    char buffer[4096];
    size_t count;
    while ((count = fread(buffer, 1, sizeof(buffer), file)) > 0) {
        systemPrompt.append(buffer, count);
    }
    if (ferror(file)) {
        error = "Could not read agents.md.";
        fclose(file);
        return false;
    }
    fclose(file);
    return true;
}

static bool getExecutableDirectory(std::string &directory, std::string &error)
{
    char modulePath[1024];
    DWORD length = GetModuleFileNameA(NULL, modulePath, (DWORD)sizeof(modulePath));
    if (length == 0 || length >= sizeof(modulePath)) {
        error = "Could not determine the executable directory.";
        return false;
    }
    std::string fullPath(modulePath, (size_t)length);
    size_t slash = fullPath.find_last_of("\\/");
    if (slash == std::string::npos) {
        error = "Could not determine the executable directory.";
        return false;
    }
    directory = fullPath.substr(0, slash);
    if (directory.empty()) {
        directory = "\\";
    } else if (directory.size() == 2 && directory[1] == ':') {
        directory += "\\";
    }
    return true;
}

bool getHarnessFilePath(const std::string &overridePath, const char *defaultName,
                        std::string &path, std::string &error)
{
    if (!overridePath.empty()) {
        path = overridePath;
        return true;
    }
    std::string directory;
    if (!getExecutableDirectory(directory, error)) {
        return false;
    }
    path = directory;
    if (path.empty() || (path[path.size() - 1] != '\\' && path[path.size() - 1] != '/')) {
        path += "\\";
    }
    path += defaultName;
    return true;
}

bool resolveWorkspaceDirectory(const std::string &workspace, std::string &root,
                               std::string &error)
{
    if (workspace.find('\r') != std::string::npos || workspace.find('\n') != std::string::npos) {
        error = "Invalid workspace.";
        return false;
    }
    if (workspace.empty()) {
        char currentDirectory[1024];
        DWORD length = GetCurrentDirectoryA((DWORD)sizeof(currentDirectory), currentDirectory);
        if (length == 0 || length >= sizeof(currentDirectory)) {
            error = "Could not determine the current directory.";
            return false;
        }
        root.assign(currentDirectory, (size_t)length);
    } else {
        char fullPath[1024];
        DWORD length = GetFullPathNameA(workspace.c_str(), (DWORD)sizeof(fullPath), fullPath, NULL);
        if (length == 0 || length >= sizeof(fullPath)) {
            error = "Could not resolve the workspace directory.";
            return false;
        }
        root.assign(fullPath, (size_t)length);
    }
    DWORD attributes = GetFileAttributesA(root.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        error = "Workspace directory does not exist.";
        return false;
    }
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        error = "Workspace path is not a directory.";
        return false;
    }
    return true;
}

bool harnessUtf8ToWide(const std::string &text, std::vector<WCHAR> &wide)
{
    wide.clear();
    size_t position = 0;
    while (position < text.size()) {
        unsigned char first = (unsigned char)text[position++];
        unsigned long codePoint = 0;
        int extra = 0;
        if (first < 0x80) {
            codePoint = first;
        } else if ((first & 0xE0) == 0xC0) {
            codePoint = first & 0x1F;
            extra = 1;
        } else if ((first & 0xF0) == 0xE0) {
            codePoint = first & 0x0F;
            extra = 2;
        } else if ((first & 0xF8) == 0xF0) {
            codePoint = first & 0x07;
            extra = 3;
        } else {
            return false;
        }
        if (position + (size_t)extra > text.size()) {
            return false;
        }
        for (int i = 0; i < extra; ++i) {
            unsigned char next = (unsigned char)text[position++];
            if ((next & 0xC0) != 0x80) {
                return false;
            }
            codePoint = (codePoint << 6) | (next & 0x3F);
        }
        if ((extra == 1 && codePoint < 0x80) || (extra == 2 && codePoint < 0x800) ||
            (extra == 3 && codePoint < 0x10000) || (codePoint >= 0xD800 && codePoint <= 0xDFFF) ||
            codePoint > 0x10FFFF) {
            return false;
        }
        if (codePoint <= 0xFFFF) {
            wide.push_back((WCHAR)codePoint);
        } else {
            codePoint -= 0x10000;
            wide.push_back((WCHAR)(0xD800 + (codePoint >> 10)));
            wide.push_back((WCHAR)(0xDC00 + (codePoint & 0x3FF)));
        }
    }
    return true;
}

static void replaceConsolePunctuation(std::vector<WCHAR> &wide, UINT codePage)
{
    if (codePage == 1252) {
        return;
    }
    std::vector<WCHAR> result;
    for (size_t i = 0; i < wide.size(); ++i) {
        WCHAR c = wide[i];
        if (c == 0x2018 || c == 0x2019) {
            result.push_back('\'');
        } else if (c == 0x201C || c == 0x201D) {
            result.push_back('"');
        } else if (c == 0x2013 || c == 0x2014) {
            result.push_back('-');
        } else if (c == 0x2026) {
            result.push_back('.');
            result.push_back('.');
            result.push_back('.');
        } else {
            result.push_back(c);
        }
    }
    wide = result;
}

#ifndef HARNESS_GUI
static void initializeConsole()
{
    initializeConsoleColors();
    if (GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) != FILE_TYPE_CHAR) {
        outputCodePage = CP_UTF8;
        return;
    }
    originalConsoleCodePage = GetConsoleOutputCP();
    if (SetConsoleOutputCP(CP_UTF8)) {
        outputCodePage = CP_UTF8;
        consoleCodePageChanged = true;
        return;
    }
    if (SetConsoleOutputCP(1252)) {
        outputCodePage = 1252;
        consoleCodePageChanged = true;
        return;
    }
    outputCodePage = originalConsoleCodePage;
}

static void restoreConsole()
{
    restoreConsoleColors();
    if (consoleCodePageChanged) {
        SetConsoleOutputCP(originalConsoleCodePage);
        consoleCodePageChanged = false;
    }
}
#endif

static void writeConsoleText(FILE *out, const std::string &text)
{
    if (text.empty()) {
        return;
    }
    DWORD handle = out == stderr ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE;
    if ((out != stdout && out != stderr) || GetFileType(GetStdHandle(handle)) != FILE_TYPE_CHAR ||
        outputCodePage == CP_UTF8) {
        fwrite(text.data(), 1, text.size(), out);
        return;
    }
    std::vector<WCHAR> wide;
    if (!harnessUtf8ToWide(text, wide) || wide.empty() || wide.size() > 0x7FFFFFFF) {
        fwrite(text.data(), 1, text.size(), out);
        return;
    }
    replaceConsolePunctuation(wide, outputCodePage);
    int wideLength = (int)wide.size();
    int convertedLength = WideCharToMultiByte(outputCodePage, 0, &wide[0], wideLength, NULL, 0, NULL, NULL);
    if (convertedLength <= 0) {
        fwrite(text.data(), 1, text.size(), out);
        return;
    }
    std::vector<char> converted((size_t)convertedLength);
    if (WideCharToMultiByte(outputCodePage, 0, &wide[0], wideLength, &converted[0], convertedLength, NULL, NULL) <= 0) {
        fwrite(text.data(), 1, text.size(), out);
        return;
    }
    fwrite(&converted[0], 1, (size_t)convertedLength, out);
}

static void printColoredText(FILE *out, ConsoleColor color, const std::string &text)
{
    setConsoleColor(out, color);
    writeConsoleText(out, text);
    resetConsoleColor(out);
}

static void printError(const std::string &error)
{
    printColoredText(stderr, CONSOLE_COLOR_ERROR, error);
    fputc('\n', stderr);
    fflush(stderr);
}

static void emitHarnessOutput(const std::string &text, int kind)
{
    if (harnessOutputCallback != NULL) {
        harnessOutputCallback(text, kind, harnessOutputContext);
        return;
    }
    if (kind == HARNESS_OUTPUT_STDERR) {
        writeConsoleText(stderr, text);
        fflush(stderr);
        return;
    }
    if (kind == HARNESS_OUTPUT_ERROR) {
        printError(text);
        return;
    }
    if (kind == HARNESS_OUTPUT_PROMPT) {
        printColoredText(stdout, CONSOLE_COLOR_PROMPT, text);
        fflush(stdout);
        return;
    }
    if (kind == HARNESS_OUTPUT_TOOL) {
        printColoredText(stdout, CONSOLE_COLOR_TOOL, text);
        fflush(stdout);
        return;
    }
    writeConsoleText(stdout, text);
    fflush(stdout);
}

static std::string jsonEscape(const std::string &value)
{
    std::string result;
    char temp[7];
    for (size_t i = 0; i < value.size(); ++i) {
        unsigned char c = (unsigned char)value[i];
        switch (c) {
        case '"':
            result += "\\\"";
            break;
        case '\\':
            result += "\\\\";
            break;
        case '\b':
            result += "\\b";
            break;
        case '\f':
            result += "\\f";
            break;
        case '\n':
            result += "\\n";
            break;
        case '\r':
            result += "\\r";
            break;
        case '\t':
            result += "\\t";
            break;
        default:
            if (c < 0x20) {
                sprintf(temp, "\\u%04x", (unsigned int)c);
                result += temp;
            } else {
                result += (char)c;
            }
            break;
        }
    }
    return result;
}

static bool sendAll(SOCKET socketHandle, const std::string &data, int &errorCode)
{
    size_t offset = 0;
    while (offset < data.size()) {
        size_t remaining = data.size() - offset;
        int chunk = (int)(remaining > 1024 * 1024 ? (size_t)(1024 * 1024) : remaining);
        int sent = send(socketHandle, data.data() + offset, chunk, 0);
        if (sent == SOCKET_ERROR || sent == 0) {
            errorCode = sent == SOCKET_ERROR ? WSAGetLastError() : 0;
            return false;
        }
        offset += (size_t)sent;
    }
    return true;
}

static bool receiveAll(SOCKET socketHandle, std::string &response, int &errorCode)
{
    char buffer[16384];
    for (;;) {
        int received = recv(socketHandle, buffer, (int)sizeof(buffer), 0);
        if (received == SOCKET_ERROR) {
            errorCode = WSAGetLastError();
            return false;
        }
        if (received == 0) {
            return true;
        }
        response.append(buffer, (size_t)received);
    }
}

static bool decodeChunked(const std::string &body, std::string &decoded)
{
    size_t position = 0;
    while (position < body.size()) {
        size_t lineEnd = body.find("\r\n", position);
        if (lineEnd == std::string::npos) {
            return false;
        }
        std::string sizeText = body.substr(position, lineEnd - position);
        size_t extension = sizeText.find(';');
        if (extension != std::string::npos) {
            sizeText.erase(extension);
        }
        char *end = NULL;
        unsigned long chunkSize = strtoul(sizeText.c_str(), &end, 16);
        if (end == sizeText.c_str()) {
            return false;
        }
        position = lineEnd + 2;
        if (chunkSize == 0) {
            return true;
        }
        if (chunkSize > (unsigned long)(body.size() - position)) {
            return false;
        }
        decoded.append(body, position, (size_t)chunkSize);
        position += (size_t)chunkSize;
        if (position + 2 > body.size() || body.compare(position, 2, "\r\n") != 0) {
            return false;
        }
        position += 2;
    }
    return false;
}

static bool parseResponse(const std::string &response, std::string &body, int &status, std::string &error)
{
    size_t headerEnd = response.find("\r\n\r\n");
    if (headerEnd == std::string::npos) {
        error = "Response did not contain complete HTTP headers.";
        return false;
    }
    std::string headers = response.substr(0, headerEnd);
    size_t lineEnd = headers.find("\r\n");
    std::string statusLine = headers.substr(0, lineEnd);
    size_t firstSpace = statusLine.find(' ');
    if (firstSpace == std::string::npos) {
        error = "Response had an invalid HTTP status line.";
        return false;
    }
    status = atoi(statusLine.c_str() + firstSpace + 1);
    if (status <= 0) {
        error = "Response had an invalid HTTP status code.";
        return false;
    }
    bool chunked = false;
    size_t position = lineEnd == std::string::npos ? headers.size() : lineEnd + 2;
    while (position < headers.size()) {
        lineEnd = headers.find("\r\n", position);
        if (lineEnd == std::string::npos) {
            lineEnd = headers.size();
        }
        std::string line = headers.substr(position, lineEnd - position);
        size_t colon = line.find(':');
        if (colon != std::string::npos) {
            std::string name = lowerCopy(trimCopy(line.substr(0, colon)));
            std::string value = lowerCopy(trimCopy(line.substr(colon + 1)));
            if (name == "transfer-encoding" && value.find("chunked") != std::string::npos) {
                chunked = true;
            }
        }
        if (lineEnd == headers.size()) {
            break;
        }
        position = lineEnd + 2;
    }
    body = response.substr(headerEnd + 4);
    if (chunked) {
        std::string decoded;
        if (!decodeChunked(body, decoded)) {
            error = "Response contained invalid chunked encoding.";
            return false;
        }
        body = decoded;
    }
    return true;
}

#ifndef HARNESS_GUI
static bool containsLineBreak(const std::string &value)
{
    return value.find('\r') != std::string::npos || value.find('\n') != std::string::npos;
}
#endif

static bool isProtectedToolName(const std::string &name)
{
    std::string base = lowerCopy(name);
    while (!base.empty() && (base[base.size() - 1] == ' ' || base[base.size() - 1] == '.')) {
        base.erase(base.size() - 1);
    }
    // Keep leftover legacy credentials protected even though config.txt is no longer read.
    return base == "config.xml" || base == "config.txt" || base == "agents.md";
}

static bool normalizeToolPath(const std::string &input, std::string &normalized, std::string &error)
{
    if (input.empty()) {
        error = "Path is required.";
        return false;
    }
    if (input[0] == '/' || input[0] == '\\' || input.find(':') != std::string::npos) {
        error = "Use a relative path inside the workspace directory.";
        return false;
    }
    std::string separated = input;
    for (size_t i = 0; i < separated.size(); ++i) {
        if (separated[i] == '/') {
            separated[i] = '\\';
        }
    }
    std::vector<std::string> segments;
    size_t segmentStart = 0;
    while (segmentStart <= separated.size()) {
        size_t slash = separated.find('\\', segmentStart);
        std::string segment = slash == std::string::npos ? separated.substr(segmentStart) :
                              separated.substr(segmentStart, slash - segmentStart);
        bool dotsAndSpaces = !segment.empty();
        for (size_t i = 0; i < segment.size(); ++i) {
            if (segment[i] != '.' && segment[i] != ' ') {
                dotsAndSpaces = false;
                break;
            }
        }
        if (dotsAndSpaces && segment != ".") {
            error = "Parent paths are not allowed.";
            return false;
        }
        if (!segment.empty() && segment != ".") {
            segments.push_back(segment);
        }
        if (slash == std::string::npos) {
            break;
        }
        segmentStart = slash + 1;
    }
    normalized.clear();
    for (size_t i = 0; i < segments.size(); ++i) {
        if (i > 0) {
            normalized += "\\";
        }
        normalized += segments[i];
    }
    if (normalized.empty()) {
        normalized = ".";
    }
    for (size_t i = 0; i < segments.size(); ++i) {
        if (isProtectedToolName(segments[i])) {
            error = "Local config files cannot be accessed by file tools.";
            return false;
        }
    }
    return true;
}

static bool resolveToolPathWithRelative(const std::string &input, const std::string &workspaceRoot,
                                        std::string &fullPath, std::string &relativePath, std::string &error)
{
    std::string normalized;
    if (!normalizeToolPath(input, normalized, error)) {
        return false;
    }
    relativePath = normalized;
    if (workspaceRoot.empty()) {
        error = "Workspace directory is not set.";
        return false;
    }
    fullPath = workspaceRoot;
    if (fullPath[fullPath.size() - 1] != '\\' && fullPath[fullPath.size() - 1] != '/') {
        fullPath += "\\";
    }
    fullPath += normalized;
    return true;
}

static bool resolveToolPath(const std::string &input, const std::string &workspaceRoot,
                            std::string &fullPath, std::string &error)
{
    std::string relativePath;
    return resolveToolPathWithRelative(input, workspaceRoot, fullPath, relativePath, error);
}

static bool readToolFile(const std::string &fullPath, std::string &content, std::string &error)
{
    FILE *file = fopen(fullPath.c_str(), "rb");
    if (file == NULL) {
        error = "Could not open file.";
        return false;
    }
    char buffer[4096];
    content.clear();
    for (;;) {
        size_t count = fread(buffer, 1, sizeof(buffer), file);
        if (count > 0) {
            if (content.size() + count > 4 * 1024 * 1024) {
                error = "File is too large.";
                fclose(file);
                return false;
            }
            content.append(buffer, count);
        }
        if (count < sizeof(buffer)) {
            if (ferror(file)) {
                error = "Could not read file.";
                fclose(file);
                return false;
            }
            break;
        }
    }
    fclose(file);
    return true;
}

static bool writeToolFile(const std::string &fullPath, const std::string &content, std::string &error)
{
    if (content.size() > 4 * 1024 * 1024) {
        error = "File is too large.";
        return false;
    }
    std::string tempPath;
    HANDLE tempFile = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 100; ++attempt) {
        char suffix[64];
        sprintf(suffix, ".dmm-tmp-%lu-%d", (unsigned long)GetCurrentProcessId(), attempt);
        tempPath = fullPath + suffix;
        tempFile = CreateFileA(tempPath.c_str(), GENERIC_WRITE, 0, NULL, CREATE_NEW,
                               FILE_ATTRIBUTE_NORMAL, NULL);
        if (tempFile != INVALID_HANDLE_VALUE) {
            break;
        }
        if (GetLastError() != ERROR_ALREADY_EXISTS) {
            error = "Could not create a temporary file.";
            return false;
        }
    }
    if (tempFile == INVALID_HANDLE_VALUE) {
        error = "Could not create a temporary file.";
        return false;
    }
    bool writeSucceeded = true;
    if (!content.empty()) {
        DWORD written = 0;
        if (!WriteFile(tempFile, content.data(), (DWORD)content.size(), &written, NULL) ||
            written != content.size()) {
            writeSucceeded = false;
        }
    }
    if (!CloseHandle(tempFile)) {
        writeSucceeded = false;
    }
    if (!writeSucceeded) {
        DeleteFileA(tempPath.c_str());
        error = "Could not write file.";
        return false;
    }
    DWORD attributes = GetFileAttributesA(fullPath.c_str());
    bool replaceSucceeded;
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        replaceSucceeded = MoveFileA(tempPath.c_str(), fullPath.c_str()) != 0;
    } else {
        replaceSucceeded = CopyFileA(tempPath.c_str(), fullPath.c_str(), FALSE) != 0;
    }
    if (!replaceSucceeded) {
        DWORD replaceError = GetLastError();
        DeleteFileA(tempPath.c_str());
        char errorBuffer[96];
        sprintf(errorBuffer, "Could not replace file (Win32 error %lu).", (unsigned long)replaceError);
        error = errorBuffer;
        return false;
    }
    if (attributes != INVALID_FILE_ATTRIBUTES) {
        DeleteFileA(tempPath.c_str());
    }
    return true;
}

static std::string normalizeLineBreaks(const std::string &input)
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

static bool toolFileExists(const std::string &fullPath)
{
    return GetFileAttributesA(fullPath.c_str()) != INVALID_FILE_ATTRIBUTES;
}

static bool editToolFile(const std::string &fullPath, const std::string &oldString,
                         const std::string &newString, bool dryRun, std::string &error)
{
    std::string content;
    if (!readToolFile(fullPath, content, error)) {
        return false;
    }
    std::string normalizedOld = normalizeLineBreaks(oldString);
    std::string normalizedNew = normalizeLineBreaks(newString);
    content = normalizeLineBreaks(content);
    if (content.empty()) {
        if (!normalizedOld.empty()) {
            error = "old_string was not found in the empty file.";
            return false;
        }
        if (normalizedNew.size() > 4 * 1024 * 1024) {
            error = "File is too large.";
            return false;
        }
        if (dryRun) {
            return true;
        }
        return writeToolFile(fullPath, normalizedNew, error);
    }
    if (normalizedOld.empty()) {
        error = "old_string cannot be empty unless the file is empty.";
        return false;
    }
    size_t first = content.find(normalizedOld);
    if (first == std::string::npos) {
        error = "old_string was not found.";
        return false;
    }
    if (content.find(normalizedOld, first + normalizedOld.size()) != std::string::npos) {
        error = "old_string occurs more than once; make it more specific.";
        return false;
    }
    content.replace(first, normalizedOld.size(), normalizedNew);
    if (content.size() > 4 * 1024 * 1024) {
        error = "File is too large.";
        return false;
    }
    if (dryRun) {
        return true;
    }
    return writeToolFile(fullPath, content, error);
}

static bool createToolFile(const std::string &fullPath, const std::string &content, bool dryRun,
                           std::string &error)
{
    if (toolFileExists(fullPath)) {
        error = "File already exists; use edit_file.";
        return false;
    }
    std::string normalizedContent = normalizeLineBreaks(content);
    if (normalizedContent.size() > 4 * 1024 * 1024) {
        error = "File is too large.";
        return false;
    }
    if (dryRun) {
        return true;
    }
    return writeToolFile(fullPath, normalizedContent, error);
}

static bool deleteToolFile(const std::string &fullPath, bool dryRun, std::string &error)
{
    DWORD attributes = GetFileAttributesA(fullPath.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        error = "File does not exist.";
        return false;
    }
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        error = "Path is not a file.";
        return false;
    }
    if (dryRun) {
        return true;
    }
    if (!DeleteFileA(fullPath.c_str())) {
        error = "Could not delete file.";
        return false;
    }
    return true;
}

static bool deleteDirectoryTool(const std::string &fullPath, bool dryRun, std::string &error)
{
    DWORD attributes = GetFileAttributesA(fullPath.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        error = "Directory does not exist.";
        return false;
    }
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        error = "Path is not a directory.";
        return false;
    }
    if (dryRun) {
        return true;
    }
    if (!RemoveDirectoryA(fullPath.c_str())) {
        error = "Could not delete directory.";
        return false;
    }
    return true;
}

static bool moveToolFile(const std::string &sourcePath, const std::string &destinationPath,
                         bool dryRun, std::string &error)
{
    DWORD sourceAttributes = GetFileAttributesA(sourcePath.c_str());
    if (sourceAttributes == INVALID_FILE_ATTRIBUTES) {
        error = "Source file does not exist.";
        return false;
    }
    if ((sourceAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        error = "Source path is not a file.";
        return false;
    }
    if (toolFileExists(destinationPath)) {
        error = "Destination already exists.";
        return false;
    }
    if (dryRun) {
        return true;
    }
    if (!MoveFileA(sourcePath.c_str(), destinationPath.c_str())) {
        error = "Could not move or rename file.";
        return false;
    }
    return true;
}

static std::string joinToolPath(const std::string &base, const std::string &name)
{
    if (base.empty() || base == ".") {
        return name;
    }
    if (base[base.size() - 1] == '\\' || base[base.size() - 1] == '/') {
        return base + name;
    }
    return base + "\\" + name;
}

static std::string formatFileSize(DWORD low, DWORD high)
{
    double size = (double)high * 4294967296.0 + (double)low;
    char number[64];
    sprintf(number, "%.0f", size);
    return std::string(number);
}

struct ToolDirectoryEntry
{
    std::string name;
    bool directory;
    DWORD sizeLow;
    DWORD sizeHigh;
};

static bool toolDirectoryEntryLess(const ToolDirectoryEntry &left, const ToolDirectoryEntry &right)
{
    return lowerCopy(left.name) < lowerCopy(right.name);
}

static bool isReparseToolEntry(DWORD attributes)
{
#ifdef FILE_ATTRIBUTE_REPARSE_POINT
    return (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    (void)attributes;
    return false;
#endif
}

static bool listDirectoryTool(const std::string &fullPath, std::string &result, std::string &error)
{
    DWORD attributes = GetFileAttributesA(fullPath.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        error = "Directory does not exist.";
        return false;
    }
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        error = "Path is not a directory.";
        return false;
    }
    std::string pattern = joinToolPath(fullPath, "*");
    WIN32_FIND_DATAA data;
    HANDLE findHandle = FindFirstFileA(pattern.c_str(), &data);
    if (findHandle == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND) {
            result = "(empty directory)";
            return true;
        }
        error = "Could not list directory.";
        return false;
    }
    std::vector<ToolDirectoryEntry> entries;
    bool truncated = false;
    DWORD findError = ERROR_NO_MORE_FILES;
    for (;;) {
        std::string name = data.cFileName;
        if (name != "." && name != "..") {
            if (entries.size() >= 200) {
                truncated = true;
                break;
            }
            ToolDirectoryEntry entry;
            entry.name = name;
            entry.directory = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            entry.sizeLow = data.nFileSizeLow;
            entry.sizeHigh = data.nFileSizeHigh;
            entries.push_back(entry);
        }
        if (!FindNextFileA(findHandle, &data)) {
            findError = GetLastError();
            break;
        }
    }
    FindClose(findHandle);
    if (!truncated && findError != ERROR_NO_MORE_FILES) {
        error = "Could not list directory.";
        return false;
    }
    std::sort(entries.begin(), entries.end(), toolDirectoryEntryLess);
    result.clear();
    for (size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].directory) {
            result += "D ";
            result += entries[i].name;
            result += "\\\n";
        } else {
            result += "F ";
            result += entries[i].name;
            result += " (";
            result += formatFileSize(entries[i].sizeLow, entries[i].sizeHigh);
            result += " bytes)\n";
        }
    }
    if (result.empty()) {
        result = "(empty directory)";
    }
    if (truncated) {
        result += "... (showing first 200 entries)\n";
    }
    return true;
}

static bool fileInfoTool(const std::string &fullPath, std::string &result, std::string &error)
{
    DWORD attributes = GetFileAttributesA(fullPath.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        error = "Path does not exist.";
        return false;
    }
    bool directory = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    result = directory ? "Type: directory\n" : "Type: file\n";
    if (!directory) {
        WIN32_FIND_DATAA data;
        HANDLE findHandle = FindFirstFileA(fullPath.c_str(), &data);
        if (findHandle != INVALID_HANDLE_VALUE) {
            result += "Size: ";
            result += formatFileSize(data.nFileSizeLow, data.nFileSizeHigh);
            result += " bytes\n";
            FindClose(findHandle);
        } else {
            result += "Size: unknown\n";
        }
    }
    result += "Read-only: ";
    result += (attributes & FILE_ATTRIBUTE_READONLY) != 0 ? "yes\n" : "no\n";
    result += "Hidden: ";
    result += (attributes & FILE_ATTRIBUTE_HIDDEN) != 0 ? "yes\n" : "no\n";
    result += "System: ";
    result += (attributes & FILE_ATTRIBUTE_SYSTEM) != 0 ? "yes\n" : "no\n";
    return true;
}

static bool searchFilesRecursive(const std::string &fullDirectory, const std::string &relativeDirectory,
                                 const std::string &query, int depth, size_t &visited,
                                 std::vector<std::string> &matches, bool &truncated,
                                 std::string &error)
{
    if (matches.size() >= 100 || visited >= 1000 || depth > 32) {
        truncated = true;
        return true;
    }
    ++visited;
    std::string pattern = joinToolPath(fullDirectory, "*");
    WIN32_FIND_DATAA data;
    HANDLE findHandle = FindFirstFileA(pattern.c_str(), &data);
    if (findHandle == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND) {
            return true;
        }
        error = "Could not search directory.";
        return false;
    }
    DWORD findError = ERROR_NO_MORE_FILES;
    for (;;) {
        std::string name = data.cFileName;
        if (name != "." && name != ".." && !isProtectedToolName(name) &&
            lowerCopy(name) != ".git") {
            std::string fullChild = joinToolPath(fullDirectory, name);
            std::string relativeChild = joinToolPath(relativeDirectory, name);
            if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                if (!isReparseToolEntry(data.dwFileAttributes) &&
                    !searchFilesRecursive(fullChild, relativeChild, query, depth + 1, visited,
                                          matches, truncated, error)) {
                    FindClose(findHandle);
                    return false;
                }
            } else if (lowerCopy(name).find(query) != std::string::npos) {
                matches.push_back(relativeChild);
                if (matches.size() >= 100) {
                    truncated = true;
                    FindClose(findHandle);
                    return true;
                }
            }
        }
        if (matches.size() >= 100 || visited >= 1000 || depth > 32) {
            truncated = true;
            FindClose(findHandle);
            return true;
        }
        if (!FindNextFileA(findHandle, &data)) {
            findError = GetLastError();
            break;
        }
    }
    FindClose(findHandle);
    if (findError != ERROR_NO_MORE_FILES) {
        error = "Could not search directory.";
        return false;
    }
    return true;
}

static bool contentSearchPathBlocked(const std::string &path);

static bool searchFilesTool(const std::string &fullPath, const std::string &relativePath,
                            const std::string &query, std::string &result, std::string &error)
{
    DWORD attributes = GetFileAttributesA(fullPath.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        error = "Directory does not exist.";
        return false;
    }
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        error = "Path is not a directory.";
        return false;
    }
    if (query.empty()) {
        error = "Search query is required.";
        return false;
    }
    if (contentSearchPathBlocked(relativePath)) {
        error = "Protected or .git paths are not allowed.";
        return false;
    }
    std::vector<std::string> matches;
    bool truncated = false;
    size_t visited = 0;
    std::string lowercaseQuery = lowerCopy(query);
    if (!searchFilesRecursive(fullPath, relativePath, lowercaseQuery, 0, visited, matches,
                              truncated, error)) {
        return false;
    }
    std::sort(matches.begin(), matches.end());
    result.clear();
    for (size_t i = 0; i < matches.size(); ++i) {
        result += matches[i];
        result += "\n";
    }
    if (result.empty()) {
        result = "(no matching files)";
    }
    if (truncated) {
        result += "... (search limit reached)\n";
    }
    return true;
}

static char asciiLowerChar(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return (char)(c - 'A' + 'a');
    }
    return c;
}

static std::string asciiLowerCopy(const std::string &value)
{
    std::string result = value;
    for (size_t i = 0; i < result.size(); ++i) {
        result[i] = asciiLowerChar(result[i]);
    }
    return result;
}

struct ContentSearchMatch
{
    std::string path;
    size_t line;
    std::string snippet;
};

struct ContentSearchContext
{
    std::string query;
    size_t visited;
    size_t skipped;
    bool truncated;
    std::vector<ContentSearchMatch> matches;

    ContentSearchContext() : visited(0), skipped(0), truncated(false)
    {
    }
};

static bool contentSearchStopped(const ContentSearchContext &context, int depth)
{
    return context.truncated || context.visited >= 1000 || depth > 32;
}

static std::string contentSearchSnippet(const std::string &line)
{
    std::string result = line;
    for (size_t i = 0; i < result.size(); ++i) {
        unsigned char c = (unsigned char)result[i];
        if (c < 32 || c == 127) {
            result[i] = ' ';
        }
    }
    if (result.size() > 200) {
        result = result.substr(0, 197) + "...";
    }
    return result;
}

static void contentSearchAddMatch(ContentSearchContext &context, const std::string &path,
                                  size_t lineNumber, const std::string &line)
{
    if (context.matches.size() >= 100) {
        context.truncated = true;
        return;
    }
    ContentSearchMatch match;
    match.path = path;
    match.line = lineNumber;
    match.snippet = contentSearchSnippet(line);
    context.matches.push_back(match);
    if (context.matches.size() >= 100) {
        context.truncated = true;
    }
}

static bool contentSearchFile(const std::string &fullPath, const std::string &relativePath,
                              ContentSearchContext &context, bool required,
                              std::string &error)
{
    std::string content;
    std::string readError;
    if (!readToolFile(fullPath, content, readError)) {
        if (required) {
            error = readError;
            return false;
        }
        ++context.skipped;
        return true;
    }
    if (content.find('\0') != std::string::npos) {
        return true;
    }

    size_t lineStart = 0;
    size_t lineNumber = 1;
    while (lineStart < content.size()) {
        size_t lineEnd = lineStart;
        while (lineEnd < content.size() && content[lineEnd] != '\r' && content[lineEnd] != '\n') {
            ++lineEnd;
        }
        std::string line = content.substr(lineStart, lineEnd - lineStart);
        if (asciiLowerCopy(line).find(context.query) != std::string::npos) {
            contentSearchAddMatch(context, relativePath, lineNumber, line);
            if (context.truncated) {
                return true;
            }
        }
        if (lineEnd >= content.size()) {
            break;
        }
        if (content[lineEnd] == '\r' && lineEnd + 1 < content.size() &&
            content[lineEnd + 1] == '\n') {
            lineEnd += 2;
        } else {
            ++lineEnd;
        }
        lineStart = lineEnd;
        ++lineNumber;
    }
    return true;
}

static bool contentSearchRecursive(const std::string &fullDirectory,
                                   const std::string &relativeDirectory, int depth,
                                   ContentSearchContext &context, std::string &error)
{
    if (contentSearchStopped(context, depth)) {
        context.truncated = true;
        return true;
    }
    std::string pattern = joinToolPath(fullDirectory, "*");
    WIN32_FIND_DATAA data;
    HANDLE findHandle = FindFirstFileA(pattern.c_str(), &data);
    if (findHandle == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND) {
            return true;
        }
        if (depth > 0) {
            ++context.skipped;
            return true;
        }
        error = "Could not search directory.";
        return false;
    }

    DWORD findError = ERROR_NO_MORE_FILES;
    for (;;) {
        std::string name = data.cFileName;
        if (name != "." && name != "..") {
            if (contentSearchStopped(context, depth)) {
                context.truncated = true;
                break;
            }
            ++context.visited;
            if (!isProtectedToolName(name) && lowerCopy(name) != ".git") {
                std::string fullChild = joinToolPath(fullDirectory, name);
                std::string relativeChild = joinToolPath(relativeDirectory, name);
                bool directory = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                if (directory) {
                    if (!isReparseToolEntry(data.dwFileAttributes) &&
                        !contentSearchRecursive(fullChild, relativeChild, depth + 1,
                                                context, error)) {
                        FindClose(findHandle);
                        return false;
                    }
                } else if (!isReparseToolEntry(data.dwFileAttributes) &&
                           !contentSearchFile(fullChild, relativeChild, context, false, error)) {
                    FindClose(findHandle);
                    return false;
                }
            }
        }
        if (contentSearchStopped(context, depth)) {
            context.truncated = true;
            break;
        }
        if (!FindNextFileA(findHandle, &data)) {
            findError = GetLastError();
            break;
        }
    }
    FindClose(findHandle);
    if (findError != ERROR_NO_MORE_FILES && !context.truncated) {
        if (depth > 0) {
            ++context.skipped;
            return true;
        }
        error = "Could not search directory.";
        return false;
    }
    return true;
}

static bool contentSearchMatchLess(const ContentSearchMatch &left,
                                   const ContentSearchMatch &right)
{
    if (left.path != right.path) {
        return left.path < right.path;
    }
    return left.line < right.line;
}

static std::string formatContentSearchResult(ContentSearchContext &context)
{
    std::sort(context.matches.begin(), context.matches.end(), contentSearchMatchLess);
    const size_t resultLimit = 64 * 1024;
    const size_t notesReserve = 128;
    std::string result;
    for (size_t i = 0; i < context.matches.size(); ++i) {
        char number[32];
        sprintf(number, "%lu", (unsigned long)context.matches[i].line);
        std::string entry = context.matches[i].path + ":" + number + ": " +
                            context.matches[i].snippet + "\n";
        if (result.size() + entry.size() > resultLimit - notesReserve) {
            context.truncated = true;
            break;
        }
        result += entry;
    }
    if (context.matches.empty()) {
        result = "(no matches)\n";
    }
    if (context.skipped > 0) {
        result += "(some files were skipped)\n";
    }
    if (context.truncated) {
        result += "(truncated)\n";
    }
    return result;
}

static bool contentSearchPathBlocked(const std::string &path)
{
    std::string separated = path;
    for (size_t i = 0; i < separated.size(); ++i) {
        if (separated[i] == '/') {
            separated[i] = '\\';
        }
    }
    size_t start = 0;
    while (start <= separated.size()) {
        size_t slash = separated.find('\\', start);
        std::string segment = slash == std::string::npos ? separated.substr(start) :
                              separated.substr(start, slash - start);
        if (isProtectedToolName(segment) || asciiLowerCopy(segment) == ".git") {
            return true;
        }
        if (slash == std::string::npos) {
            break;
        }
        start = slash + 1;
    }
    return false;
}

static bool searchContentTool(const std::string &fullPath, const std::string &relativePath,
                              const std::string &query, std::string &result,
                              std::string &error)
{
    if (query.empty()) {
        error = "Search query is required.";
        return false;
    }
    if (query.size() > 256) {
        error = "Search query is too long (maximum 256 bytes).";
        return false;
    }
    for (size_t i = 0; i < query.size(); ++i) {
        unsigned char c = (unsigned char)query[i];
        if (c < 32 || c == 127) {
            error = "Search query cannot contain control characters.";
            return false;
        }
    }
    if (contentSearchPathBlocked(relativePath)) {
        error = "Protected or .git paths are not allowed.";
        return false;
    }

    DWORD attributes = GetFileAttributesA(fullPath.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        error = "Path does not exist.";
        return false;
    }
    if (isReparseToolEntry(attributes)) {
        error = "Reparse points are not allowed.";
        return false;
    }

    ContentSearchContext context;
    context.query = asciiLowerCopy(query);
    context.visited = 1;
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        if (!contentSearchRecursive(fullPath, relativePath, 0, context, error)) {
            return false;
        }
    } else if (!contentSearchFile(fullPath, relativePath, context, true, error)) {
        return false;
    }
    result = formatContentSearchResult(context);
    return true;
}

static bool copyToolFile(const std::string &sourcePath, const std::string &destinationPath,
                         bool dryRun, std::string &error)
{
    DWORD sourceAttributes = GetFileAttributesA(sourcePath.c_str());
    if (sourceAttributes == INVALID_FILE_ATTRIBUTES) {
        error = "Source file does not exist.";
        return false;
    }
    if ((sourceAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        error = "Source path is not a file.";
        return false;
    }
    if (toolFileExists(destinationPath)) {
        error = "Destination already exists.";
        return false;
    }
    if (dryRun) {
        return true;
    }
    if (!CopyFileA(sourcePath.c_str(), destinationPath.c_str(), TRUE)) {
        error = "Could not copy file.";
        return false;
    }
    return true;
}

static bool createDirectoryTool(const std::string &fullPath, bool dryRun, std::string &error)
{
    DWORD attributes = GetFileAttributesA(fullPath.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES) {
        error = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? "Directory already exists." :
                "Path already exists and is not a directory.";
        return false;
    }
    std::string parent = fullPath;
    size_t slash = parent.find_last_of("\\/");
    if (slash != std::string::npos) {
        std::string parentPath = parent.substr(0, slash);
        bool driveRoot = parentPath.size() == 2 && parentPath[1] == ':';
        if (!driveRoot && parentPath != fullPath) {
            DWORD parentAttributes = GetFileAttributesA(parentPath.c_str());
            if (parentAttributes == INVALID_FILE_ATTRIBUTES) {
                if (!createDirectoryTool(parentPath, dryRun, error)) {
                    return false;
                }
            } else if ((parentAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                error = "Parent path is not a directory.";
                return false;
            }
        }
    }
    if (dryRun) {
        return true;
    }
    if (!CreateDirectoryA(fullPath.c_str(), NULL)) {
        error = "Could not create directory.";
        return false;
    }
    return true;
}

static bool getOsVersionTool(std::string &result, std::string &error)
{
    OSVERSIONINFOA info;
    memset(&info, 0, sizeof(info));
    info.dwOSVersionInfoSize = sizeof(info);
    if (!GetVersionExA(&info)) {
        error = "Could not determine OS version.";
        return false;
    }
    std::string version;
    if (info.dwPlatformId == VER_PLATFORM_WIN32_WINDOWS) {
        if (info.dwMajorVersion == 4 && info.dwMinorVersion == 0) {
            version = "Windows 95";
        } else if (info.dwMajorVersion == 4 && info.dwMinorVersion == 10) {
            version = "Windows 98";
        } else if (info.dwMajorVersion == 4 && info.dwMinorVersion == 90) {
            version = "Windows Me";
        } else {
            version = "Windows 9x";
        }
    } else if (info.dwPlatformId == VER_PLATFORM_WIN32_NT) {
        char number[64];
        sprintf(number, "%lu.%lu", (unsigned long)info.dwMajorVersion, (unsigned long)info.dwMinorVersion);
        version = "Windows NT ";
        version += number;
    } else {
        version = "Unknown Windows version";
    }
    char build[64];
    sprintf(build, " (build %lu)", (unsigned long)info.dwBuildNumber);
    version += build;
    version += ". Use CRLF (\\r\\n) for text file line breaks.";
    result = version;
    return true;
}

struct ToolCall
{
    std::string id;
    std::string name;
    std::string arguments;
};

static bool isMutatingToolName(const std::string &name)
{
    return name == "edit_file" || name == "create_file" || name == "delete_file" ||
           name == "move_file" || name == "copy_file" || name == "create_directory" ||
           name == "delete_directory";
}

static bool isApprovalRequiredToolName(const std::string &name)
{
    return name == "edit_file" || name == "move_file" || name == "delete_file" ||
           name == "delete_directory" || name == "run_command";
}

#ifndef HARNESS_GUI
static void printChatHelp()
{
    printColoredText(stdout, CONSOLE_COLOR_HEADING, "Commands:\n");
    printf("  /help     Show this help.\n");
    printf("  /clear    Clear conversation, screen, and current-session usage.\n");
    printf("  /history  Show the conversation history.\n");
    printf("  /compact  Compact the conversation history.\n");
    printf("  /stats    Show response, session, and total usage.\n");
    printf("  /quit     Quit the harness.\n");
    printf("Use the up and down arrow keys to recall input.\n");
    printColoredText(stdout, CONSOLE_COLOR_HEADING, "File tools: ");
    printf("list_directory, search_files, search_content, file_info, read_file, edit_file,\n");
    printf("create_file, move_file, copy_file, create_directory, delete_file, delete_directory,\n");
    printf("get_os_version, run_command (allowlisted compilers from the configuration; no shell).\n");
    printf("File tools and run_command accept dry_run=true to validate without changing files.\n");
    printf("Approval: auto_mode=false by default; destructive actions ask for confirmation.\n");
}

static bool cliApprovalCallback(const std::string &description, void *context)
{
    (void)context;
    printColoredText(stdout, CONSOLE_COLOR_PROMPT,
                     "Approval required: " + description + "\n");
    printf("Approve? [y/n] ");
    fflush(stdout);
    for (;;) {
        int c = _getch();
        if (c == 'y' || c == 'Y') {
            fputs("y\n", stdout);
            fflush(stdout);
            return true;
        }
        if (c == 'n' || c == 'N' || c == '\r' || c == '\n' ||
            c == 27 || c == 3 || c == EOF) {
            fputs("n\n", stdout);
            fflush(stdout);
            return false;
        }
    }
}

static void printConversationHistory(const std::vector<ChatMessage> &history)
{
    if (history.empty()) {
        printf("(no conversation history)\n");
        return;
    }
    for (size_t i = 0; i < history.size(); ++i) {
        char number[32];
        sprintf(number, "%lu", (unsigned long)(i + 1));
        ConsoleColor roleColor = CONSOLE_COLOR_HEADING;
        if (history[i].role == "user") {
            roleColor = CONSOLE_COLOR_PROMPT;
        } else if (history[i].role == "tool") {
            roleColor = CONSOLE_COLOR_TOOL;
        }
        setConsoleColor(stdout, roleColor);
        printf("[%s] %s: ", number, history[i].role.c_str());
        resetConsoleColor(stdout);
        if (!history[i].rawJson.empty()) {
            writeConsoleText(stdout, history[i].rawJson);
        } else {
            writeConsoleText(stdout, history[i].content);
        }
        fputc('\n', stdout);
    }
}

static void printTokenStats(const TokenUsage &lastUsage, const TokenUsage &sessionUsage,
                            const TokenUsage &totalUsage)
{
    if (lastUsage.present) {
        printf("Last response: prompt=%lu completion=%lu total=%lu tokens\n",
               (unsigned long)lastUsage.promptTokens, (unsigned long)lastUsage.completionTokens,
               (unsigned long)lastUsage.totalTokens);
    } else {
        printf("Last response: token usage unavailable.\n");
    }
    if (sessionUsage.present) {
        printf("Current session: prompt=%lu completion=%lu total=%lu tokens\n",
               (unsigned long)sessionUsage.promptTokens, (unsigned long)sessionUsage.completionTokens,
               (unsigned long)sessionUsage.totalTokens);
    } else {
        printf("Current session: no token usage recorded.\n");
    }
    if (totalUsage.present) {
        printf("Total: prompt=%lu completion=%lu total=%lu tokens\n",
               (unsigned long)totalUsage.promptTokens, (unsigned long)totalUsage.completionTokens,
               (unsigned long)totalUsage.totalTokens);
    } else {
        printf("Total: no token usage recorded.\n");
    }
}
#endif

static int hexDigitValue(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static void appendUtf8(std::string &value, unsigned long codePoint)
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

static bool parseHex4(const std::string &text, size_t &position, unsigned long &value)
{
    if (position + 4 > text.size()) {
        return false;
    }
    value = 0;
    for (int i = 0; i < 4; ++i) {
        int digit = hexDigitValue(text[position + i]);
        if (digit < 0) {
            return false;
        }
        value = (value << 4) | (unsigned long)digit;
    }
    position += 4;
    return true;
}

static bool parseJsonString(const std::string &text, size_t &position, std::string &value)
{
    value.clear();
    if (position >= text.size() || text[position] != '"') {
        return false;
    }
    ++position;
    while (position < text.size()) {
        unsigned char c = (unsigned char)text[position++];
        if (c == '"') {
            return true;
        }
        if (c == '\\') {
            if (position >= text.size()) {
                return false;
            }
            char escape = text[position++];
            switch (escape) {
            case '"':
                value += '"';
                break;
            case '\\':
                value += '\\';
                break;
            case '/':
                value += '/';
                break;
            case 'b':
                value += '\b';
                break;
            case 'f':
                value += '\f';
                break;
            case 'n':
                value += '\n';
                break;
            case 'r':
                value += '\r';
                break;
            case 't':
                value += '\t';
                break;
            case 'u': {
                unsigned long codePoint;
                if (!parseHex4(text, position, codePoint)) {
                    return false;
                }
                if (codePoint >= 0xD800 && codePoint <= 0xDBFF) {
                    if (position + 2 > text.size() || text[position] != '\\' || text[position + 1] != 'u') {
                        return false;
                    }
                    position += 2;
                    unsigned long low;
                    if (!parseHex4(text, position, low)) {
                        return false;
                    }
                    if (low < 0xDC00 || low > 0xDFFF) {
                        return false;
                    }
                    codePoint = 0x10000 + ((codePoint - 0xD800) << 10) + (low - 0xDC00);
                } else if (codePoint >= 0xDC00 && codePoint <= 0xDFFF) {
                    return false;
                }
                appendUtf8(value, codePoint);
                break;
            }
            default:
                return false;
            }
        } else {
            if (c < 0x20) {
                return false;
            }
            value += (char)c;
        }
    }
    return false;
}

static bool extractAssistantContent(const std::string &body, std::string &content)
{
    size_t choicesPosition = body.find("\"choices\"");
    if (choicesPosition == std::string::npos) {
        return false;
    }
    size_t messagePosition = body.find("\"message\"", choicesPosition + 9);
    if (messagePosition == std::string::npos) {
        return false;
    }
    size_t contentPosition = body.find("\"content\"", messagePosition + 9);
    if (contentPosition == std::string::npos) {
        return false;
    }
    size_t colon = body.find(':', contentPosition + 9);
    if (colon == std::string::npos) {
        return false;
    }
    size_t valuePosition = colon + 1;
    while (valuePosition < body.size() && isspace((unsigned char)body[valuePosition])) {
        ++valuePosition;
    }
    return parseJsonString(body, valuePosition, content);
}

static size_t findJsonField(const std::string &text, size_t start, size_t end, const std::string &field)
{
    if (end > text.size()) {
        end = text.size();
    }
    size_t position = start;
    while (position < end) {
        if (text[position] == '"') {
            std::string value;
            size_t next = position;
            if (!parseJsonString(text, next, value) || next > end) {
                return std::string::npos;
            }
            if (value == field) {
                size_t colon = next;
                while (colon < end && isspace((unsigned char)text[colon])) {
                    ++colon;
                }
                if (colon < end && text[colon] == ':') {
                    size_t valuePosition = colon + 1;
                    while (valuePosition < end && isspace((unsigned char)text[valuePosition])) {
                        ++valuePosition;
                    }
                    return valuePosition;
                }
            }
            position = next;
        } else {
            ++position;
        }
    }
    return std::string::npos;
}

static size_t findJsonValueEnd(const std::string &text, size_t start)
{
    while (start < text.size() && isspace((unsigned char)text[start])) {
        ++start;
    }
    if (start >= text.size()) {
        return std::string::npos;
    }
    if (text[start] == '"') {
        std::string value;
        size_t position = start;
        if (!parseJsonString(text, position, value)) {
            return std::string::npos;
        }
        return position;
    }
    if (text[start] == '{' || text[start] == '[') {
        char open = text[start];
        char close = open == '{' ? '}' : ']';
        int depth = 0;
        bool inString = false;
        bool escaped = false;
        for (size_t i = start; i < text.size(); ++i) {
            char c = text[i];
            if (inString) {
                if (escaped) {
                    escaped = false;
                } else if (c == '\\') {
                    escaped = true;
                } else if (c == '"') {
                    inString = false;
                }
                continue;
            }
            if (c == '"') {
                inString = true;
            } else if (c == open) {
                ++depth;
            } else if (c == close) {
                --depth;
                if (depth == 0) {
                    return i + 1;
                }
            }
        }
        return std::string::npos;
    }
    size_t position = start;
    while (position < text.size() && text[position] != ',' && text[position] != '}' &&
           text[position] != ']' && !isspace((unsigned char)text[position])) {
        ++position;
    }
    return position;
}

static bool extractJsonStringField(const std::string &text, const std::string &field, std::string &value)
{
    size_t valuePosition = findJsonField(text, 0, text.size(), field);
    if (valuePosition == std::string::npos) {
        return false;
    }
    size_t position = valuePosition;
    return parseJsonString(text, position, value);
}

static bool extractJsonUnsignedField(const std::string &text, const std::string &field, size_t &value)
{
    size_t position = findJsonField(text, 0, text.size(), field);
    if (position == std::string::npos) {
        return false;
    }
    size_t end = findJsonValueEnd(text, position);
    if (end == std::string::npos) {
        return false;
    }
    std::string number = text.substr(position, end - position);
    if (number.empty() || number[0] == '-') {
        return false;
    }
    char *endPointer = NULL;
    unsigned long parsed = strtoul(number.c_str(), &endPointer, 10);
    if (endPointer == number.c_str() || *endPointer != '\0') {
        return false;
    }
    value = (size_t)parsed;
    return true;
}

static bool extractTokenUsage(const std::string &body, TokenUsage &usage)
{
    TokenUsage parsed;
    if (!extractJsonUnsignedField(body, "prompt_tokens", parsed.promptTokens) ||
        !extractJsonUnsignedField(body, "completion_tokens", parsed.completionTokens) ||
        !extractJsonUnsignedField(body, "total_tokens", parsed.totalTokens)) {
        return false;
    }
    parsed.present = true;
    usage = parsed;
    return true;
}

static void recordTokenUsage(const std::string &body, TokenUsage &lastUsage,
                             TokenUsage &sessionUsage, TokenUsage &totalUsage)
{
    TokenUsage responseUsage;
    if (extractTokenUsage(body, responseUsage)) {
        lastUsage = responseUsage;
        sessionUsage.promptTokens += responseUsage.promptTokens;
        sessionUsage.completionTokens += responseUsage.completionTokens;
        sessionUsage.totalTokens += responseUsage.totalTokens;
        sessionUsage.present = true;
        totalUsage.promptTokens += responseUsage.promptTokens;
        totalUsage.completionTokens += responseUsage.completionTokens;
        totalUsage.totalTokens += responseUsage.totalTokens;
        totalUsage.present = true;
    } else {
        lastUsage = TokenUsage();
    }
}

static bool extractToolCalls(const std::string &body, std::vector<ToolCall> &calls, std::string &rawMessage)
{
    calls.clear();
    rawMessage.clear();
    size_t choicesPosition = body.find("\"choices\"");
    if (choicesPosition == std::string::npos) {
        return false;
    }
    size_t messagePosition = findJsonField(body, choicesPosition + 9, body.size(), "message");
    if (messagePosition == std::string::npos) {
        return false;
    }
    size_t messageEnd = findJsonValueEnd(body, messagePosition);
    if (messageEnd == std::string::npos) {
        return false;
    }
    rawMessage = body.substr(messagePosition, messageEnd - messagePosition);
    size_t toolCallsPosition = findJsonField(rawMessage, 0, rawMessage.size(), "tool_calls");
    if (toolCallsPosition == std::string::npos) {
        rawMessage.clear();
        return false;
    }
    if (rawMessage[toolCallsPosition] != '[') {
        return false;
    }
    size_t arrayEnd = findJsonValueEnd(rawMessage, toolCallsPosition);
    if (arrayEnd == std::string::npos) {
        return false;
    }
    size_t position = toolCallsPosition + 1;
    while (position < arrayEnd) {
        while (position < arrayEnd &&
               (isspace((unsigned char)rawMessage[position]) || rawMessage[position] == ',')) {
            ++position;
        }
        if (position >= arrayEnd || rawMessage[position] != '{') {
            break;
        }
        size_t callEnd = findJsonValueEnd(rawMessage, position);
        if (callEnd == std::string::npos || callEnd > arrayEnd) {
            return false;
        }
        std::string callText = rawMessage.substr(position, callEnd - position);
        ToolCall call;
        if (!extractJsonStringField(callText, "id", call.id)) {
            call.id.clear();
        }
        size_t functionPosition = findJsonField(callText, 0, callText.size(), "function");
        if (functionPosition == std::string::npos) {
            return false;
        }
        size_t functionEnd = findJsonValueEnd(callText, functionPosition);
        if (functionEnd == std::string::npos) {
            return false;
        }
        std::string functionText = callText.substr(functionPosition, functionEnd - functionPosition);
        if (!extractJsonStringField(functionText, "name", call.name)) {
            return false;
        }
        size_t argumentsPosition = findJsonField(functionText, 0, functionText.size(), "arguments");
        if (argumentsPosition == std::string::npos) {
            return false;
        }
        if (functionText[argumentsPosition] == '"') {
            size_t argumentEnd = argumentsPosition;
            if (!parseJsonString(functionText, argumentEnd, call.arguments)) {
                return false;
            }
        } else {
            size_t argumentEnd = findJsonValueEnd(functionText, argumentsPosition);
            if (argumentEnd == std::string::npos) {
                return false;
            }
            call.arguments = functionText.substr(argumentsPosition, argumentEnd - argumentsPosition);
        }
        calls.push_back(call);
        position = callEnd;
    }
    if (calls.empty()) {
        rawMessage.clear();
        return false;
    }
    return true;
}

static bool toolArgumentString(const std::string &arguments, const std::string &name, std::string &value)
{
    size_t position = findJsonField(arguments, 0, arguments.size(), name);
    if (position == std::string::npos) {
        return false;
    }
    return parseJsonString(arguments, position, value);
}

static bool toolOptionalStringArgument(const std::string &arguments, const std::string &name,
                                       std::string &value, bool &present, std::string &error)
{
    present = false;
    value.clear();
    size_t position = findJsonField(arguments, 0, arguments.size(), name);
    if (position == std::string::npos) {
        return true;
    }
    present = true;
    if (!parseJsonString(arguments, position, value)) {
        error = name + " must be a string.";
        return false;
    }
    return true;
}

static bool toolArgumentStringArray(const std::string &arguments, const std::string &name,
                                    std::vector<std::string> &values, std::string &error)
{
    values.clear();
    size_t position = findJsonField(arguments, 0, arguments.size(), name);
    if (position == std::string::npos) {
        return true;
    }
    size_t end = findJsonValueEnd(arguments, position);
    if (end == std::string::npos || end <= position + 1 ||
        arguments[position] != '[' || arguments[end - 1] != ']') {
        error = name + " must be an array of strings.";
        return false;
    }
    size_t cursor = position + 1;
    size_t arrayEnd = end - 1;
    bool expectValue = true;
    for (;;) {
        while (cursor < arrayEnd && isspace((unsigned char)arguments[cursor])) {
            ++cursor;
        }
        if (cursor == arrayEnd) {
            if (expectValue && !values.empty()) {
                error = name + " must be an array of strings.";
                return false;
            }
            break;
        }
        if (!expectValue) {
            if (arguments[cursor] != ',') {
                error = name + " must be an array of strings.";
                return false;
            }
            ++cursor;
            expectValue = true;
            continue;
        }
        if (arguments[cursor] != '"') {
            error = name + " must be an array of strings.";
            return false;
        }
        std::string value;
        if (!parseJsonString(arguments, cursor, value) || cursor > arrayEnd) {
            error = name + " must be an array of strings.";
            return false;
        }
        values.push_back(value);
        expectValue = false;
    }
    return true;
}

static bool toolTimeoutArgument(const std::string &arguments, int &timeoutMs, std::string &error)
{
    timeoutMs = 60000;
    size_t position = findJsonField(arguments, 0, arguments.size(), "timeout_ms");
    if (position == std::string::npos) {
        return true;
    }
    size_t end = findJsonValueEnd(arguments, position);
    if (end == std::string::npos) {
        error = "Invalid timeout_ms argument.";
        return false;
    }
    std::string value = arguments.substr(position, end - position);
    char *endPointer = NULL;
    unsigned long parsed = strtoul(value.c_str(), &endPointer, 10);
    if (endPointer == value.c_str() || *endPointer != '\0' || parsed < 1 || parsed > 300000) {
        error = "timeout_ms must be between 1 and 300000.";
        return false;
    }
    timeoutMs = (int)parsed;
    return true;
}

static bool toolDryRunArgument(const std::string &arguments, bool &dryRun, std::string &error)
{
    dryRun = false;
    size_t position = findJsonField(arguments, 0, arguments.size(), "dry_run");
    if (position == std::string::npos) {
        return true;
    }
    size_t end = findJsonValueEnd(arguments, position);
    if (end == std::string::npos) {
        error = "Invalid dry_run argument.";
        return false;
    }
    std::string value = arguments.substr(position, end - position);
    if (value == "true") {
        dryRun = true;
        return true;
    }
    if (value == "false") {
        return true;
    }
    error = "dry_run must be true or false.";
    return false;
}

static bool canonicalPathForComparison(const std::string &path, std::string &canonical)
{
    char buffer[1024];
    DWORD length = GetFullPathNameA(path.c_str(), (DWORD)sizeof(buffer), buffer, NULL);
    if (length == 0 || length >= sizeof(buffer)) {
        return false;
    }
    canonical = lowerCopy(std::string(buffer, (size_t)length));
    for (size_t i = 0; i < canonical.size(); ++i) {
        if (canonical[i] == '/') {
            canonical[i] = '\\';
        }
    }
    while (canonical.size() > 3 && canonical[canonical.size() - 1] == '\\') {
        canonical.erase(canonical.size() - 1);
    }
    return true;
}

static bool pathIsWithinDirectory(const std::string &path, const std::string &directory, bool &within)
{
    std::string fullPath;
    std::string fullDirectory;
    within = false;
    if (!canonicalPathForComparison(path, fullPath) ||
        !canonicalPathForComparison(directory, fullDirectory) || fullDirectory.empty()) {
        return false;
    }
    if (fullDirectory[fullDirectory.size() - 1] != '\\') {
        fullDirectory += "\\";
    }
    within = fullPath.size() >= fullDirectory.size() &&
             fullPath.compare(0, fullDirectory.size(), fullDirectory) == 0;
    return true;
}

static bool compilerFileExists(const std::string &path)
{
    DWORD attributes = GetFileAttributesA(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

static const CompilerToolConfig *findCompilerTool(const CompilerToolList &tools,
                                                   const std::string &id)
{
    for (size_t i = 0; i < tools.size(); ++i) {
        if (tools[i].id == id) {
            return &tools[i];
        }
    }
    return NULL;
}

static bool resolveCompilerExecutable(const std::string &toolId, const std::string &workspaceRoot,
                                      const CompilerToolList &compilerTools, std::string &resolved,
                                      std::string &error)
{
    const CompilerToolConfig *tool = findCompilerTool(compilerTools, toolId);
    if (tool == NULL || !tool->enabled) {
        error = "Unknown or disabled compiler tool '" + toolId + "'.";
        return false;
    }
    std::string fileName;
    if (!normalizeCompilerFileName(tool->executable, fileName, error) ||
        !validCompilerDirectory(tool->binDirectory)) {
        return false;
    }
    if (!tool->binDirectory.empty()) {
        char configuredPath[1024];
        DWORD configuredLength = GetFullPathNameA(tool->binDirectory.c_str(),
                                                  (DWORD)sizeof(configuredPath), configuredPath, NULL);
        if (configuredLength > 0 && configuredLength < sizeof(configuredPath)) {
            std::string directory(configuredPath, (size_t)configuredLength);
            std::string candidate = joinToolPath(directory, fileName);
            if (compilerFileExists(candidate)) {
                resolved = candidate;
                return true;
            }
        } else if (!tool->pathFallback) {
            error = "Could not resolve the configured compiler directory.";
            return false;
        }
    }
    if (!tool->pathFallback) {
        error = "Could not find " + fileName + " in the configured compiler directory.";
        return false;
    }

    char path[1024];
    DWORD length = SearchPathA(NULL, fileName.c_str(), NULL, (DWORD)sizeof(path), path, NULL);
    if (length == 0 || length >= sizeof(path)) {
        error = "Could not find " + fileName + " on PATH for compiler '" + tool->id + "'.";
        return false;
    }
    resolved.assign(path, (size_t)length);
    length = GetFullPathNameA(resolved.c_str(), (DWORD)sizeof(path), path, NULL);
    if (length == 0 || length >= sizeof(path)) {
        error = "Could not resolve the compiler path.";
        return false;
    }
    resolved.assign(path, (size_t)length);
    DWORD attributes = GetFileAttributesA(resolved.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        error = "Could not access the resolved compiler.";
        return false;
    }
    std::string currentDirectory;
    if (!resolveWorkspaceDirectory(std::string(), currentDirectory, error)) {
        return false;
    }
    bool inWorkspace = false;
    bool inCurrent = false;
    if (!pathIsWithinDirectory(resolved, workspaceRoot, inWorkspace) ||
        !pathIsWithinDirectory(resolved, currentDirectory, inCurrent)) {
        error = "Could not validate the compiler path.";
        return false;
    }
    if (inWorkspace || inCurrent) {
        error = "Compiler executables inside the workspace or current directory are not allowed.";
        return false;
    }
    return true;
}

static bool validateCommandArgument(const std::string &argument, std::string &error)
{
    for (size_t i = 0; i < argument.size(); ++i) {
        unsigned char c = (unsigned char)argument[i];
        if (c < 32 || c == 127) {
            error = "Command arguments cannot contain control characters.";
            return false;
        }
        if (c == '|' || c == '>' || c == '<' || c == '&' || c == ';') {
            error = "Shell operators are not supported in command arguments.";
            return false;
        }
    }
    return true;
}

static std::string quoteCommandLineArgument(const std::string &argument)
{
    std::string result = "\"";
    size_t backslashes = 0;
    for (size_t i = 0; i < argument.size(); ++i) {
        char c = argument[i];
        if (c == '\\') {
            ++backslashes;
            continue;
        }
        if (c == '"') {
            result.append(backslashes * 2 + 1, '\\');
            result += '"';
        } else {
            result.append(backslashes, '\\');
            result += c;
        }
        backslashes = 0;
    }
    result.append(backslashes * 2, '\\');
    result += '"';
    return result;
}

static bool buildCommandLine(const std::string &executable, const std::vector<std::string> &args,
                             std::string &commandLine, std::string &error)
{
    commandLine = quoteCommandLineArgument(executable);
    if (commandLine.size() > 16384) {
        error = "Command line is too long.";
        return false;
    }
    for (size_t i = 0; i < args.size(); ++i) {
        if (!validateCommandArgument(args[i], error)) {
            return false;
        }
        commandLine += " ";
        commandLine += quoteCommandLineArgument(args[i]);
        if (commandLine.size() > 16384) {
            error = "Command line is too long.";
            return false;
        }
    }
    return true;
}

static const size_t COMMAND_OUTPUT_LIMIT = 64 * 1024;

struct CommandResources
{
    HANDLE stdinFile;
    HANDLE stdoutFile;
    HANDLE stderrFile;
    HANDLE process;
    HANDLE thread;
    std::string stdoutPath;
    std::string stderrPath;

    CommandResources() : stdinFile(INVALID_HANDLE_VALUE), stdoutFile(INVALID_HANDLE_VALUE),
                         stderrFile(INVALID_HANDLE_VALUE), process(NULL), thread(NULL)
    {
    }

    ~CommandResources()
    {
        if (thread != NULL) {
            CloseHandle(thread);
        }
        if (process != NULL) {
            CloseHandle(process);
        }
        if (stdinFile != NULL && stdinFile != INVALID_HANDLE_VALUE) {
            CloseHandle(stdinFile);
        }
        if (stdoutFile != NULL && stdoutFile != INVALID_HANDLE_VALUE) {
            CloseHandle(stdoutFile);
        }
        if (stderrFile != NULL && stderrFile != INVALID_HANDLE_VALUE) {
            CloseHandle(stderrFile);
        }
        if (!stdoutPath.empty()) {
            DeleteFileA(stdoutPath.c_str());
        }
        if (!stderrPath.empty()) {
            DeleteFileA(stderrPath.c_str());
        }
    }
};

static bool createCommandTempFile(const char *tempDirectory, std::string &path, HANDLE &file,
                                  std::string &error)
{
    char filePath[1024];
    if (GetTempFileNameA(tempDirectory, "dmm", 0, filePath) == 0) {
        error = "Could not create compiler output file.";
        return false;
    }
    path = filePath;
    SECURITY_ATTRIBUTES security;
    memset(&security, 0, sizeof(security));
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;
    file = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, &security,
                       OPEN_EXISTING, FILE_ATTRIBUTE_TEMPORARY, NULL);
    if (file == NULL || file == INVALID_HANDLE_VALUE) {
        error = "Could not open compiler output file.";
        return false;
    }
    return true;
}

static HANDLE createCommandNullInput()
{
    SECURITY_ATTRIBUTES security;
    memset(&security, 0, sizeof(security));
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;
    return CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &security,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
}

static bool readCommandOutput(HANDLE file, std::string &output, bool &truncated, std::string &error)
{
    output.clear();
    truncated = false;
    SetLastError(NO_ERROR);
    if (SetFilePointer(file, 0, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER &&
        GetLastError() != NO_ERROR) {
        error = "Could not rewind compiler output.";
        return false;
    }
    char buffer[4096];
    for (;;) {
        if (output.size() > COMMAND_OUTPUT_LIMIT) {
            break;
        }
        size_t remaining = COMMAND_OUTPUT_LIMIT + 1 - output.size();
        DWORD chunk = remaining < sizeof(buffer) ? (DWORD)remaining : (DWORD)sizeof(buffer);
        DWORD count = 0;
        if (!ReadFile(file, buffer, chunk, &count, NULL)) {
            error = "Could not read compiler output.";
            return false;
        }
        if (count == 0) {
            break;
        }
        output.append(buffer, (size_t)count);
    }
    if (output.size() > COMMAND_OUTPUT_LIMIT) {
        output.resize(COMMAND_OUTPUT_LIMIT);
        truncated = true;
    }
    return true;
}

static std::string formatCommandResult(const std::string &commandLine, const std::string &cwd,
                                       bool timedOut, bool haveExitCode, DWORD exitCode,
                                       const std::string &stdoutText, bool stdoutTruncated,
                                       const std::string &stderrText, bool stderrTruncated)
{
    std::string result = "Command: ";
    result += commandLine;
    result += "\nWorking directory: ";
    result += cwd;
    result += "\nTimed out: ";
    result += timedOut ? "yes\n" : "no\n";
    if (haveExitCode) {
        char number[32];
        sprintf(number, "%lu", (unsigned long)exitCode);
        result += "Exit code: ";
        result += number;
        result += "\n";
    } else {
        result += "Exit code: unavailable\n";
    }
    result += "Stdout";
    if (stdoutTruncated) {
        result += " (truncated)";
    }
    result += ":\n";
    if (stdoutText.empty()) {
        result += "(empty)\n";
    } else {
        result += stdoutText;
        if (stdoutText[stdoutText.size() - 1] != '\n') {
            result += "\n";
        }
    }
    result += "Stderr";
    if (stderrTruncated) {
        result += " (truncated)";
    }
    result += ":\n";
    if (stderrText.empty()) {
        result += "(empty)\n";
    } else {
        result += stderrText;
        if (stderrText[stderrText.size() - 1] != '\n') {
            result += "\n";
        }
    }
    return result;
}

static bool runCommandTool(const std::string &arguments, const std::string &workspaceRoot,
                           const CompilerToolList &compilerTools, std::string &result,
                           std::string &error)
{
    std::string toolId;
    bool toolPresent = false;
    if (!toolOptionalStringArgument(arguments, "tool", toolId, toolPresent, error)) {
        return false;
    }
    std::string legacyExecutable;
    bool legacyPresent = false;
    if (!toolOptionalStringArgument(arguments, "executable", legacyExecutable, legacyPresent, error)) {
        return false;
    }
    if (toolPresent == legacyPresent) {
        error = toolPresent ? "Specify only one of tool or executable." : "run_command requires tool.";
        return false;
    }
    if (!toolPresent) {
        toolId = legacyExecutable;
        if (findCompilerTool(compilerTools, toolId) == NULL) {
            std::string base = lowerCopy(toolId);
            if (base == "gcc" || base == "gcc.exe") {
                toolId = "gcc";
            } else if (base == "g++" || base == "g++.exe") {
                toolId = "g++";
            }
        }
    }
    std::vector<std::string> args;
    if (!toolArgumentStringArray(arguments, "args", args, error)) {
        return false;
    }
    std::string cwdArgument;
    bool cwdPresent = false;
    if (!toolOptionalStringArgument(arguments, "cwd", cwdArgument, cwdPresent, error)) {
        return false;
    }
    std::string cwd = workspaceRoot;
    if (cwdPresent) {
        std::string fullCwd;
        std::string relativeCwd;
        if (!resolveToolPathWithRelative(cwdArgument, workspaceRoot, fullCwd, relativeCwd, error)) {
            return false;
        }
        if (!resolveWorkspaceDirectory(fullCwd, cwd, error)) {
            return false;
        }
    }
    int timeoutMs = 0;
    if (!toolTimeoutArgument(arguments, timeoutMs, error)) {
        return false;
    }
    bool dryRun = false;
    if (!toolDryRunArgument(arguments, dryRun, error)) {
        return false;
    }
    std::string resolvedExecutable;
    if (!resolveCompilerExecutable(toolId, workspaceRoot, compilerTools, resolvedExecutable, error)) {
        return false;
    }
    std::string commandLine;
    if (!buildCommandLine(resolvedExecutable, args, commandLine, error)) {
        return false;
    }
    if (dryRun) {
        result = "Dry run: would execute ";
        result += commandLine;
        result += " in ";
        result += cwd;
        result += ".";
        return true;
    }

    CommandResources resources;
    char tempDirectory[1024];
    DWORD tempLength = GetTempPathA((DWORD)sizeof(tempDirectory), tempDirectory);
    if (tempLength == 0 || tempLength >= sizeof(tempDirectory)) {
        error = "Could not determine the temporary directory.";
        return false;
    }
    if (!createCommandTempFile(tempDirectory, resources.stdoutPath, resources.stdoutFile, error) ||
        !createCommandTempFile(tempDirectory, resources.stderrPath, resources.stderrFile, error)) {
        return false;
    }
    resources.stdinFile = createCommandNullInput();
    if (resources.stdinFile == NULL || resources.stdinFile == INVALID_HANDLE_VALUE) {
        error = "Could not redirect compiler input.";
        return false;
    }

    std::vector<char> commandLineBuffer(commandLine.begin(), commandLine.end());
    commandLineBuffer.push_back('\0');
    STARTUPINFOA startup;
    memset(&startup, 0, sizeof(startup));
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    startup.hStdInput = resources.stdinFile;
    startup.hStdOutput = resources.stdoutFile;
    startup.hStdError = resources.stderrFile;
    PROCESS_INFORMATION processInfo;
    memset(&processInfo, 0, sizeof(processInfo));
    if (!CreateProcessA(resolvedExecutable.c_str(), &commandLineBuffer[0], NULL, NULL, TRUE,
                        CREATE_NO_WINDOW, NULL, cwd.c_str(), &startup, &processInfo)) {
        DWORD processError = GetLastError();
        char message[160];
        sprintf(message, "Could not start compiler (Win32 error %lu).", (unsigned long)processError);
        error = message;
        return false;
    }
    resources.process = processInfo.hProcess;
    resources.thread = processInfo.hThread;

    DWORD waitResult = WaitForSingleObject(resources.process, (DWORD)timeoutMs);
    bool timedOut = false;
    if (waitResult == WAIT_TIMEOUT) {
        timedOut = true;
        if (!TerminateProcess(resources.process, 1)) {
            error = "Could not stop timed-out compiler.";
            return false;
        }
        if (WaitForSingleObject(resources.process, 5000) != WAIT_OBJECT_0) {
            error = "Compiler did not stop after timeout.";
            return false;
        }
    } else if (waitResult != WAIT_OBJECT_0) {
        error = "Could not wait for compiler.";
        return false;
    }
    DWORD exitCode = 0;
    if (!GetExitCodeProcess(resources.process, &exitCode)) {
        error = "Could not read compiler exit code.";
        return false;
    }
    std::string stdoutText;
    std::string stderrText;
    bool stdoutTruncated = false;
    bool stderrTruncated = false;
    if (!readCommandOutput(resources.stdoutFile, stdoutText, stdoutTruncated, error) ||
        !readCommandOutput(resources.stderrFile, stderrText, stderrTruncated, error)) {
        return false;
    }
    result = formatCommandResult(commandLine, cwd, timedOut, true, exitCode,
                                 stdoutText, stdoutTruncated, stderrText, stderrTruncated);
    return true;
}

static bool executeHarnessTool(const ToolCall &call, const std::string &workspaceRoot,
                               const CompilerToolList &compilerTools, std::string &result,
                               std::string &error)
{
    if (call.name == "get_os_version") {
        return getOsVersionTool(result, error);
    }
    if (call.name == "run_command") {
        return runCommandTool(call.arguments, workspaceRoot, compilerTools, result, error);
    }
    bool dryRun = false;
    bool mutation = isMutatingToolName(call.name);
    if (mutation && !toolDryRunArgument(call.arguments, dryRun, error)) {
        return false;
    }
    if (call.name == "move_file" || call.name == "copy_file") {
        std::string sourcePath;
        std::string destinationPath;
        if (!toolArgumentString(call.arguments, "source_path", sourcePath) ||
            !toolArgumentString(call.arguments, "destination_path", destinationPath)) {
            error = call.name + " requires source_path and destination_path.";
            return false;
        }
        std::string fullSourcePath;
        std::string fullDestinationPath;
        if (!resolveToolPath(sourcePath, workspaceRoot, fullSourcePath, error) ||
            !resolveToolPath(destinationPath, workspaceRoot, fullDestinationPath, error)) {
            return false;
        }
        bool succeeded = call.name == "move_file" ?
            moveToolFile(fullSourcePath, fullDestinationPath, dryRun, error) :
            copyToolFile(fullSourcePath, fullDestinationPath, dryRun, error);
        if (!succeeded) {
            return false;
        }
        if (dryRun) {
            result = "Dry run: would ";
            result += call.name == "move_file" ? "move " : "copy ";
        } else {
            result = call.name == "move_file" ? "Moved " : "Copied ";
        }
        result += sourcePath;
        result += " to ";
        result += destinationPath;
        result += ".";
        return true;
    }
    if (call.name == "search_content") {
        std::string query;
        if (!toolArgumentString(call.arguments, "query", query)) {
            error = "search_content requires query.";
            return false;
        }
        std::string pathArgument;
        bool pathPresent = false;
        if (!toolOptionalStringArgument(call.arguments, "path", pathArgument, pathPresent, error)) {
            return false;
        }
        std::string path = pathPresent ? pathArgument : ".";
        std::string fullPath;
        std::string relativePath;
        if (!resolveToolPathWithRelative(path, workspaceRoot, fullPath, relativePath, error)) {
            return false;
        }
        return searchContentTool(fullPath, relativePath, query, result, error);
    }
    std::string path;
    if (!toolArgumentString(call.arguments, "path", path)) {
        error = "Missing path argument.";
        return false;
    }
    std::string fullPath;
    std::string relativePath;
    if (!resolveToolPathWithRelative(path, workspaceRoot, fullPath, relativePath, error)) {
        return false;
    }
    if (call.name == "list_directory") {
        return listDirectoryTool(fullPath, result, error);
    }
    if (call.name == "search_files") {
        std::string query;
        if (!toolArgumentString(call.arguments, "query", query)) {
            error = "search_files requires query.";
            return false;
        }
        return searchFilesTool(fullPath, relativePath, query, result, error);
    }
    if (call.name == "file_info") {
        return fileInfoTool(fullPath, result, error);
    }
    if (call.name == "create_directory") {
        if (!createDirectoryTool(fullPath, dryRun, error)) {
            return false;
        }
        result = dryRun ? "Dry run: would create directory " : "Created directory ";
        result += path;
        result += ".";
        return true;
    }
    if (call.name == "read_file") {
        std::string content;
        if (!readToolFile(fullPath, content, error)) {
            if (!toolFileExists(fullPath)) {
                error = "File does not exist; use create_file.";
            }
            return false;
        }
        result = content.empty() ? "(empty file)" : content;
        return true;
    }
    if (call.name == "edit_file") {
        std::string oldString;
        std::string newString;
        if (!toolArgumentString(call.arguments, "old_string", oldString) ||
            !toolArgumentString(call.arguments, "new_string", newString)) {
            error = "edit_file requires old_string and new_string.";
            return false;
        }
        if (!editToolFile(fullPath, oldString, newString, dryRun, error)) {
            if (!toolFileExists(fullPath)) {
                error = "File does not exist; use create_file.";
            }
            return false;
        }
        result = dryRun ? "Dry run: would update " : "Updated ";
        result += path;
        result += ".";
        return true;
    }
    if (call.name == "create_file") {
        std::string content;
        if (!toolArgumentString(call.arguments, "content", content)) {
            error = "create_file requires content.";
            return false;
        }
        if (!createToolFile(fullPath, content, dryRun, error)) {
            return false;
        }
        result = dryRun ? "Dry run: would create " : "Created ";
        result += path;
        result += ".";
        return true;
    }
    if (call.name == "delete_file") {
        if (!deleteToolFile(fullPath, dryRun, error)) {
            return false;
        }
        result = dryRun ? "Dry run: would delete " : "Deleted ";
        result += path;
        result += ".";
        return true;
    }
    if (call.name == "delete_directory") {
        if (relativePath == ".") {
            error = "Cannot delete the workspace directory.";
            return false;
        }
        if (!deleteDirectoryTool(fullPath, dryRun, error)) {
            return false;
        }
        result = dryRun ? "Dry run: would delete directory " : "Deleted directory ";
        result += path;
        result += ".";
        return true;
    }
    error = "Unknown tool: ";
    error += call.name;
    return false;
}

static int toolApprovalRequirement(const ToolCall &call, std::string &error)
{
    bool dryRun = false;
    if (call.name == "run_command" || isMutatingToolName(call.name)) {
        if (!toolDryRunArgument(call.arguments, dryRun, error)) {
            return -1;
        }
        if (dryRun) {
            return 0;
        }
    }
    return isApprovalRequiredToolName(call.name) ? 1 : 0;
}

static std::string toolApprovalDescription(const ToolCall &call)
{
    std::string description = "Allow ";
    description += call.name;
    if (call.name == "move_file") {
        std::string sourcePath;
        std::string destinationPath;
        if (toolArgumentString(call.arguments, "source_path", sourcePath) &&
            toolArgumentString(call.arguments, "destination_path", destinationPath)) {
            description += " " + sourcePath + " to " + destinationPath;
        }
    } else {
        std::string path;
        if (toolArgumentString(call.arguments, "path", path) && !path.empty()) {
            description += " " + path;
        } else if (call.name == "run_command") {
            description += " " + call.arguments;
        }
    }
    description += "?";
    for (size_t i = 0; i < description.size(); ++i) {
        unsigned char c = (unsigned char)description[i];
        if (c < 32 || c == 127) {
            description[i] = ' ';
        }
    }
    if (description.size() > 500) {
        description = description.substr(0, 497) + "...";
    }
    return description;
}

static bool requestToolApproval(const ToolCall &call, std::string &error)
{
    if (harnessApprovalCallback == NULL) {
        error = "Approval required but no approval handler is available; tool was not executed.";
        return false;
    }
    if (!harnessApprovalCallback(toolApprovalDescription(call), harnessApprovalContext)) {
        error = "Approval denied; tool was not executed.";
        return false;
    }
    return true;
}

static std::string toolDefinitionsJson(const CompilerToolList &compilerTools)
{
    std::string tools = "[";
    tools += "{\"type\":\"function\",\"function\":{\"name\":\"list_directory\",\"description\":\"List files and directories using a path relative to the workspace directory. Returns at most 200 sorted entries.\",\"parameters\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},\"required\":[\"path\"]}}}";
    tools += ",{\"type\":\"function\",\"function\":{\"name\":\"search_files\",\"description\":\"Recursively search file names for a case-insensitive substring. Returns at most 100 workspace-relative matches and skips config files and .git.\",\"parameters\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"query\":{\"type\":\"string\"}},\"required\":[\"path\",\"query\"]}}}";
    tools += ",{\"type\":\"function\",\"function\":{\"name\":\"search_content\",\"description\":\"Recursively search file contents for a literal ASCII case-insensitive substring. Optional path defaults to the workspace root. Returns at most 100 matching lines with path and line number; skips binary, protected, and oversized files.\",\"parameters\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"query\":{\"type\":\"string\"}},\"required\":[\"query\"]}}}";
    tools += ",{\"type\":\"function\",\"function\":{\"name\":\"file_info\",\"description\":\"Return the type, size, and basic attributes of a file or directory.\",\"parameters\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},\"required\":[\"path\"]}}}";
    tools += ",{\"type\":\"function\",\"function\":{\"name\":\"read_file\",\"description\":\"Read a text file using a path relative to the workspace directory. Local configuration files and agents.md are blocked.\",\"parameters\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},\"required\":[\"path\"]}}}";
    tools += ",{\"type\":\"function\",\"function\":{\"name\":\"edit_file\",\"description\":\"Replace exactly one occurrence of old_string in a text file. For an empty file, use an empty old_string and put initial content in new_string. Line breaks are normalized to CRLF. Set dry_run to true to validate without writing.\",\"parameters\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"old_string\":{\"type\":\"string\"},\"new_string\":{\"type\":\"string\"},\"dry_run\":{\"type\":\"boolean\"}},\"required\":[\"path\",\"old_string\",\"new_string\"]}}}";
    tools += ",{\"type\":\"function\",\"function\":{\"name\":\"create_file\",\"description\":\"Create a new text file with the supplied content. Fails if the file already exists. Line breaks are normalized to CRLF. Set dry_run to true to validate without writing.\",\"parameters\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"content\":{\"type\":\"string\"},\"dry_run\":{\"type\":\"boolean\"}},\"required\":[\"path\",\"content\"]}}}";
    tools += ",{\"type\":\"function\",\"function\":{\"name\":\"move_file\",\"description\":\"Move or rename a file using paths relative to the workspace directory. Fails if the source does not exist or the destination already exists. Set dry_run to true to validate without moving.\",\"parameters\":{\"type\":\"object\",\"properties\":{\"source_path\":{\"type\":\"string\"},\"destination_path\":{\"type\":\"string\"},\"dry_run\":{\"type\":\"boolean\"}},\"required\":[\"source_path\",\"destination_path\"]}}}";
    tools += ",{\"type\":\"function\",\"function\":{\"name\":\"copy_file\",\"description\":\"Copy a file without overwriting an existing destination. Set dry_run to true to validate without copying.\",\"parameters\":{\"type\":\"object\",\"properties\":{\"source_path\":{\"type\":\"string\"},\"destination_path\":{\"type\":\"string\"},\"dry_run\":{\"type\":\"boolean\"}},\"required\":[\"source_path\",\"destination_path\"]}}}";
    tools += ",{\"type\":\"function\",\"function\":{\"name\":\"create_directory\",\"description\":\"Create a directory and any missing parent directories. Fails if the path already exists. Set dry_run to true to validate without creating.\",\"parameters\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"dry_run\":{\"type\":\"boolean\"}},\"required\":[\"path\"]}}}";
    tools += ",{\"type\":\"function\",\"function\":{\"name\":\"delete_file\",\"description\":\"Delete a file using a path relative to the workspace directory. Set dry_run to true to validate without deleting.\",\"parameters\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"dry_run\":{\"type\":\"boolean\"}},\"required\":[\"path\"]}}}";
    tools += ",{\"type\":\"function\",\"function\":{\"name\":\"delete_directory\",\"description\":\"Delete an empty directory using a path relative to the workspace directory. Fails if the directory is not empty. Set dry_run to true to validate without deleting.\",\"parameters\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"dry_run\":{\"type\":\"boolean\"}},\"required\":[\"path\"]}}}";
    std::string compilerIds = "[";
    bool firstCompiler = true;
    for (size_t i = 0; i < compilerTools.size(); ++i) {
        if (!compilerTools[i].enabled) {
            continue;
        }
        if (!firstCompiler) {
            compilerIds += ",";
        }
        compilerIds += "\"";
        compilerIds += jsonEscape(compilerTools[i].id);
        compilerIds += "\"";
        firstCompiler = false;
    }
    compilerIds += "]";
    if (!firstCompiler) {
        tools += ",{\"type\":\"function\",\"function\":{\"name\":\"run_command\",\"description\":\"Run an allowlisted compiler from the configuration directly without a shell. When auto_mode is false, user approval is required before execution. tool is the configured compiler ID; args is an array of literal strings; pipes, redirection, and shell operators are not supported. Optional cwd is workspace-relative. timeout_ms defaults to 60000 and is capped at 300000. Set dry_run to validate without executing.\",\"parameters\":{\"type\":\"object\",\"properties\":{\"tool\":{\"type\":\"string\",\"enum\":";
        tools += compilerIds;
        tools += "},\"args\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"cwd\":{\"type\":\"string\"},\"timeout_ms\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":300000},\"dry_run\":{\"type\":\"boolean\"}},\"required\":[\"tool\"]}}}";
    }
    tools += ",{\"type\":\"function\",\"function\":{\"name\":\"get_os_version\",\"description\":\"Return the Windows version and guidance for text-file line endings. Call before editing files on legacy Windows.\",\"parameters\":{\"type\":\"object\",\"properties\":{}}}}";
    tools += "]";
    return tools;
}

static std::string buildRequestJson(const std::string &model, const std::string &systemPrompt,
                                    const std::vector<ChatMessage> &messages,
                                    const CompilerToolList &compilerTools)
{
    std::string json = "{\"model\":\"";
    json += jsonEscape(model);
    json += "\",\"messages\":[";
    bool first = true;
    if (!systemPrompt.empty()) {
        json += "{\"role\":\"system\",\"content\":\"";
        json += jsonEscape(systemPrompt);
        json += "\"}";
        first = false;
    }
    for (size_t i = 0; i < messages.size(); ++i) {
        if (!first) {
            json += ",";
        }
        if (!messages[i].rawJson.empty()) {
            json += messages[i].rawJson;
        } else if (messages[i].role == "tool") {
            json += "{\"role\":\"tool\",\"tool_call_id\":\"";
            json += jsonEscape(messages[i].toolCallId);
            json += "\",\"content\":\"";
            json += jsonEscape(messages[i].content);
            json += "\"}";
        } else {
            json += "{\"role\":\"";
            json += jsonEscape(messages[i].role);
            json += "\",\"content\":\"";
            json += jsonEscape(messages[i].content);
            json += "\"}";
        }
        first = false;
    }
    json += "],\"tools\":";
    json += toolDefinitionsJson(compilerTools);
    json += ",\"tool_choice\":\"auto\",\"stream\":false}";
    return json;
}

static std::string makeSocketError(const char *operation, int errorCode)
{
    char text[160];
    sprintf(text, "%s (Winsock error %d).", operation, errorCode);
    return std::string(text);
}

static bool performRequestJson(const std::string &host, int port, const std::string &path,
                               const std::string &apiKey, const std::string &json,
                               std::string &responseBody, int &status, std::string &error)
{
    char portText[16];
    char contentLength[32];
    sprintf(portText, "%d", port);
    sprintf(contentLength, "%lu", (unsigned long)json.size());

    std::string request = "POST ";
    request += path;
    request += " HTTP/1.1\r\nHost: ";
    request += host;
    request += ":";
    request += portText;
    request += "\r\nAuthorization: Bearer ";
    request += apiKey;
    request += "\r\nContent-Type: application/json\r\nAccept: application/json\r\nContent-Length: ";
    request += contentLength;
    request += "\r\nConnection: close\r\nUser-Agent: win9x-harness/1.0\r\n\r\n";
    request += json;

    struct hostent *hostEntry = gethostbyname(host.c_str());
    if (hostEntry == NULL) {
        error = makeSocketError("Could not resolve host", WSAGetLastError());
        return false;
    }

    SOCKET socketHandle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socketHandle == INVALID_SOCKET) {
        error = makeSocketError("Could not create socket", WSAGetLastError());
        return false;
    }

    struct sockaddr_in server;
    memset(&server, 0, sizeof(server));
    server.sin_family = AF_INET;
    server.sin_port = htons((u_short)port);
    memcpy(&server.sin_addr, hostEntry->h_addr_list[0], (size_t)hostEntry->h_length);

    if (connect(socketHandle, (struct sockaddr *)&server, sizeof(server)) == SOCKET_ERROR) {
        int errorCode = WSAGetLastError();
        closesocket(socketHandle);
        error = makeSocketError("Could not connect", errorCode);
        return false;
    }

    int errorCode = 0;
    if (!sendAll(socketHandle, request, errorCode)) {
        closesocket(socketHandle);
        error = makeSocketError("Could not send request", errorCode);
        return false;
    }

    std::string response;
    if (!receiveAll(socketHandle, response, errorCode)) {
        closesocket(socketHandle);
        error = makeSocketError("Could not receive response", errorCode);
        return false;
    }
    closesocket(socketHandle);

    std::string body;
    int responseStatus = 0;
    std::string parseError;
    if (!parseResponse(response, body, responseStatus, parseError)) {
        error = parseError;
        return false;
    }
    responseBody = body;
    status = responseStatus;
    return true;
}

static bool performCompactionRequest(const std::string &host, int port, const std::string &apiKey,
                                     const std::string &path, const std::string &json,
                                     std::string &responseBody, std::string &error)
{
    int status = 0;
    if (!performRequestJson(host, port, path, apiKey, json, responseBody, status, error)) {
        return false;
    }
    if (status < 200 || status >= 300) {
        char statusText[32];
        sprintf(statusText, "%d", status);
        error = "Compaction request failed with HTTP status ";
        error += statusText;
        error += ".";
        if (!responseBody.empty()) {
            error += " ";
            error += responseBody.substr(0, 1024);
        }
        return false;
    }
    return true;
}

static bool countRequestTokens(const std::string &host, int port, const std::string &apiKey,
                               const std::string &requestJson, size_t &tokenCount,
                               std::string &error)
{
    std::string body;
    if (!performCompactionRequest(host, port, apiKey, "/apply-template", requestJson, body, error)) {
        return false;
    }
    std::string prompt;
    if (!extractJsonStringField(body, "prompt", prompt)) {
        error = "Could not read the rendered prompt for token counting.";
        return false;
    }
    std::string tokenRequest = "{\"prompt\":\"";
    tokenRequest += jsonEscape(prompt);
    tokenRequest += "\"}";
    if (!performCompactionRequest(host, port, apiKey, "/api/extra/tokencount", tokenRequest, body, error)) {
        return false;
    }
    if (!extractJsonUnsignedField(body, "value", tokenCount)) {
        error = "Could not read the token count.";
        return false;
    }
    return true;
}

static std::string buildCompactionRequestJson(const std::string &model,
                                               const std::string &transcript)
{
    std::string json = "{\"model\":\"";
    json += jsonEscape(model);
    json += "\",\"messages\":[{\"role\":\"system\",\"content\":\"Summarize the conversation and any previous summary for continuity. Preserve important facts, decisions, file paths, and tool results. Return only a concise summary.\"}";
    json += ",{\"role\":\"user\",\"content\":\"";
    json += jsonEscape(transcript);
    json += "\"}],\"max_tokens\":1024,\"tool_choice\":\"none\",\"stream\":false}";
    return json;
}

static size_t compactionChunkLength(const std::string &text, size_t start, size_t maxBytes)
{
    size_t remaining = text.size() - start;
    if (remaining <= maxBytes) {
        return remaining;
    }
    size_t length = maxBytes;
    while (length > 0 && ((unsigned char)text[start + length] & 0xC0) == 0x80) {
        --length;
    }
    return length == 0 ? maxBytes : length;
}

bool compactMessages(const std::string &host, int port, const std::string &path,
                            const std::string &apiKey, const std::string &model,
                            std::vector<ChatMessage> &messages, bool &compacted,
                            TokenUsage &lastUsage, TokenUsage &sessionUsage, TokenUsage &totalUsage,
                            std::string &error)
{
    compacted = false;
    size_t lastUser = std::string::npos;
    size_t previousUser = std::string::npos;
    for (size_t i = 0; i < messages.size(); ++i) {
        if (messages[i].role == "user") {
            previousUser = lastUser;
            lastUser = i;
        }
    }
    if (lastUser == std::string::npos) {
        return true;
    }
    size_t keepFrom = lastUser;
    if (previousUser != std::string::npos && previousUser > 0) {
        keepFrom = previousUser;
    }
    if (keepFrom == 0) {
        return true;
    }
    std::vector<ChatMessage> older(messages.begin(), messages.begin() + keepFrom);
    std::vector<ChatMessage> recent(messages.begin() + keepFrom, messages.end());
    std::string transcript;
    for (size_t i = 0; i < older.size(); ++i) {
        transcript += older[i].role;
        transcript += ":\n";
        if (!older[i].rawJson.empty()) {
            transcript += older[i].rawJson;
        } else {
            transcript += older[i].content;
        }
        transcript += "\n\n";
    }
    if (transcript.empty()) {
        return true;
    }
    std::string summary;
    size_t position = 0;
    const size_t maxChunkBytes = 12000;
    while (position < transcript.size()) {
        size_t length = compactionChunkLength(transcript, position, maxChunkBytes);
        std::string input;
        if (!summary.empty()) {
            input = "Previous summary:\n";
            input += summary;
            input += "\n\nNext conversation chunk:\n";
        }
        input += transcript.substr(position, length);
        std::string request = buildCompactionRequestJson(model, input);
        std::string body;
        if (!performCompactionRequest(host, port, apiKey, path, request, body, error)) {
            return false;
        }
        recordTokenUsage(body, lastUsage, sessionUsage, totalUsage);
        std::string nextSummary;
        if (!extractAssistantContent(body, nextSummary) || nextSummary.empty()) {
            error = "Could not generate a conversation summary.";
            return false;
        }
        summary = nextSummary;
        position += length;
    }
    ChatMessage summaryMessage;
    summaryMessage.role = "system";
    summaryMessage.content = summary;
    messages.clear();
    messages.push_back(summaryMessage);
    messages.insert(messages.end(), recent.begin(), recent.end());
    compacted = true;
    return true;
}

bool chatTurn(const std::string &host, int port, const std::string &path,
                     const std::string &apiKey, const std::string &model,
                     const std::string &systemPrompt, const std::string &workspaceRoot,
                     const CompilerToolList &compilerTools, bool autoMode,
                     std::vector<ChatMessage> &history,
                     const std::string &prompt, int maxToolRounds,
                     int autoCompactContextLimit, TokenUsage &lastUsage,
                     TokenUsage &sessionUsage, TokenUsage &totalUsage, std::string &error)
{
    std::vector<ChatMessage> messages = history;
    ChatMessage userMessage;
    userMessage.role = "user";
    userMessage.content = prompt;
    messages.push_back(userMessage);
    bool compactionAttempted = false;

    for (int round = 0; round < maxToolRounds; ++round) {
        std::string json = buildRequestJson(model, systemPrompt, messages, compilerTools);
        if (autoCompactContextLimit > 0 && !compactionAttempted) {
            size_t tokenCount = 0;
            if (!countRequestTokens(host, port, apiKey, json, tokenCount, error)) {
                return false;
            }
            if (tokenCount >= (size_t)autoCompactContextLimit) {
                compactionAttempted = true;
                bool compacted = false;
                if (!compactMessages(host, port, path, apiKey, model, messages, compacted, lastUsage, sessionUsage, totalUsage, error)) {
                    return false;
                }
                if (compacted) {
                    json = buildRequestJson(model, systemPrompt, messages, compilerTools);
                    emitHarnessOutput("[autocompaction]\n", HARNESS_OUTPUT_PROMPT);
                }
            }
        }
        std::string body;
        int status = 0;
        if (!performRequestJson(host, port, path, apiKey, json, body, status, error)) {
            return false;
        }
        if (status < 200 || status >= 300) {
            if (!body.empty()) {
                emitHarnessOutput(body + "\n", HARNESS_OUTPUT_STDERR);
            }
            char statusText[32];
            sprintf(statusText, "%d", status);
            error = "HTTP status ";
            error += statusText;
            error += ".";
            return false;
        }

        recordTokenUsage(body, lastUsage, sessionUsage, totalUsage);

        std::vector<ToolCall> calls;
        std::string rawMessage;
        if (!extractToolCalls(body, calls, rawMessage)) {
            std::string assistantContent;
            if (!extractAssistantContent(body, assistantContent)) {
                assistantContent = body;
            }
            ChatMessage assistantMessage;
            assistantMessage.role = "assistant";
            assistantMessage.content = assistantContent;
            messages.push_back(assistantMessage);
            history = messages;
            if (!assistantContent.empty()) {
                std::string output = assistantContent;
                if (output[output.size() - 1] != '\n') {
                    output += "\n";
                }
                emitHarnessOutput(output, HARNESS_OUTPUT_NORMAL);
            }
            return true;
        }

        ChatMessage assistantMessage;
        assistantMessage.role = "assistant";
        assistantMessage.rawJson = rawMessage;
        messages.push_back(assistantMessage);
        bool approvalDenied = false;
        for (size_t i = 0; i < calls.size(); ++i) {
            std::string toolLabel = "[";
            toolLabel += calls[i].name;
            toolLabel += "]\n";
            emitHarnessOutput(toolLabel, HARNESS_OUTPUT_TOOL);
            std::string result;
            std::string toolError;
            if (approvalDenied) {
                result = "Not executed because a previous approval was denied.";
                emitHarnessOutput(result + "\n", HARNESS_OUTPUT_TOOL);
            } else {
                int approvalRequirement = 0;
                if (!autoMode) {
                    approvalRequirement = toolApprovalRequirement(calls[i], toolError);
                }
                if (approvalRequirement < 0) {
                    result = toolError;
                } else if (approvalRequirement > 0 && !requestToolApproval(calls[i], toolError)) {
                    result = toolError;
                    approvalDenied = true;
                    emitHarnessOutput(result + "\n", HARNESS_OUTPUT_TOOL);
                } else if (!executeHarnessTool(calls[i], workspaceRoot, compilerTools, result, toolError)) {
                    result = toolError;
                }
            }
            ChatMessage toolMessage;
            toolMessage.role = "tool";
            toolMessage.toolCallId = calls[i].id;
            toolMessage.content = result;
            messages.push_back(toolMessage);
        }
    }
    error = "Too many consecutive tool calls.";
    return false;
}

#ifndef HARNESS_GUI
struct ChatInputDisplay
{
    HANDLE handle;
    COORD origin;
    int inputColumn;
    bool consoleApi;

    ChatInputDisplay() : handle(NULL), inputColumn(0), consoleApi(false)
    {
        origin.X = 0;
        origin.Y = 0;
    }
};

static void initializeChatInputDisplay(ChatInputDisplay &display)
{
    CONSOLE_SCREEN_BUFFER_INFO info;
    display.handle = GetStdHandle(STD_OUTPUT_HANDLE);
    display.consoleApi = false;
    if (GetFileType(display.handle) == FILE_TYPE_CHAR &&
        GetConsoleScreenBufferInfo(display.handle, &info)) {
        display.origin = info.dwCursorPosition;
        display.inputColumn = info.dwCursorPosition.X;
        display.consoleApi = true;
    }
}

static bool syncChatInputOrigin(ChatInputDisplay &display, size_t length,
                                const CONSOLE_SCREEN_BUFFER_INFO &info)
{
    int width = info.dwSize.X;
    if (width <= 0 || info.dwCursorPosition.X < 0 || info.dwCursorPosition.Y < 0) {
        return false;
    }
    if (length == 0) {
        display.origin = info.dwCursorPosition;
        display.inputColumn = info.dwCursorPosition.X;
        return true;
    }
    size_t current = (size_t)info.dwCursorPosition.Y * (size_t)width +
                     (size_t)info.dwCursorPosition.X;
    if (current < length) {
        return false;
    }
    size_t approximate = current - length;
    for (int delta = -2; delta <= 2; ++delta) {
        size_t candidate;
        if (delta < 0) {
            size_t amount = (size_t)(-delta);
            if (approximate < amount) {
                continue;
            }
            candidate = approximate - amount;
        } else {
            candidate = approximate + (size_t)delta;
        }
        if (candidate / (size_t)width > 0x7FFF ||
            candidate % (size_t)width != (size_t)display.inputColumn) {
            continue;
        }
        display.origin.Y = (SHORT)(candidate / (size_t)width);
        display.origin.X = (SHORT)(candidate % (size_t)width);
        return true;
    }
    return false;
}

static bool chatInputCellPosition(const ChatInputDisplay &display, int width,
                                  size_t offset, COORD &position)
{
    if (width <= 0 || display.origin.X < 0 || display.origin.X >= width || display.origin.Y < 0) {
        return false;
    }
    size_t linear = (size_t)display.origin.Y * (size_t)width +
                    (size_t)display.origin.X + offset;
    if (linear / (size_t)width > 0x7FFF) {
        return false;
    }
    position.Y = (SHORT)(linear / (size_t)width);
    position.X = (SHORT)(linear % (size_t)width);
    return true;
}

static bool clearChatInputCells(const ChatInputDisplay &display, int width,
                                size_t start, size_t length)
{
    if (length == 0) {
        return true;
    }
    if (start > (size_t)-1 - length) {
        return false;
    }
    size_t end = start + length;
    size_t offset = start;
    while (offset < end) {
        COORD position;
        if (!chatInputCellPosition(display, width, offset, position)) {
            return false;
        }
        size_t chunk = end - offset;
        size_t columns = (size_t)(width - position.X);
        if (chunk > columns) {
            chunk = columns;
        }
        DWORD written = 0;
        if (!FillConsoleOutputCharacterA(display.handle, ' ', (DWORD)chunk, position, &written) ||
            written != (DWORD)chunk) {
            return false;
        }
        offset += chunk;
    }
    return true;
}

static bool backspaceChatInput(std::string &input, size_t &displayedLength,
                               ChatInputDisplay &display)
{
    if (!display.consoleApi || input.empty() || displayedLength == 0) {
        return false;
    }
    fflush(stdout);
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (!GetConsoleScreenBufferInfo(display.handle, &info) ||
        !syncChatInputOrigin(display, displayedLength, info)) {
        display.consoleApi = false;
        return false;
    }
    COORD cell;
    if (!chatInputCellPosition(display, info.dwSize.X, displayedLength - 1, cell)) {
        display.consoleApi = false;
        return false;
    }
    DWORD written = 0;
    if (!FillConsoleOutputCharacterA(display.handle, ' ', 1, cell, &written) || written != 1 ||
        !SetConsoleCursorPosition(display.handle, cell)) {
        return false;
    }
    input.erase(input.size() - 1);
    --displayedLength;
    return true;
}

static void redrawChatInput(const std::string &input, size_t &displayedLength,
                            ChatInputDisplay &display)
{
    // Carriage return and backspace do not reliably cross wrapped console rows.
    if (display.consoleApi) {
        fflush(stdout);
        CONSOLE_SCREEN_BUFFER_INFO info;
        if (GetConsoleScreenBufferInfo(display.handle, &info) &&
            syncChatInputOrigin(display, displayedLength, info) &&
            clearChatInputCells(display, info.dwSize.X, 0, displayedLength) &&
            SetConsoleCursorPosition(display.handle, display.origin)) {
            if (!input.empty()) {
                fwrite(input.data(), 1, input.size(), stdout);
            }
            displayedLength = input.size();
            fflush(stdout);
            return;
        }
        display.consoleApi = false;
    }

    setConsoleColor(stdout, CONSOLE_COLOR_PROMPT);
    fputs("\r> ", stdout);
    resetConsoleColor(stdout);
    if (!input.empty()) {
        fwrite(input.data(), 1, input.size(), stdout);
    }
    if (displayedLength > input.size()) {
        for (size_t i = input.size(); i < displayedLength; ++i) {
            fputc(' ', stdout);
        }
        for (size_t i = input.size(); i < displayedLength; ++i) {
            fputs("\b", stdout);
        }
    }
    displayedLength = input.size();
    fflush(stdout);
}

static void readChatInput(std::string &input, bool &quit,
                          const std::vector<std::string> &inputHistory)
{
    input.clear();
    quit = false;
    ChatInputDisplay display;
    initializeChatInputDisplay(display);
    size_t displayedLength = 0;
    size_t historyIndex = inputHistory.size();
    std::string savedInput;
    for (;;) {
        int c = _getch();
        if (c == EOF || c == 27 || c == 3) {
            quit = true;
            fputc('\n', stdout);
            fflush(stdout);
            return;
        }
        if (c == '\r' || c == '\n') {
            fputc('\n', stdout);
            fflush(stdout);
            return;
        }
        if (c == 0 || c == 224) {
            int extended = _getch();
            if (extended == 72 && historyIndex > 0) {
                if (historyIndex == inputHistory.size()) {
                    savedInput = input;
                }
                --historyIndex;
                input = inputHistory[historyIndex];
                redrawChatInput(input, displayedLength, display);
            } else if (extended == 80 && historyIndex < inputHistory.size()) {
                ++historyIndex;
                input = historyIndex == inputHistory.size() ? savedInput : inputHistory[historyIndex];
                redrawChatInput(input, displayedLength, display);
            }
            continue;
        }
        if (c == 8) {
            if (!input.empty()) {
                if (!backspaceChatInput(input, displayedLength, display)) {
                    input.erase(input.size() - 1);
                    fputs("\b \b", stdout);
                    if (displayedLength > 0) {
                        --displayedLength;
                    }
                    fflush(stdout);
                }
            }
            continue;
        }
        if (c >= 32 && c != 127) {
            input += (char)c;
            fputc(c, stdout);
            ++displayedLength;
            fflush(stdout);
        }
    }
}

static bool scanHarnessPathOptions(int argc, char **argv, std::string &configFile,
                                   std::string &agentsFile, std::string &error)
{
    for (int index = 1; index < argc; ++index) {
        const char *argument = argv[index];
        if (strcmp(argument, "--") == 0 || strcmp(argument, "--help") == 0 ||
            argument[0] != '-' || argument[1] == '\0') {
            break;
        }
        if (strcmp(argument, "-c") == 0 || strcmp(argument, "-a") == 0) {
            if (index + 1 >= argc) {
                error = std::string(argument) + " requires a file path.";
                return false;
            }
            if (strcmp(argument, "-c") == 0) {
                configFile = argv[index + 1];
            } else {
                agentsFile = argv[index + 1];
            }
            ++index;
            continue;
        }
        if (strcmp(argument, "-h") == 0 || strcmp(argument, "-p") == 0 ||
            strcmp(argument, "-r") == 0 || strcmp(argument, "-m") == 0 ||
            strcmp(argument, "-w") == 0) {
            if (index + 1 < argc) {
                ++index;
            }
        }
    }
    return true;
}

int main(int argc, char **argv)
{
    std::string host = "example.invalid";
    int port = 9931;
    std::string path = "/v1/chat/completions";
    std::string model;
    std::string apiKey;
    std::string workspace;
    CompilerToolList compilerTools;
    bool autoMode = false;
    int maxToolRounds = 32;
    int autoCompactContextLimit = 0;
    std::string configFile;
    std::string agentsFile;
    std::string configError;
    if (!scanHarnessPathOptions(argc, argv, configFile, agentsFile, configError)) {
        fprintf(stderr, "%s\n", configError.c_str());
        return 2;
    }
    std::string configPath;
    if (!getHarnessFilePath(configFile, "config.xml", configPath, configError)) {
        fprintf(stderr, "%s\n", configError.c_str());
        return 2;
    }
    if (!loadConfig(configPath.c_str(), host, port, path, model, apiKey, maxToolRounds,
                    autoCompactContextLimit, workspace, compilerTools, autoMode, configError)) {
        fprintf(stderr, "%s\n", configError.c_str());
        return 2;
    }
    const char *environmentModel = getenv("OPENAI_MODEL");
    const char *environmentKey = getenv("OPENAI_API_KEY");
    if (environmentModel != NULL) {
        model = environmentModel;
    }
    if (environmentKey != NULL) {
        apiKey = environmentKey;
    }
    std::string initialPrompt;
    int index = 1;

    while (index < argc) {
        if (strcmp(argv[index], "--help") == 0) {
            printUsage(stdout, argv[0]);
            return 0;
        }
        if (strcmp(argv[index], "--") == 0) {
            ++index;
            break;
        }
        if (strcmp(argv[index], "-h") == 0) {
            if (index + 1 >= argc) {
                fprintf(stderr, "-h requires a host.\n");
                return 2;
            }
            host = argv[index + 1];
            index += 2;
            continue;
        }
        if (strcmp(argv[index], "-p") == 0) {
            if (index + 1 >= argc) {
                fprintf(stderr, "-p requires a port.\n");
                return 2;
            }
            if (!parsePort(argv[index + 1], port)) {
                fprintf(stderr, "Invalid port: %s\n", argv[index + 1]);
                return 2;
            }
            index += 2;
            continue;
        }
        if (strcmp(argv[index], "-r") == 0) {
            if (index + 1 >= argc) {
                fprintf(stderr, "-r requires a path.\n");
                return 2;
            }
            path = argv[index + 1];
            index += 2;
            continue;
        }
        if (strcmp(argv[index], "-m") == 0) {
            if (index + 1 >= argc) {
                fprintf(stderr, "-m requires a model.\n");
                return 2;
            }
            model = argv[index + 1];
            index += 2;
            continue;
        }
        if (strcmp(argv[index], "-c") == 0) {
            if (index + 1 >= argc) {
                fprintf(stderr, "-c requires a file path.\n");
                return 2;
            }
            index += 2;
            continue;
        }
        if (strcmp(argv[index], "-a") == 0) {
            if (index + 1 >= argc) {
                fprintf(stderr, "-a requires a file path.\n");
                return 2;
            }
            index += 2;
            continue;
        }
        if (strcmp(argv[index], "-w") == 0) {
            if (index + 1 >= argc) {
                fprintf(stderr, "-w requires a workspace directory.\n");
                return 2;
            }
            workspace = argv[index + 1];
            index += 2;
            continue;
        }
        if (argv[index][0] == '-' && argv[index][1] != '\0') {
            fprintf(stderr, "Unknown option: %s\n", argv[index]);
            return 2;
        }
        break;
    }

    if (index < argc) {
        initialPrompt = argv[index++];
        while (index < argc) {
            initialPrompt += " ";
            initialPrompt += argv[index++];
        }
    }
    if (apiKey.empty()) {
        fprintf(stderr, "Set api_key in config.xml or OPENAI_API_KEY before running the harness.\n");
        return 2;
    }
    if (model.empty()) {
        fprintf(stderr, "Set model in config.xml, OPENAI_MODEL, or use -m <model>.\n");
        return 2;
    }
    if (containsLineBreak(host) || host.find(' ') != std::string::npos) {
        fprintf(stderr, "Invalid host.\n");
        return 2;
    }
    if (containsLineBreak(path) || path.find(' ') != std::string::npos) {
        fprintf(stderr, "Invalid path.\n");
        return 2;
    }
    if (containsLineBreak(apiKey)) {
        fprintf(stderr, "Invalid API key.\n");
        return 2;
    }
    if (path.empty() || path[0] != '/') {
        path = std::string("/") + path;
    }

    std::string workspaceRoot;
    if (!resolveWorkspaceDirectory(workspace, workspaceRoot, configError)) {
        fprintf(stderr, "%s\n", configError.c_str());
        return 2;
    }

    std::string systemPrompt;
    std::string agentsError;
    std::string agentsPath;
    if (!getHarnessFilePath(agentsFile, "agents.md", agentsPath, agentsError)) {
        fprintf(stderr, "%s\n", agentsError.c_str());
        return 2;
    }
    if (!loadSystemPrompt(agentsPath.c_str(), systemPrompt, agentsError)) {
        fprintf(stderr, "%s\n", agentsError.c_str());
        return 2;
    }

    initializeConsole();
    setHarnessApprovalCallback(cliApprovalCallback, NULL);
    WSADATA wsaData;
    int wsaResult = WSAStartup(MAKEWORD(1, 1), &wsaData);
    if (wsaResult != 0) {
        fprintf(stderr, "WSAStartup failed with error %d.\n", wsaResult);
        restoreConsole();
        return 1;
    }

    std::vector<ChatMessage> history;
    std::vector<std::string> inputHistory;
    TokenUsage lastUsage;
    TokenUsage sessionUsage;
    TokenUsage totalUsage;
    setConsoleColor(stdout, CONSOLE_COLOR_HEADING);
    printf("Chat with %s. Press ESC to quit. Type /help for commands.\n", model.c_str());
    resetConsoleColor(stdout);
    if (!initialPrompt.empty()) {
        std::string error;
        if (!chatTurn(host, port, path, apiKey, model, systemPrompt, workspaceRoot, compilerTools, autoMode, history, initialPrompt, maxToolRounds, autoCompactContextLimit, lastUsage, sessionUsage, totalUsage, error)) {
            printError(error);
        }
    }

    for (;;) {
        printColoredText(stdout, CONSOLE_COLOR_PROMPT, "> ");
        fflush(stdout);
        std::string input;
        bool quit = false;
        readChatInput(input, quit, inputHistory);
        if (quit) {
            break;
        }
        if (input.empty()) {
            continue;
        }
        if (inputHistory.empty() || inputHistory.back() != input) {
            inputHistory.push_back(input);
        }
        if (input == "/help") {
            printChatHelp();
            continue;
        }
        if (input == "/clear") {
            history.clear();
            lastUsage = TokenUsage();
            sessionUsage = TokenUsage();
            sessionUsage.present = true;
            system("cls");
            continue;
        }
        if (input == "/history") {
            printConversationHistory(history);
            continue;
        }
        if (input == "/compact") {
            std::string error;
            bool compacted = false;
            if (!compactMessages(host, port, path, apiKey, model, history, compacted, lastUsage, sessionUsage, totalUsage, error)) {
                printError(error);
            } else if (compacted) {
                printf("[compact]\n");
            } else {
                printf("Nothing to compact.\n");
            }
            fflush(stdout);
            continue;
        }
        if (input == "/stats") {
            printTokenStats(lastUsage, sessionUsage, totalUsage);
            fflush(stdout);
            continue;
        }
        if (input == "/quit") {
            break;
        }
        if (input[0] == '/') {
            printf("Unknown command. Type /help for available commands.\n");
            continue;
        }
        std::string error;
        if (!chatTurn(host, port, path, apiKey, model, systemPrompt, workspaceRoot, compilerTools, autoMode, history, input, maxToolRounds, autoCompactContextLimit, lastUsage, sessionUsage, totalUsage, error)) {
            printError(error);
        }
    }
    setHarnessApprovalCallback(NULL, NULL);
    WSACleanup();
    restoreConsole();
    return 0;
}
#endif
