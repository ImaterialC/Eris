#pragma once
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace JsonUtils {

    inline void Trim(std::string& s) {
        size_t start = s.find_first_not_of(" \t\r\n");
        if (start == std::string::npos) {
            s.clear();
            return;
        }
        size_t end = s.find_last_not_of(" \t\r\n");
        s = s.substr(start, end - start + 1);
    }

    inline size_t SkipWhitespace(const std::string& str, size_t pos) {
        while (pos < str.size() && std::isspace((unsigned char)str[pos])) {
            ++pos;
        }
        return pos;
    }

    inline bool IsEscapedQuote(const std::string& str, size_t pos) {
        if (pos == 0 || pos >= str.size() || str[pos] != '"') return false;
        size_t count = 0;
        while (pos > 0 && str[pos - 1] == '\\') {
            ++count;
            --pos;
        }
        return (count % 2) != 0;
    }

    // Given the index immediately after an opening '"', returns the index of the closing unescaped '"'.
    inline size_t FindClosingQuote(const std::string& str, size_t contentStart) {
        size_t pos = contentStart;
        while (pos < str.size()) {
            if (str[pos] == '\\') {
                pos += 2;
                continue;
            }
            if (str[pos] == '"') {
                return pos;
            }
            ++pos;
        }
        return std::string::npos;
    }

    // Given the index of an opening brace/bracket (e.g. '{' or '['), returns the index just past its matching close char.
    inline size_t FindMatchingContainerEnd(const std::string& str, size_t openPos, char openCh, char closeCh) {
        if (openPos >= str.size() || str[openPos] != openCh) return std::string::npos;
        int depth = 1;
        bool inStr = false;
        size_t cur = openPos + 1;
        while (cur < str.size() && depth > 0) {
            char c = str[cur];
            if (inStr) {
                if (c == '\\') {
                    cur += 2;
                    continue;
                }
                if (c == '"') {
                    inStr = false;
                }
            } else {
                if (c == '"') {
                    inStr = true;
                } else if (c == openCh) {
                    ++depth;
                } else if (c == closeCh) {
                    --depth;
                }
            }
            ++cur;
        }
        return (depth == 0) ? cur : std::string::npos;
    }

    inline std::string UnescapeString(const std::string& input) {
        std::string out;
        out.reserve(input.size());
        for (size_t i = 0; i < input.size(); ++i) {
            if (input[i] == '\\' && i + 1 < input.size()) {
                char next = input[i + 1];
                if (next == 'n') { out.push_back('\n'); ++i; continue; }
                if (next == 'r') { out.push_back('\r'); ++i; continue; }
                if (next == 't') { out.push_back('\t'); ++i; continue; }
                if (next == '"') { out.push_back('"'); ++i; continue; }
                if (next == '\\') { out.push_back('\\'); ++i; continue; }
                if (next == '/') { out.push_back('/'); ++i; continue; }
                if (next == 'b') { out.push_back('\b'); ++i; continue; }
                if (next == 'f') { out.push_back('\f'); ++i; continue; }
            }
            out.push_back(input[i]);
        }
        return out;
    }

    inline std::string EscapeString(const std::string& input) {
        std::string out;
        out.reserve(input.size() + 16);
        for (unsigned char uc : input) {
            char c = (char)uc;
            if (c == '"') out += "\\\"";
            else if (c == '\\') out += "\\\\";
            else if (c == '\b') out += "\\b";
            else if (c == '\f') out += "\\f";
            else if (c == '\n') out += "\\n";
            else if (c == '\r') out += "\\r";
            else if (c == '\t') out += "\\t";
            else if (uc < 0x20) {
                char buf[8];
                snprintf(buf, sizeof(buf), "\\u%04x", (unsigned int)uc);
                out += buf;
            } else {
                out += c;
            }
        }
        return out;
    }

    // Finds '"key" :' inside a JSON object substring and returns the colon index.
    inline bool FindKeyColon(const std::string& objStr, const std::string& key, size_t& outColonPos) {
        std::string needle = "\"" + key + "\"";
        size_t searchPos = 0;
        while (searchPos < objStr.size()) {
            size_t pos = objStr.find(needle, searchPos);
            if (pos == std::string::npos) return false;
            if (!IsEscapedQuote(objStr, pos)) {
                size_t after = SkipWhitespace(objStr, pos + needle.size());
                if (after < objStr.size() && objStr[after] == ':') {
                    outColonPos = after;
                    return true;
                }
            }
            searchPos = pos + needle.size();
        }
        return false;
    }

    // Returns the index of the first non-whitespace character of the value for "key", or std::string::npos.
    inline size_t FindKeyValuePos(const std::string& objStr, const std::string& key) {
        size_t colon = std::string::npos;
        if (!FindKeyColon(objStr, key, colon)) return std::string::npos;
        size_t valPos = SkipWhitespace(objStr, colon + 1);
        return (valPos < objStr.size()) ? valPos : std::string::npos;
    }

    // Extracts and unescapes a JSON string value for "key", returning "" if missing or not a string.
    inline std::string ExtractStringField(const std::string& objStr, const std::string& key) {
        size_t firstVal = FindKeyValuePos(objStr, key);
        if (firstVal == std::string::npos || objStr[firstVal] != '"') return "";
        size_t endQuote = FindClosingQuote(objStr, firstVal + 1);
        if (endQuote == std::string::npos) return "";
        return UnescapeString(objStr.substr(firstVal + 1, endQuote - firstVal - 1));
    }

    // Extracts a scalar JSON field (string unescaped, or unquoted number/boolean trimmed), returning "" if missing.
    inline std::string ExtractRawField(const std::string& objStr, const std::string& key) {
        size_t firstVal = FindKeyValuePos(objStr, key);
        if (firstVal == std::string::npos) return "";
        if (objStr[firstVal] == '"') {
            size_t endQuote = FindClosingQuote(objStr, firstVal + 1);
            if (endQuote == std::string::npos) return "";
            return UnescapeString(objStr.substr(firstVal + 1, endQuote - firstVal - 1));
        }
        size_t end = objStr.find_first_of(",}]\r\n", firstVal);
        if (end == std::string::npos) end = objStr.size();
        std::string val = objStr.substr(firstVal, end - firstVal);
        Trim(val);
        return val;
    }

    inline bool ExtractIntField(const std::string& objStr, const std::string& key, int32_t& outVal) {
        std::string raw = ExtractRawField(objStr, key);
        if (raw.empty()) return false;
        try {
            outVal = std::stoi(raw);
            return true;
        } catch (...) {
            return false;
        }
    }

    inline bool ExtractUInt32Field(const std::string& objStr, const std::string& key, uint32_t& outVal, int base = 0) {
        std::string raw = ExtractRawField(objStr, key);
        if (raw.empty()) return false;
        try {
            outVal = (uint32_t)std::stoul(raw, nullptr, base);
            return true;
        } catch (...) {
            return false;
        }
    }

    inline bool ExtractFloatField(const std::string& objStr, const std::string& key, float& outVal) {
        std::string raw = ExtractRawField(objStr, key);
        if (raw.empty()) return false;
        try {
            outVal = std::stof(raw);
            return true;
        } catch (...) {
            return false;
        }
    }

    inline std::vector<std::string> ExtractStringArray(const std::string& objStr, const std::string& key) {
        std::vector<std::string> result;
        size_t firstVal = FindKeyValuePos(objStr, key);
        if (firstVal == std::string::npos || objStr[firstVal] != '[') return result;

        size_t bracketClose = FindMatchingContainerEnd(objStr, firstVal, '[', ']');
        if (bracketClose == std::string::npos || bracketClose <= firstVal + 1) return result;
        --bracketClose; // index of ']'

        size_t idx = firstVal + 1;
        while (idx < bracketClose) {
            size_t startQ = objStr.find('"', idx);
            if (startQ == std::string::npos || startQ >= bracketClose) break;
            size_t endQ = FindClosingQuote(objStr, startQ + 1);
            if (endQ == std::string::npos || endQ >= bracketClose) break;
            result.push_back(UnescapeString(objStr.substr(startQ + 1, endQ - startQ - 1)));
            idx = endQ + 1;
        }
        return result;
    }

    struct ValidationResult {
        bool ok = false;
        size_t line = 1;
        size_t col = 1;
        std::string error;

        std::string FormatError() const {
            return "line " + std::to_string(line) + ", col " + std::to_string(col) + ": " + error;
        }
    };

    enum class LoadStatus {
        NotFound,
        Ok,
        Invalid
    };

    namespace Detail {
        class StrictJsonValidator {
        public:
            explicit StrictJsonValidator(const std::string& input, int maxDepth)
                : s_(input), maxDepth_(maxDepth) {
                // Skip optional UTF-8 BOM (EF BB BF) saved by Windows editors like Notepad
                if (s_.size() >= 3 &&
                    (unsigned char)s_[0] == 0xEF &&
                    (unsigned char)s_[1] == 0xBB &&
                    (unsigned char)s_[2] == 0xBF) {
                    i_ = 3;
                }
            }

            bool Validate(char expectedRoot, ValidationResult& out) {
                SkipWs();
                if (i_ >= s_.size()) {
                    return Fail("empty JSON document", out);
                }
                if (expectedRoot != '\0' && s_[i_] != expectedRoot) {
                    return Fail(std::string("expected root '") + expectedRoot + "'", out);
                }
                if (!ParseValue(0, out)) {
                    return false;
                }
                SkipWs();
                if (i_ < s_.size()) {
                    return Fail("unexpected trailing content after JSON root value", out);
                }
                out.ok = true;
                out.line = line_;
                out.col = col_;
                out.error.clear();
                return true;
            }

        private:
            const std::string& s_;
            size_t i_ = 0;
            size_t line_ = 1;
            size_t col_ = 1;
            int maxDepth_ = 128;

            void Advance() {
                unsigned char uc = (unsigned char)s_[i_++];
                if (uc == '\n') {
                    ++line_;
                    col_ = 1;
                } else if ((uc & 0xC0) != 0x80) {
                    ++col_;
                }
            }

            void SkipWs() {
                while (i_ < s_.size()) {
                    char c = s_[i_];
                    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                        Advance();
                    } else {
                        break;
                    }
                }
            }

            bool Fail(const std::string& msg, ValidationResult& out) const {
                out.ok = false;
                out.line = line_;
                out.col = col_;
                out.error = msg;
                return false;
            }

            bool ParseValue(int depth, ValidationResult& out) {
                SkipWs();
                if (i_ >= s_.size()) {
                    return Fail("unexpected end of input", out);
                }
                if (depth > maxDepth_) {
                    return Fail("maximum JSON nesting depth exceeded", out);
                }

                char c = s_[i_];
                if (c == '{') return ParseObject(depth + 1, out);
                if (c == '[') return ParseArray(depth + 1, out);
                if (c == '"') return ParseString(out);
                if (c == 't') return ParseLiteral("true", out);
                if (c == 'f') return ParseLiteral("false", out);
                if (c == 'n') return ParseLiteral("null", out);
                if (c == '-' || (c >= '0' && c <= '9')) return ParseNumber(out);
                return Fail(std::string("unexpected character '") + c + "'", out);
            }

            bool ParseObject(int depth, ValidationResult& out) {
                Advance(); // '{'
                SkipWs();
                if (i_ < s_.size() && s_[i_] == '}') {
                    Advance();
                    return true;
                }
                while (true) {
                    SkipWs();
                    if (i_ >= s_.size()) return Fail("unterminated object", out);
                    if (s_[i_] != '"') return Fail("expected string key in object", out);
                    if (!ParseString(out)) return false;

                    SkipWs();
                    if (i_ >= s_.size() || s_[i_] != ':') {
                        return Fail("expected ':' after object key", out);
                    }
                    Advance(); // ':'

                    if (!ParseValue(depth, out)) return false;

                    SkipWs();
                    if (i_ >= s_.size()) return Fail("unterminated object", out);
                    if (s_[i_] == '}') {
                        Advance();
                        return true;
                    }
                    if (s_[i_] == ',') {
                        Advance();
                        continue;
                    }
                    return Fail("expected ',' or '}' in object", out);
                }
            }

            bool ParseArray(int depth, ValidationResult& out) {
                Advance(); // '['
                SkipWs();
                if (i_ < s_.size() && s_[i_] == ']') {
                    Advance();
                    return true;
                }
                while (true) {
                    if (!ParseValue(depth, out)) return false;

                    SkipWs();
                    if (i_ >= s_.size()) return Fail("unterminated array", out);
                    if (s_[i_] == ']') {
                        Advance();
                        return true;
                    }
                    if (s_[i_] == ',') {
                        Advance();
                        continue;
                    }
                    return Fail("expected ',' or ']' in array", out);
                }
            }

            bool ParseString(ValidationResult& out) {
                Advance(); // '"'
                while (i_ < s_.size()) {
                    unsigned char uc = (unsigned char)s_[i_];
                    if (uc == '"') {
                        Advance();
                        return true;
                    }
                    if (uc < 0x20) {
                        return Fail("unescaped control character inside string", out);
                    }
                    if (uc == '\\') {
                        Advance();
                        if (i_ >= s_.size()) {
                            return Fail("unterminated escape sequence in string", out);
                        }
                        char esc = s_[i_];
                        if (esc == '"' || esc == '\\' || esc == '/' ||
                            esc == 'b' || esc == 'f' || esc == 'n' ||
                            esc == 'r' || esc == 't') {
                            Advance();
                        } else if (esc == 'u') {
                            Advance();
                            for (int k = 0; k < 4; ++k) {
                                if (i_ >= s_.size() || !std::isxdigit((unsigned char)s_[i_])) {
                                    return Fail("invalid \\uXXXX unicode escape", out);
                                }
                                Advance();
                            }
                        } else {
                            return Fail(std::string("invalid escape '\\") + esc + "'", out);
                        }
                    } else {
                        Advance();
                    }
                }
                return Fail("unterminated string", out);
            }

            bool ParseNumber(ValidationResult& out) {
                if (s_[i_] == '-') {
                    Advance();
                }
                if (i_ >= s_.size()) {
                    return Fail("invalid number", out);
                }
                if (s_[i_] == '0') {
                    Advance();
                    if (i_ < s_.size() && std::isdigit((unsigned char)s_[i_])) {
                        return Fail("leading zeros are not allowed in JSON numbers", out);
                    }
                } else if (s_[i_] >= '1' && s_[i_] <= '9') {
                    while (i_ < s_.size() && std::isdigit((unsigned char)s_[i_])) {
                        Advance();
                    }
                } else {
                    return Fail("invalid number", out);
                }

                if (i_ < s_.size() && s_[i_] == '.') {
                    Advance();
                    if (i_ >= s_.size() || !std::isdigit((unsigned char)s_[i_])) {
                        return Fail("expected digit after decimal point", out);
                    }
                    while (i_ < s_.size() && std::isdigit((unsigned char)s_[i_])) {
                        Advance();
                    }
                }

                if (i_ < s_.size() && (s_[i_] == 'e' || s_[i_] == 'E')) {
                    Advance();
                    if (i_ < s_.size() && (s_[i_] == '+' || s_[i_] == '-')) {
                        Advance();
                    }
                    if (i_ >= s_.size() || !std::isdigit((unsigned char)s_[i_])) {
                        return Fail("expected digit in number exponent", out);
                    }
                    while (i_ < s_.size() && std::isdigit((unsigned char)s_[i_])) {
                        Advance();
                    }
                }
                return true;
            }

            bool ParseLiteral(const char* lit, ValidationResult& out) {
                for (const char* p = lit; *p; ++p) {
                    if (i_ >= s_.size() || s_[i_] != *p) {
                        return Fail(std::string("invalid literal (expected '") + lit + "')", out);
                    }
                    Advance();
                }
                return true;
            }
        };
    }

    inline bool ValidateJson(const std::string& content, ValidationResult* outResult = nullptr,
                             char expectedRoot = '\0', int maxDepth = 128) {
        ValidationResult local;
        Detail::StrictJsonValidator validator(content, maxDepth);
        bool ok = validator.Validate(expectedRoot, local);
        if (outResult) {
            *outResult = local;
        }
        return ok;
    }

    inline bool QuarantineCorruptFile(const std::string& filePath, std::string* outCorruptPath = nullptr) {
        if (filePath.empty()) return false;
        std::string corruptPath = filePath + ".corrupt";
        std::error_code ec;
        std::filesystem::remove(corruptPath, ec);
        ec.clear();
        std::filesystem::rename(filePath, corruptPath, ec);
        if (ec) {
            if (std::rename(filePath.c_str(), corruptPath.c_str()) != 0) {
                return false;
            }
        }
        if (outCorruptPath) {
            *outCorruptPath = corruptPath;
        }
        return true;
    }

    inline LoadStatus LoadValidatedJsonFile(const std::string& filePath, std::string& outContent,
                                            std::string* outError = nullptr, char expectedRoot = '{',
                                            bool quarantineOnError = true) {
        outContent.clear();
        {
            std::ifstream file(filePath, std::ios::binary);
            if (!file.is_open()) {
                return LoadStatus::NotFound;
            }
            std::ostringstream ss;
            ss << file.rdbuf();
            outContent = ss.str();
        } // Close handle before potential rename

        ValidationResult vr;
        if (!ValidateJson(outContent, &vr, expectedRoot)) {
            outContent.clear();
            bool renamed = quarantineOnError && QuarantineCorruptFile(filePath);
            if (outError) {
                *outError = vr.FormatError() + (renamed ? " (renamed to .corrupt)" : " (rename failed)");
            }
            return LoadStatus::Invalid;
        }

        if (outError) outError->clear();
        return LoadStatus::Ok;
    }

}
