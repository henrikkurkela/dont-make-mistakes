#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <string>
#include <vector>
#include <conio.h>

#ifndef CP_UTF8
#define CP_UTF8 65001
#endif

static UINT outputCodePage = CP_UTF8;
static UINT originalConsoleCodePage = 0;
static bool consoleCodePageChanged = false;

static void printUsage(FILE *out, const char *program)
{
    fprintf(out, "Usage: %s [-h host] [-p port] [-r path] [-m model] [prompt]\n", program);
    fprintf(out, "Interactive chat: type a message and press Enter; ESC quits.\n");
    fprintf(out, "Config: config.txt in the current directory; keys: api_key, model, host, port, path.\n");
    fprintf(out, "System prompt: optional agents.md in the current directory.\n");
    fprintf(out, "Precedence: command line > environment > config.txt > defaults.\n");
    fprintf(out, "Environment: OPENAI_API_KEY and OPENAI_MODEL override config.txt.\n");
    fprintf(out, "Defaults: host=192.168.1.106, port=9931, path=/v1/chat/completions.\n");
}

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

static std::string lineError(int lineNumber, const std::string &message)
{
    char number[32];
    sprintf(number, "%d", lineNumber);
    std::string result = "config.txt line ";
    result += number;
    result += ": ";
    result += message;
    return result;
}

static bool loadConfig(const char *fileName, std::string &host, int &port, std::string &path,
                       std::string &model, std::string &apiKey, std::string &error)
{
    FILE *file = fopen(fileName, "rb");
    if (file == NULL) {
        return true;
    }
    char buffer[4096];
    int lineNumber = 0;
    bool valid = true;
    while (fgets(buffer, sizeof(buffer), file) != NULL) {
        ++lineNumber;
        if (strchr(buffer, '\n') == NULL && !feof(file)) {
            error = lineError(lineNumber, "line is too long.");
            valid = false;
            break;
        }
        std::string line = trimCopy(buffer);
        if (line.empty() || line[0] == '#' || line[0] == ';') {
            continue;
        }
        size_t equals = line.find('=');
        if (equals == std::string::npos) {
            error = lineError(lineNumber, "expected key=value.");
            valid = false;
            break;
        }
        std::string key = lowerCopy(trimCopy(line.substr(0, equals)));
        std::string value = trimCopy(line.substr(equals + 1));
        if (key == "host") {
            host = value;
        } else if (key == "port") {
            if (!parsePort(value, port)) {
                error = lineError(lineNumber, "invalid port.");
                valid = false;
                break;
            }
        } else if (key == "path") {
            path = value;
        } else if (key == "model") {
            model = value;
        } else if (key == "api_key") {
            apiKey = value;
        } else {
            error = lineError(lineNumber, "unknown key.");
            valid = false;
            break;
        }
    }
    if (ferror(file)) {
        error = "Could not read config.txt.";
        valid = false;
    }
    fclose(file);
    return valid;
}

static bool loadSystemPrompt(const char *fileName, std::string &systemPrompt, std::string &error)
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

static bool utf8ToWide(const std::string &text, std::vector<WCHAR> &wide)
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

