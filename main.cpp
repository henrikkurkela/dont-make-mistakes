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

struct ChatMessage
{
    std::string role;
    std::string content;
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

static std::string buildRequestJson(const std::string &model, const std::string &systemPrompt,
                                    const std::vector<ChatMessage> &history, const std::string &prompt)
{
    std::string json = "{\"model\":\"";
    json += jsonEscape(model);
    json += "\",\"messages\":[";
    if (!systemPrompt.empty()) {
        json += "{\"role\":\"system\",\"content\":\"";
        json += jsonEscape(systemPrompt);
        json += "\"},";
    }
    for (size_t i = 0; i < history.size(); ++i) {
        json += "{\"role\":\"";
        json += jsonEscape(history[i].role);
        json += "\",\"content\":\"";
        json += jsonEscape(history[i].content);
        json += "\"},";
    }
    json += "{\"role\":\"user\",\"content\":\"";
    json += jsonEscape(prompt);
    json += "\"}],\"stream\":false}";
    return json;
}

static std::string makeSocketError(const char *operation, int errorCode)
{
    char text[160];
    sprintf(text, "%s (Winsock error %d).", operation, errorCode);
    return std::string(text);
}

static bool performRequest(const std::string &host, int port, const std::string &path,
                           const std::string &apiKey, const std::string &model,
                           const std::string &systemPrompt, const std::vector<ChatMessage> &history,
                           const std::string &prompt, std::string &responseBody, int &status, std::string &error)
{
    std::string json = buildRequestJson(model, systemPrompt, history, prompt);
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
    std::string body;
    int status = 0;
    if (!performRequest(host, port, path, apiKey, model, systemPrompt, history, prompt, body, status, error)) {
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

    std::string assistantContent;
    if (!extractAssistantContent(body, assistantContent)) {
        assistantContent = body;
    }

    ChatMessage userMessage;
    userMessage.role = "user";
    userMessage.content = prompt;
    history.push_back(userMessage);
    ChatMessage assistantMessage;
    assistantMessage.role = "assistant";
    assistantMessage.content = assistantContent;
    history.push_back(assistantMessage);

    if (!assistantContent.empty()) {
        writeConsoleText(stdout, assistantContent);
        if (assistantContent[assistantContent.size() - 1] != '\n') {
            fputc('\n', stdout);
        }
    }
    fflush(stdout);
    return true;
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