static void initializeConsole()
{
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
    if (consoleCodePageChanged) {
        SetConsoleOutputCP(originalConsoleCodePage);
        consoleCodePageChanged = false;
    }
}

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
    if (!utf8ToWide(text, wide) || wide.empty() || wide.size() > 0x7FFFFFFF) {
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

static bool containsLineBreak(const std::string &value)
{
    return value.find('\r') != std::string::npos || value.find('\n') != std::string::npos;
}

static bool resolveToolPath(const std::string &input, std::string &fullPath, std::string &error)
{
    if (input.empty()) {
        error = "Path is required.";
        return false;
    }
    if (input[0] == '/' || input[0] == '\\' || input.find(':') != std::string::npos) {
        error = "Use a relative path inside the harness directory.";
        return false;
    }
    std::string normalized = input;
    for (size_t i = 0; i < normalized.size(); ++i) {
        if (normalized[i] == '/') {
            normalized[i] = '\\';
        }
    }
    size_t segmentStart = 0;
    while (segmentStart <= normalized.size()) {
        size_t slash = normalized.find('\\', segmentStart);
        std::string segment = slash == std::string::npos ? normalized.substr(segmentStart) :
                              normalized.substr(segmentStart, slash - segmentStart);
        if (segment == "..") {
            error = "Parent paths are not allowed.";
            return false;
        }
        if (slash == std::string::npos) {
            break;
        }
        segmentStart = slash + 1;
    }
    size_t lastSlash = normalized.find_last_of('\\');
    std::string base = lowerCopy(lastSlash == std::string::npos ? normalized : normalized.substr(lastSlash + 1));
    if (base == "config.txt" || base == "agents.md") {
        error = "Local config files cannot be accessed by file tools.";
        return false;
    }
    char currentDirectory[1024];
    DWORD length = GetCurrentDirectoryA((DWORD)sizeof(currentDirectory), currentDirectory);
    if (length == 0 || length >= sizeof(currentDirectory)) {
        error = "Could not determine the harness directory.";
        return false;
    }
    fullPath = currentDirectory;
    if (fullPath[fullPath.size() - 1] != '\\') {
        fullPath += "\\";
    }
    fullPath += normalized;
    return true;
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
    FILE *file = fopen(fullPath.c_str(), "wb");
    if (file == NULL) {
        error = "Could not open file for writing.";
        return false;
    }
    size_t written = 0;
    if (!content.empty()) {
        written = fwrite(content.data(), 1, content.size(), file);
    }
    int closeResult = fclose(file);
    if ((!content.empty() && written != content.size()) || closeResult != 0) {
        error = "Could not write file.";
        return false;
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
                         const std::string &newString, std::string &error)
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
    return writeToolFile(fullPath, content, error);
}

static bool createToolFile(const std::string &fullPath, const std::string &content, std::string &error)
{
    if (toolFileExists(fullPath)) {
        error = "File already exists; use edit_file.";
        return false;
    }
    return writeToolFile(fullPath, normalizeLineBreaks(content), error);
}

static bool deleteToolFile(const std::string &fullPath, std::string &error)
{
    if (!DeleteFileA(fullPath.c_str())) {
        error = "Could not delete file.";
        return false;
    }
    return true;
}

static bool moveToolFile(const std::string &sourcePath, const std::string &destinationPath,
                         std::string &error)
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
    if (!MoveFileA(sourcePath.c_str(), destinationPath.c_str())) {
        error = "Could not move or rename file.";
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

struct ChatMessage
{
    std::string role;
    std::string content;
    std::string rawJson;
    std::string toolCallId;
};

struct ToolCall
{
    std::string id;
    std::string name;
    std::string arguments;
};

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

static bool executeHarnessTool(const ToolCall &call, std::string &result, std::string &error)
{
    if (call.name == "get_os_version") {
        return getOsVersionTool(result, error);
    }
    if (call.name == "move_file") {
        std::string sourcePath;
        std::string destinationPath;
        if (!toolArgumentString(call.arguments, "source_path", sourcePath) ||
            !toolArgumentString(call.arguments, "destination_path", destinationPath)) {
            error = "move_file requires source_path and destination_path.";
            return false;
        }
        std::string fullSourcePath;
        std::string fullDestinationPath;
        if (!resolveToolPath(sourcePath, fullSourcePath, error) ||
            !resolveToolPath(destinationPath, fullDestinationPath, error)) {
            return false;
        }
        if (!moveToolFile(fullSourcePath, fullDestinationPath, error)) {
            return false;
        }
        result = "Moved ";
        result += sourcePath;
        result += " to ";
        result += destinationPath;
        result += ".";
        return true;
    }
    std::string path;
    if (!toolArgumentString(call.arguments, "path", path)) {
        error = "Missing path argument.";
        return false;
    }
    std::string fullPath;
    if (!resolveToolPath(path, fullPath, error)) {
        return false;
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
        if (!editToolFile(fullPath, oldString, newString, error)) {
            if (!toolFileExists(fullPath)) {
                error = "File does not exist; use create_file.";
            }
            return false;
        }
        result = "Updated ";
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
        if (!createToolFile(fullPath, content, error)) {
            return false;
        }
        result = "Created ";
        result += path;
        result += ".";
        return true;
    }
    if (call.name == "delete_file") {
        if (!deleteToolFile(fullPath, error)) {
            if (!toolFileExists(fullPath)) {
                error = "File does not exist.";
            }
            return false;
        }
        result = "Deleted ";
        result += path;
        result += ".";
        return true;
    }
    error = "Unknown tool: ";
    error += call.name;
    return false;
}

static std::string toolDefinitionsJson()
{
    std::string tools = "[";
    tools += "{\"type\":\"function\",\"function\":{\"name\":\"read_file\",\"description\":\"Read a text file using a path relative to the harness directory. config.txt and agents.md are blocked.\",\"parameters\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},\"required\":[\"path\"]}}}";
    tools += ",{\"type\":\"function\",\"function\":{\"name\":\"edit_file\",\"description\":\"Replace exactly one occurrence of old_string in a text file. For an empty file, use an empty old_string and put initial content in new_string. Line breaks are normalized to CRLF.\",\"parameters\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"old_string\":{\"type\":\"string\"},\"new_string\":{\"type\":\"string\"}},\"required\":[\"path\",\"old_string\",\"new_string\"]}}}";
    tools += ",{\"type\":\"function\",\"function\":{\"name\":\"create_file\",\"description\":\"Create a new text file with the supplied content. Fails if the file already exists. Line breaks are normalized to CRLF.\",\"parameters\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"content\":{\"type\":\"string\"}},\"required\":[\"path\",\"content\"]}}}";
    tools += ",{\"type\":\"function\",\"function\":{\"name\":\"move_file\",\"description\":\"Move or rename a file using paths relative to the harness directory. Fails if the source does not exist or the destination already exists. config.txt and agents.md are blocked.\",\"parameters\":{\"type\":\"object\",\"properties\":{\"source_path\":{\"type\":\"string\"},\"destination_path\":{\"type\":\"string\"}},\"required\":[\"source_path\",\"destination_path\"]}}}";
    tools += ",{\"type\":\"function\",\"function\":{\"name\":\"delete_file\",\"description\":\"Delete a file using a path relative to the harness directory. Use carefully.\",\"parameters\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},\"required\":[\"path\"]}}}";
    tools += ",{\"type\":\"function\",\"function\":{\"name\":\"get_os_version\",\"description\":\"Return the Windows version and guidance for text-file line endings. Call before editing files on legacy Windows.\",\"parameters\":{\"type\":\"object\",\"properties\":{}}}}";
    tools += "]";
    return tools;
}

static std::string buildRequestJson(const std::string &model, const std::string &systemPrompt,
                                    const std::vector<ChatMessage> &messages)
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
    json += toolDefinitionsJson();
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

static bool chatTurn(const std::string &host, int port, const std::string &path,
                     const std::string &apiKey, const std::string &model,
                     const std::string &systemPrompt, std::vector<ChatMessage> &history,
                     const std::string &prompt, std::string &error)
{
    std::vector<ChatMessage> messages = history;
    ChatMessage userMessage;
    userMessage.role = "user";
    userMessage.content = prompt;
    messages.push_back(userMessage);

    for (int round = 0; round < 8; ++round) {
        std::string json = buildRequestJson(model, systemPrompt, messages);
        std::string body;
        int status = 0;
        if (!performRequestJson(host, port, path, apiKey, json, body, status, error)) {
            return false;
        }
        if (status < 200 || status >= 300) {
            if (!body.empty()) {
                writeConsoleText(stderr, body);
                fputc('\n', stderr);
            }
            char statusText[32];
            sprintf(statusText, "%d", status);
            error = "HTTP status ";
            error += statusText;
            error += ".";
            return false;
        }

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
                writeConsoleText(stdout, assistantContent);
                if (assistantContent[assistantContent.size() - 1] != '\n') {
                    fputc('\n', stdout);
                }
            }
            fflush(stdout);
            return true;
        }

        ChatMessage assistantMessage;
        assistantMessage.role = "assistant";
        assistantMessage.rawJson = rawMessage;
        messages.push_back(assistantMessage);
        for (size_t i = 0; i < calls.size(); ++i) {
            printf("[%s]\n", calls[i].name.c_str());
            fflush(stdout);
            std::string result;
            std::string toolError;
            if (!executeHarnessTool(calls[i], result, toolError)) {
                result = toolError;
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

static void readChatInput(std::string &input, bool &quit)
{
    input.clear();
    quit = false;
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
            _getch();
            continue;
        }
        if (c == 8) {
            if (!input.empty()) {
                input.erase(input.size() - 1);
                fputs("\b \b", stdout);
                fflush(stdout);
            }
            continue;
        }
        if (c >= 32 && c != 127) {
            input += (char)c;
            fputc(c, stdout);
            fflush(stdout);
        }
    }
}

int main(int argc, char **argv)
{
    std::string host = "192.168.1.106";
    int port = 9931;
    std::string path = "/v1/chat/completions";
    std::string model;
    std::string apiKey;
    std::string configError;
    if (!loadConfig("config.txt", host, port, path, model, apiKey, configError)) {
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
        fprintf(stderr, "Set api_key in config.txt or OPENAI_API_KEY before running the harness.\n");
        return 2;
    }
    if (model.empty()) {
        fprintf(stderr, "Set model in config.txt, OPENAI_MODEL, or use -m <model>.\n");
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

    std::string systemPrompt;
    std::string agentsError;
    if (!loadSystemPrompt("agents.md", systemPrompt, agentsError)) {
        fprintf(stderr, "%s\n", agentsError.c_str());
        return 2;
    }

    initializeConsole();
    WSADATA wsaData;
    int wsaResult = WSAStartup(MAKEWORD(1, 1), &wsaData);
    if (wsaResult != 0) {
        fprintf(stderr, "WSAStartup failed with error %d.\n", wsaResult);
        restoreConsole();
        return 1;
    }

    std::vector<ChatMessage> history;
    printf("Chat with %s. Press ESC to quit.\n", model.c_str());
    if (!initialPrompt.empty()) {
        std::string error;
        if (!chatTurn(host, port, path, apiKey, model, systemPrompt, history, initialPrompt, error)) {
            fprintf(stderr, "%s\n", error.c_str());
        }
    }

    for (;;) {
        printf("> ");
        fflush(stdout);
        std::string input;
        bool quit = false;
        readChatInput(input, quit);
        if (quit) {
            break;
        }
        if (input.empty()) {
            continue;
        }
        std::string error;
        if (!chatTurn(host, port, path, apiKey, model, systemPrompt, history, input, error)) {
            fprintf(stderr, "%s\n", error.c_str());
        }
    }
    WSACleanup();
    restoreConsole();
    return 0;
}
