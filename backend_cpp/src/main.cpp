#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <optional>
#include <random>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <crow.h>
#include <crow/multipart.h>
#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <tinyxml2.h>
#include <zip.h>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

const std::unordered_set<std::string> kTextExtensions = {
    ".txt",      ".md",     ".markdown", ".html", ".htm", ".csv", ".tsv",
    ".json",     ".jsonl",  ".xml",      ".yaml", ".yml", ".ini", ".cfg",
    ".conf",     ".log",    ".rst",      ".sql",  ".py",  ".js",  ".ts",
    ".java",     ".c",      ".cpp",      ".go",   ".rs",  ".sh",
};

const std::unordered_set<std::string> kAllowedExtensions = {
    ".txt",      ".md",     ".markdown", ".html", ".htm",  ".csv", ".tsv",
    ".json",     ".jsonl",  ".xml",      ".yaml", ".yml",  ".ini", ".cfg",
    ".conf",     ".log",    ".rst",      ".sql",  ".py",   ".js",  ".ts",
    ".java",     ".c",      ".cpp",      ".go",   ".rs",   ".sh",  ".pdf",
    ".doc",      ".docx",   ".epub",
};

std::string to_lower_ascii(std::string input) {
    std::transform(input.begin(), input.end(), input.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return input;
}

std::string ltrim(std::string s) {
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), [](unsigned char ch) { return !std::isspace(ch); }));
    return s;
}

std::string rtrim(std::string s) {
    s.erase(std::find_if(s.rbegin(), s.rend(), [](unsigned char ch) { return !std::isspace(ch); }).base(), s.end());
    return s;
}

std::string trim(std::string s) {
    return rtrim(ltrim(std::move(s)));
}

std::string shell_escape(const std::string &value) {
    std::string escaped = "'";
    for (char c : value) {
        if (c == '\'') {
            escaped += "'\\''";
        } else {
            escaped.push_back(c);
        }
    }
    escaped += "'";
    return escaped;
}

struct CommandResult {
    int exit_code;
    std::string output;
};

CommandResult run_command_capture(const std::string &command) {
    std::array<char, 4096> buffer{};
    std::string result;

    FILE *pipe = popen(command.c_str(), "r");
    if (!pipe) {
        throw std::runtime_error("无法执行系统命令");
    }

    while (fgets(buffer.data(), static_cast<int>(buffer.size()), pipe) != nullptr) {
        result.append(buffer.data());
    }

    int status = pclose(pipe);
    int exit_code = WEXITSTATUS(status);
    return {exit_code, result};
}

bool command_exists(const std::string &cmd) {
    const std::string check = "command -v " + cmd + " >/dev/null 2>&1";
    return std::system(check.c_str()) == 0;
}

std::string read_file_all(const fs::path &path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("无法读取文件: " + path.string());
    }
    std::ostringstream ss;
    ss << input.rdbuf();
    return ss.str();
}

void write_file_all(const fs::path &path, const std::string &content) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) {
        throw std::runtime_error("无法写入文件: " + path.string());
    }
    output << content;
}

std::string safe_filename(const std::string &name) {
    std::string trimmed = trim(name);
    if (trimmed.empty()) {
        return "document";
    }

    std::string out;
    out.reserve(trimmed.size());
    for (unsigned char c : trimmed) {
        if (std::isalnum(c) || c == '_' || c == '-' || c == '.') {
            out.push_back(static_cast<char>(c));
        } else if (c >= 128) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('_');
        }
    }

    if (out.empty()) {
        return "document";
    }
    return out;
}

std::string random_hex_id(std::size_t length = 32) {
    static thread_local std::mt19937_64 rng{std::random_device{}()};
    static constexpr char kHex[] = "0123456789abcdef";
    std::uniform_int_distribution<int> dist(0, 15);

    std::string id;
    id.reserve(length);
    for (std::size_t i = 0; i < length; ++i) {
        id.push_back(kHex[dist(rng)]);
    }
    return id;
}

bool utf8_decode_at(const std::string &s, std::size_t i, uint32_t &cp, std::size_t &len) {
    unsigned char c0 = static_cast<unsigned char>(s[i]);
    if (c0 < 0x80) {
        cp = c0;
        len = 1;
        return true;
    }
    if ((c0 >> 5) == 0x6 && i + 1 < s.size()) {
        unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
        if ((c1 & 0xC0) != 0x80) return false;
        cp = ((c0 & 0x1F) << 6) | (c1 & 0x3F);
        len = 2;
        return true;
    }
    if ((c0 >> 4) == 0xE && i + 2 < s.size()) {
        unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
        unsigned char c2 = static_cast<unsigned char>(s[i + 2]);
        if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80) return false;
        cp = ((c0 & 0x0F) << 12) | ((c1 & 0x3F) << 6) | (c2 & 0x3F);
        len = 3;
        return true;
    }
    if ((c0 >> 3) == 0x1E && i + 3 < s.size()) {
        unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
        unsigned char c2 = static_cast<unsigned char>(s[i + 2]);
        unsigned char c3 = static_cast<unsigned char>(s[i + 3]);
        if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 || (c3 & 0xC0) != 0x80) return false;
        cp = ((c0 & 0x07) << 18) | ((c1 & 0x3F) << 12) | ((c2 & 0x3F) << 6) | (c3 & 0x3F);
        len = 4;
        return true;
    }
    return false;
}

void append_utf8_codepoint(std::string &out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

std::string sanitize_utf8(const std::string &input) {
    std::string out;
    out.reserve(input.size());

    std::size_t i = 0;
    while (i < input.size()) {
        uint32_t cp = 0;
        std::size_t len = 0;
        if (utf8_decode_at(input, i, cp, len)) {
            if (cp == 0) {
                ++i;
                continue;
            }
            append_utf8_codepoint(out, cp);
            i += len;
        } else {
            append_utf8_codepoint(out, 0xFFFD);
            ++i;
        }
    }
    return out;
}

void sanitize_json_strings(json &value) {
    if (value.is_string()) {
        value = sanitize_utf8(value.get<std::string>());
        return;
    }
    if (value.is_array()) {
        for (auto &item : value) {
            sanitize_json_strings(item);
        }
        return;
    }
    if (value.is_object()) {
        for (auto &item : value.items()) {
            sanitize_json_strings(item.value());
        }
    }
}

std::vector<std::string> tokenize(const std::string &text) {
    std::vector<std::string> tokens;
    std::vector<std::string> cjk_stream;
    std::size_t i = 0;

    while (i < text.size()) {
        unsigned char c = static_cast<unsigned char>(text[i]);
        if (c < 0x80 && (std::isalnum(c) || c == '_')) {
            std::size_t start = i;
            while (i < text.size()) {
                unsigned char cc = static_cast<unsigned char>(text[i]);
                if (cc < 0x80 && (std::isalnum(cc) || cc == '_')) {
                    ++i;
                } else {
                    break;
                }
            }
            tokens.push_back(to_lower_ascii(text.substr(start, i - start)));
            cjk_stream.clear();
            continue;
        }

        uint32_t codepoint = 0;
        std::size_t len = 0;
        if (utf8_decode_at(text, i, codepoint, len)) {
            if (codepoint >= 0x4E00 && codepoint <= 0x9FFF) {
                std::string ch = text.substr(i, len);
                tokens.push_back(ch);
                cjk_stream.push_back(ch);

                if (cjk_stream.size() >= 2) {
                    const std::string &prev = cjk_stream[cjk_stream.size() - 2];
                    const std::string &curr = cjk_stream[cjk_stream.size() - 1];
                    tokens.push_back(prev + curr);
                }
            } else {
                cjk_stream.clear();
            }
            i += len;
        } else {
            cjk_stream.clear();
            ++i;
        }
    }

    return tokens;
}

std::vector<std::string> split_chunks(const std::string &text, int chunk_size, int overlap) {
    std::string cleaned = sanitize_utf8(trim(text));
    if (cleaned.empty()) {
        return {};
    }

    std::vector<std::size_t> codepoint_offsets;
    codepoint_offsets.reserve(cleaned.size() + 1);
    codepoint_offsets.push_back(0);

    std::size_t i = 0;
    while (i < cleaned.size()) {
        uint32_t cp = 0;
        std::size_t len = 0;
        if (utf8_decode_at(cleaned, i, cp, len)) {
            i += len;
        } else {
            ++i;
        }
        codepoint_offsets.push_back(i);
    }

    int total_codepoints = static_cast<int>(codepoint_offsets.size()) - 1;
    if (total_codepoints <= chunk_size) {
        return {cleaned};
    }

    int step = std::max(1, chunk_size - overlap);
    std::vector<std::string> chunks;
    for (int start_cp = 0; start_cp < total_codepoints; start_cp += step) {
        int end_cp = std::min(start_cp + chunk_size, total_codepoints);

        std::size_t byte_start = codepoint_offsets[static_cast<std::size_t>(start_cp)];
        std::size_t byte_end = codepoint_offsets[static_cast<std::size_t>(end_cp)];
        std::string piece = trim(cleaned.substr(byte_start, byte_end - byte_start));
        if (!piece.empty()) {
            chunks.push_back(std::move(piece));
        }
    }
    return chunks;
}

std::string replace_all(std::string s, const std::string &from, const std::string &to) {
    if (from.empty()) return s;
    std::size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.length(), to);
        pos += to.length();
    }
    return s;
}

std::string strip_markup_to_text(const std::string &markup) {
    std::string text = markup;

    text = std::regex_replace(text, std::regex("<script[\\s\\S]*?</script>", std::regex::icase), " ");
    text = std::regex_replace(text, std::regex("<style[\\s\\S]*?</style>", std::regex::icase), " ");
    text = std::regex_replace(text, std::regex("<[^>]+>"), " ");

    text = replace_all(text, "&nbsp;", " ");
    text = replace_all(text, "&lt;", "<");
    text = replace_all(text, "&gt;", ">");
    text = replace_all(text, "&amp;", "&");
    text = replace_all(text, "&quot;", "\"");
    text = replace_all(text, "&#39;", "'");

    text = std::regex_replace(text, std::regex("[ \\t\\r\\f\\v]+"), " ");
    text = std::regex_replace(text, std::regex("\\n{3,}"), "\n\n");
    return trim(text);
}

std::string normalize_zip_path(const std::string &base, const std::string &relative_path) {
    fs::path base_parent = fs::path(base).parent_path();
    fs::path combined = base_parent / relative_path;
    std::string normalized = combined.generic_string();
    while (normalized.rfind("./", 0) == 0) {
        normalized = normalized.substr(2);
    }
    return normalized;
}

bool ends_with(const std::string &value, const std::string &suffix) {
    if (suffix.size() > value.size()) return false;
    return std::equal(suffix.rbegin(), suffix.rend(), value.rbegin());
}

std::string lower_ext(const fs::path &path) {
    return to_lower_ascii(path.extension().string());
}

bool looks_like_text_file(const fs::path &path) {
    return kTextExtensions.count(lower_ext(path)) > 0;
}

bool is_supported_file(const fs::path &path) {
    std::string ext = lower_ext(path);
    return kAllowedExtensions.count(ext) > 0 || looks_like_text_file(path);
}

std::optional<std::string> zip_read_entry(zip_t *archive, const std::string &entry_name) {
    zip_file_t *zf = zip_fopen(archive, entry_name.c_str(), 0);
    if (!zf) {
        return std::nullopt;
    }

    std::string data;
    std::array<char, 4096> buffer{};
    while (true) {
        zip_int64_t n = zip_fread(zf, buffer.data(), buffer.size());
        if (n < 0) {
            zip_fclose(zf);
            return std::nullopt;
        }
        if (n == 0) break;
        data.append(buffer.data(), static_cast<std::size_t>(n));
    }

    zip_fclose(zf);
    return data;
}

bool xml_name_matches(const char *name, const std::string &target) {
    if (!name) return false;
    std::string n = name;
    if (n == target) return true;
    auto pos = n.find(':');
    if (pos != std::string::npos) {
        return n.substr(pos + 1) == target;
    }
    return false;
}

tinyxml2::XMLElement *find_first_element_by_name(tinyxml2::XMLElement *root, const std::string &name) {
    if (!root) return nullptr;
    if (xml_name_matches(root->Name(), name)) {
        return root;
    }
    for (auto *child = root->FirstChildElement(); child != nullptr; child = child->NextSiblingElement()) {
        if (auto *found = find_first_element_by_name(child, name)) {
            return found;
        }
    }
    return nullptr;
}

std::string extract_text_from_pdf(const fs::path &path) {
    if (!command_exists("pdftotext")) {
        throw std::runtime_error("缺少 pdftotext，请先安装 brew install poppler");
    }
    std::string cmd = "pdftotext -q " + shell_escape(path.string()) + " - 2>/dev/null";
    CommandResult res = run_command_capture(cmd);
    std::string output = sanitize_utf8(trim(res.output));
    if (output.empty()) {
        throw std::runtime_error("PDF 未提取到可用文本");
    }
    return output;
}

std::string extract_text_from_doc(const fs::path &path) {
    if (!command_exists("antiword")) {
        throw std::runtime_error("DOC 需系统安装 antiword 才能解析");
    }
    std::string cmd = "antiword " + shell_escape(path.string()) + " 2>&1";
    CommandResult res = run_command_capture(cmd);
    if (res.exit_code != 0) {
        throw std::runtime_error("DOC 解析失败: " + trim(res.output));
    }
    std::string output = sanitize_utf8(trim(res.output));
    if (output.empty()) {
        throw std::runtime_error("DOC 未提取到可用文本");
    }
    return output;
}

std::string extract_text_from_docx(const fs::path &path) {
    int err = 0;
    zip_t *archive = zip_open(path.c_str(), ZIP_RDONLY, &err);
    if (!archive) {
        throw std::runtime_error("DOCX 打开失败");
    }

    auto document_xml = zip_read_entry(archive, "word/document.xml");
    zip_close(archive);
    if (!document_xml.has_value()) {
        throw std::runtime_error("DOCX 缺少 word/document.xml");
    }

    std::string text = sanitize_utf8(strip_markup_to_text(document_xml.value()));
    if (text.empty()) {
        throw std::runtime_error("DOCX 未提取到可用文本");
    }
    return text;
}

std::string extract_text_from_epub(const fs::path &path) {
    int err = 0;
    zip_t *archive = zip_open(path.c_str(), ZIP_RDONLY, &err);
    if (!archive) {
        throw std::runtime_error("EPUB 打开失败");
    }

    auto container_xml = zip_read_entry(archive, "META-INF/container.xml");
    if (!container_xml.has_value()) {
        zip_close(archive);
        throw std::runtime_error("EPUB 缺少 META-INF/container.xml");
    }

    tinyxml2::XMLDocument container_doc;
    if (container_doc.Parse(container_xml->c_str(), container_xml->size()) != tinyxml2::XML_SUCCESS) {
        zip_close(archive);
        throw std::runtime_error("EPUB container.xml 解析失败");
    }

    tinyxml2::XMLElement *rootfile = find_first_element_by_name(container_doc.RootElement(), "rootfile");
    if (!rootfile) {
        zip_close(archive);
        throw std::runtime_error("EPUB 缺少 rootfile 信息");
    }

    const char *opf_path_c = rootfile->Attribute("full-path");
    if (!opf_path_c || std::string(opf_path_c).empty()) {
        zip_close(archive);
        throw std::runtime_error("EPUB rootfile 路径为空");
    }
    std::string opf_path = opf_path_c;

    auto opf_xml = zip_read_entry(archive, opf_path);
    if (!opf_xml.has_value()) {
        zip_close(archive);
        throw std::runtime_error("EPUB OPF 文件不存在");
    }

    tinyxml2::XMLDocument opf_doc;
    if (opf_doc.Parse(opf_xml->c_str(), opf_xml->size()) != tinyxml2::XML_SUCCESS) {
        zip_close(archive);
        throw std::runtime_error("EPUB OPF 解析失败");
    }

    std::unordered_map<std::string, std::string> manifest_by_id;
    tinyxml2::XMLElement *manifest = find_first_element_by_name(opf_doc.RootElement(), "manifest");
    if (manifest) {
        for (auto *item = manifest->FirstChildElement(); item != nullptr; item = item->NextSiblingElement()) {
            if (!xml_name_matches(item->Name(), "item")) continue;
            const char *item_id = item->Attribute("id");
            const char *href = item->Attribute("href");
            if (item_id && href && std::string(item_id).size() && std::string(href).size()) {
                manifest_by_id[item_id] = normalize_zip_path(opf_path, href);
            }
        }
    }

    std::vector<std::string> spine_paths;
    tinyxml2::XMLElement *spine = find_first_element_by_name(opf_doc.RootElement(), "spine");
    if (spine) {
        for (auto *itemref = spine->FirstChildElement(); itemref != nullptr; itemref = itemref->NextSiblingElement()) {
            if (!xml_name_matches(itemref->Name(), "itemref")) continue;
            const char *idref = itemref->Attribute("idref");
            if (!idref) continue;
            auto it = manifest_by_id.find(idref);
            if (it != manifest_by_id.end()) {
                spine_paths.push_back(it->second);
            }
        }
    }

    if (spine_paths.empty()) {
        zip_int64_t count = zip_get_num_entries(archive, 0);
        for (zip_uint64_t i = 0; i < static_cast<zip_uint64_t>(count); ++i) {
            const char *entry_name = zip_get_name(archive, i, 0);
            if (!entry_name) continue;
            std::string lower = to_lower_ascii(entry_name);
            if (ends_with(lower, ".xhtml") || ends_with(lower, ".html") || ends_with(lower, ".htm")) {
                spine_paths.emplace_back(entry_name);
            }
        }
    }

    std::vector<std::string> text_parts;
    for (const auto &internal_path : spine_paths) {
        auto markup = zip_read_entry(archive, internal_path);
        if (!markup.has_value()) continue;
        std::string part = sanitize_utf8(strip_markup_to_text(markup.value()));
        if (!part.empty()) {
            text_parts.push_back(std::move(part));
        }
    }

    zip_close(archive);

    if (text_parts.empty()) {
        throw std::runtime_error("EPUB 未提取到可用文本");
    }

    std::ostringstream joined;
    for (std::size_t i = 0; i < text_parts.size(); ++i) {
        if (i > 0) joined << "\n\n";
        joined << text_parts[i];
    }
    return sanitize_utf8(joined.str());
}

std::string extract_text_from_path(const fs::path &path) {
    std::string ext = lower_ext(path);

    if (ext == ".pdf") {
        return extract_text_from_pdf(path);
    }
    if (ext == ".docx") {
        return extract_text_from_docx(path);
    }
    if (ext == ".doc") {
        return extract_text_from_doc(path);
    }
    if (ext == ".epub") {
        return extract_text_from_epub(path);
    }

    if (looks_like_text_file(path)) {
        std::string content = read_file_all(path);
        content.erase(std::remove(content.begin(), content.end(), '\0'), content.end());
        return sanitize_utf8(trim(content));
    }

    throw std::runtime_error("不支持的文件类型: " + path.filename().string());
}

struct ChunkDoc {
    std::string text;
    std::vector<std::string> tokens;
    std::unordered_map<std::string, int> tf;
};

class SimpleRAGStore {
public:
    void clear() {
        docs_.clear();
        doc_freq_.clear();
        avg_doc_len_ = 0.0;
    }

    int index_documents(const std::vector<std::string> &documents, int chunk_size = 500, int overlap = 80) {
        clear();

        for (const auto &doc : documents) {
            for (const auto &chunk : split_chunks(doc, chunk_size, overlap)) {
                auto tokens = tokenize(chunk);
                if (tokens.empty()) continue;

                std::unordered_map<std::string, int> tf;
                for (const auto &t : tokens) {
                    ++tf[t];
                }
                docs_.push_back(ChunkDoc{chunk, std::move(tokens), std::move(tf)});
            }
        }

        if (docs_.empty()) {
            return 0;
        }

        for (const auto &doc : docs_) {
            std::unordered_set<std::string> uniq(doc.tokens.begin(), doc.tokens.end());
            for (const auto &t : uniq) {
                ++doc_freq_[t];
            }
        }

        std::size_t total_len = 0;
        for (const auto &doc : docs_) {
            total_len += doc.tokens.size();
        }
        avg_doc_len_ = static_cast<double>(total_len) / static_cast<double>(docs_.size());

        return static_cast<int>(docs_.size());
    }

    std::vector<std::string> retrieve(const std::string &query, int top_k = 4) const {
        if (docs_.empty()) {
            return {};
        }

        auto q_tokens = tokenize(query);
        if (q_tokens.empty()) {
            return {};
        }

        const double k1 = 1.5;
        const double b = 0.75;

        std::vector<std::pair<int, double>> scored;
        for (int i = 0; i < static_cast<int>(docs_.size()); ++i) {
            const auto &doc = docs_[i];
            double score = 0.0;
            double doc_len = static_cast<double>(doc.tokens.size());

            for (const auto &token : q_tokens) {
                auto it = doc.tf.find(token);
                if (it == doc.tf.end()) continue;

                int tf = it->second;
                double idf = this->idf(token);
                double numerator = static_cast<double>(tf) * (k1 + 1.0);
                double denominator = static_cast<double>(tf) + k1 * (1.0 - b + b * doc_len / std::max(avg_doc_len_, 1e-6));
                score += idf * (numerator / denominator);
            }

            if (score > 0.0) {
                scored.push_back({i, score});
            }
        }

        if (scored.empty()) {
            return {};
        }

        std::sort(scored.begin(), scored.end(), [](const auto &a, const auto &b) {
            return a.second > b.second;
        });

        std::vector<std::string> out;
        int limit = std::min(top_k, static_cast<int>(scored.size()));
        out.reserve(limit);
        for (int i = 0; i < limit; ++i) {
            out.push_back(docs_[scored[i].first].text);
        }
        return out;
    }

    std::size_t chunk_count() const {
        return docs_.size();
    }

private:
    double idf(const std::string &token) const {
        double n_docs = static_cast<double>(docs_.size());
        double freq = 0.0;
        auto it = doc_freq_.find(token);
        if (it != doc_freq_.end()) {
            freq = static_cast<double>(it->second);
        }
        return std::log(1.0 + (n_docs - freq + 0.5) / (freq + 0.5));
    }

    std::vector<ChunkDoc> docs_;
    std::unordered_map<std::string, int> doc_freq_;
    double avg_doc_len_{0.0};
};

struct StoredDocument {
    std::string id;
    std::string name;
    std::string path;
    std::size_t size;
};

struct AppState {
    fs::path base_dir;
    fs::path docs_dir;
    fs::path uploads_dir;
    fs::path metadata_file;

    mutable std::mutex mu;
    SimpleRAGStore rag;
};

bool has_data_dirs(const fs::path &p) {
    return fs::exists(p / "docs") && fs::exists(p / "uploads");
}

fs::path detect_base_dir(const char *argv0) {
    fs::path cwd = fs::current_path();

    if (argv0 != nullptr && std::string(argv0).size() > 0) {
        try {
            fs::path exe_path(argv0);
            if (exe_path.is_relative()) {
                exe_path = cwd / exe_path;
            }
            exe_path = fs::weakly_canonical(exe_path);

            fs::path exe_dir = exe_path.parent_path();
            if (exe_dir.filename() == "bin") {
                fs::path parent = exe_dir.parent_path();
                if (!parent.empty()) {
                    return parent;
                }
            }
            if (has_data_dirs(exe_dir)) {
                return exe_dir;
            }
            if (has_data_dirs(exe_dir.parent_path())) {
                return exe_dir.parent_path();
            }
            if (has_data_dirs(exe_dir.parent_path() / "backend_cpp")) {
                return exe_dir.parent_path() / "backend_cpp";
            }
        } catch (...) {
        }
    }

    fs::path probe = cwd;
    while (true) {
        if (has_data_dirs(probe)) {
            return probe;
        }
        if (has_data_dirs(probe / "backend_cpp")) {
            return probe / "backend_cpp";
        }

        fs::path parent = probe.parent_path();
        if (parent == probe || parent.empty()) {
            break;
        }
        probe = parent;
    }

    return cwd;
}

std::vector<StoredDocument> load_stored_documents(const AppState &state) {
    if (!fs::exists(state.metadata_file)) {
        return {};
    }

    try {
        auto content = read_file_all(state.metadata_file);
        auto arr = json::parse(content);
        if (!arr.is_array()) {
            return {};
        }

        std::vector<StoredDocument> docs;
        for (const auto &item : arr) {
            docs.push_back(StoredDocument{
                item.value("id", ""),
                item.value("name", ""),
                item.value("path", ""),
                item.value("size", static_cast<std::size_t>(0)),
            });
        }
        return docs;
    } catch (...) {
        return {};
    }
}

void save_stored_documents(const AppState &state, const std::vector<StoredDocument> &documents) {
    json arr = json::array();
    for (const auto &doc : documents) {
        arr.push_back({
            {"id", doc.id},
            {"name", doc.name},
            {"path", doc.path},
            {"size", doc.size},
        });
    }
    write_file_all(state.metadata_file, arr.dump(2));
}

void migrate_legacy_bin_uploads_if_needed(const AppState &state) {
    fs::path legacy_uploads_dir = state.base_dir / "bin" / "uploads";
    fs::path legacy_metadata = legacy_uploads_dir / "metadata.json";
    if (!fs::exists(legacy_metadata)) {
        return;
    }

    auto current_docs = load_stored_documents(state);
    std::unordered_set<std::string> existing_ids;
    for (const auto &doc : current_docs) {
        existing_ids.insert(doc.id);
    }

    std::vector<StoredDocument> legacy_docs;
    try {
        auto content = read_file_all(legacy_metadata);
        auto arr = json::parse(content);
        if (arr.is_array()) {
            for (const auto &item : arr) {
                legacy_docs.push_back(StoredDocument{
                    item.value("id", ""),
                    item.value("name", ""),
                    item.value("path", ""),
                    item.value("size", static_cast<std::size_t>(0)),
                });
            }
        }
    } catch (...) {
        return;
    }

    bool changed = false;
    for (auto &doc : legacy_docs) {
        if (doc.id.empty() || existing_ids.count(doc.id) > 0) {
            continue;
        }

        fs::path old_path(doc.path);
        if (!fs::exists(old_path)) {
            fs::path fallback = legacy_uploads_dir / fs::path(doc.path).filename();
            if (fs::exists(fallback)) {
                old_path = fallback;
            }
        }
        if (!fs::exists(old_path)) {
            continue;
        }

        fs::path new_path = state.uploads_dir / old_path.filename();
        try {
            if (!fs::exists(new_path)) {
                fs::rename(old_path, new_path);
            }
        } catch (...) {
            try {
                fs::copy_file(old_path, new_path, fs::copy_options::overwrite_existing);
                fs::remove(old_path);
            } catch (...) {
                continue;
            }
        }

        doc.path = new_path.string();
        current_docs.push_back(doc);
        existing_ids.insert(doc.id);
        changed = true;
    }

    if (changed) {
        save_stored_documents(state, current_docs);
    }
}

std::vector<std::string> load_local_documents(const AppState &state) {
    std::vector<std::string> documents;
    if (!fs::exists(state.docs_dir)) {
        return documents;
    }

    for (auto it = fs::recursive_directory_iterator(state.docs_dir); it != fs::recursive_directory_iterator(); ++it) {
        if (!it->is_regular_file()) continue;
        const auto &path = it->path();
        if (!is_supported_file(path)) continue;

        try {
            auto text = extract_text_from_path(path);
            if (!trim(text).empty()) {
                documents.push_back(std::move(text));
            }
        } catch (...) {
            continue;
        }
    }

    return documents;
}

int rebuild_index(AppState &state) {
    auto all_contents = load_local_documents(state);
    auto docs = load_stored_documents(state);

    for (const auto &doc : docs) {
        fs::path path(doc.path);
        if (!fs::exists(path)) continue;

        try {
            auto text = extract_text_from_path(path);
            if (!trim(text).empty()) {
                all_contents.push_back(std::move(text));
            }
        } catch (...) {
            continue;
        }
    }

    return state.rag.index_documents(all_contents);
}

size_t curl_write_cb(void *contents, size_t size, size_t nmemb, void *userp) {
    std::size_t total = size * nmemb;
    auto *buffer = static_cast<std::string *>(userp);
    buffer->append(static_cast<char *>(contents), total);
    return total;
}

std::string chat_completion(
    const std::string &base_url,
    const std::string &api_key,
    const std::string &model,
    double temperature,
    const json &messages
) {
    std::string url = base_url;
    while (!url.empty() && url.back() == '/') {
        url.pop_back();
    }
    url += "/chat/completions";

    json payload = {
        {"model", model},
        {"messages", messages},
        {"temperature", temperature},
    };
    sanitize_json_strings(payload);
    std::string payload_str = payload.dump();

    CURL *curl = curl_easy_init();
    if (!curl) {
        throw std::runtime_error("初始化 curl 失败");
    }

    struct curl_slist *headers = nullptr;
    std::string auth = "Authorization: Bearer " + api_key;
    headers = curl_slist_append(headers, "Content-Type: application/json");
    headers = curl_slist_append(headers, auth.c_str());

    std::string response_body;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload_str.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, payload_str.size());
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 120L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response_body);

    CURLcode rc = curl_easy_perform(curl);
    long http_status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_status);

    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (rc != CURLE_OK) {
        throw std::runtime_error(std::string("网络请求失败: ") + curl_easy_strerror(rc));
    }

    if (http_status >= 400) {
        throw std::runtime_error("模型服务返回错误: HTTP " + std::to_string(http_status) + " " + response_body);
    }

    json data = json::parse(response_body);
    if (!data.contains("choices") || !data["choices"].is_array() || data["choices"].empty()) {
        throw std::runtime_error("模型返回缺少 choices");
    }

    const auto &message = data["choices"][0]["message"];
    const auto &content = message["content"];

    if (content.is_string()) {
        return sanitize_utf8(trim(content.get<std::string>()));
    }

    if (content.is_array()) {
        std::ostringstream joined;
        bool first = true;
        for (const auto &part : content) {
            if (part.is_object() && part.value("type", "") == "text") {
                if (!first) joined << "\n";
                joined << part.value("text", "");
                first = false;
            }
        }
        return sanitize_utf8(trim(joined.str()));
    }

    return sanitize_utf8(trim(content.dump()));
}

void add_cors_headers(crow::response &res);

struct CorsMiddleware {
    struct context {};

    void before_handle(crow::request &req, crow::response &res, context &) {
        if (req.method == crow::HTTPMethod::Options) {
            res.code = 204;
            add_cors_headers(res);
            res.end();
        }
    }

    void after_handle(crow::request &, crow::response &res, context &) {
        add_cors_headers(res);
    }
};

crow::response make_json_response(int status, const json &body) {
    json safe_body = body;
    sanitize_json_strings(safe_body);

    crow::response res;
    res.code = status;
    res.set_header("Content-Type", "application/json; charset=utf-8");
    res.body = safe_body.dump();
    add_cors_headers(res);
    return res;
}

void add_cors_headers(crow::response &res) {
    res.set_header("Access-Control-Allow-Origin", "*");
    res.set_header("Access-Control-Allow-Methods", "GET, POST, DELETE, OPTIONS");
    res.set_header("Access-Control-Allow-Headers", "Content-Type, Authorization");
}

}  // namespace

int main(int argc, char **argv) {
    curl_global_init(CURL_GLOBAL_DEFAULT);

    AppState state;
    state.base_dir = detect_base_dir(argc > 0 ? argv[0] : nullptr);
    state.docs_dir = state.base_dir / "docs";
    state.uploads_dir = state.base_dir / "uploads";
    state.metadata_file = state.uploads_dir / "metadata.json";

    fs::create_directories(state.docs_dir);
    fs::create_directories(state.uploads_dir);
    if (!fs::exists(state.metadata_file)) {
        write_file_all(state.metadata_file, "[]\n");
    }

    migrate_legacy_bin_uploads_if_needed(state);

    {
        std::lock_guard<std::mutex> lk(state.mu);
        rebuild_index(state);
    }

    crow::App<CorsMiddleware> app;

    CROW_ROUTE(app, "/api/health")([&state]() {
        std::lock_guard<std::mutex> lk(state.mu);
        auto docs = load_stored_documents(state);
        json body = {
            {"status", "ok"},
            {"chunks", state.rag.chunk_count()},
            {"documents", docs.size()},
        };
        return make_json_response(200, body);
    });

    CROW_ROUTE(app, "/api/documents")([&state]() {
        std::lock_guard<std::mutex> lk(state.mu);
        auto docs = load_stored_documents(state);
        json list = json::array();
        for (const auto &doc : docs) {
            list.push_back({
                {"id", doc.id},
                {"name", doc.name},
                {"size", doc.size},
            });
        }
        return make_json_response(200, json{{"documents", list}});
    });

    CROW_ROUTE(app, "/api/documents/upload").methods(crow::HTTPMethod::Post)([&state](const crow::request &req) {
        try {
        crow::multipart::message multipart(req);
        auto range = multipart.part_map.equal_range("files");

        if (range.first == range.second) {
            return make_json_response(400, json{{"detail", "请至少上传一个文件"}});
        }

        std::lock_guard<std::mutex> lk(state.mu);
        auto stored_docs = load_stored_documents(state);
        json uploaded = json::array();

        for (auto it = range.first; it != range.second; ++it) {
            const auto &part = it->second;
            auto disposition = crow::multipart::get_header_object(part.headers, "Content-Disposition");
            std::string file_name;
            auto filename_it = disposition.params.find("filename");
            if (filename_it != disposition.params.end()) {
                file_name = filename_it->second;
            }

            auto content_type_header = crow::multipart::get_header_object(part.headers, "Content-Type");
            std::string content_type = content_type_header.value;
            std::string ext = to_lower_ascii(fs::path(file_name).extension().string());
            bool is_text_mime = content_type.rfind("text/", 0) == 0;
            if (kAllowedExtensions.count(ext) == 0 && !is_text_mime) {
                return make_json_response(400, json{{"detail", "不支持的文件类型: " + file_name}});
            }

            if (part.body.empty()) {
                continue;
            }

            std::string doc_id = random_hex_id();
            std::string safe_name = safe_filename(fs::path(file_name.empty() ? (doc_id + ".txt") : file_name).filename().string());
            fs::path save_path = state.uploads_dir / (doc_id + "_" + safe_name);

            write_file_all(save_path, part.body);

            try {
                std::string parsed = extract_text_from_path(save_path);
                if (trim(parsed).empty()) {
                    fs::remove(save_path);
                    return make_json_response(400, json{{"detail", "文件内容为空或无法提取文本: " + file_name}});
                }
            } catch (const std::exception &e) {
                fs::remove(save_path);
                return make_json_response(400, json{{"detail", "文件无法解析: " + file_name + "，" + e.what()}});
            }

            StoredDocument doc{doc_id, file_name.empty() ? safe_name : file_name, save_path.string(), part.body.size()};
            stored_docs.push_back(doc);
            uploaded.push_back({
                {"id", doc.id},
                {"name", doc.name},
                {"size", doc.size},
            });
        }

        save_stored_documents(state, stored_docs);
        int chunks = rebuild_index(state);

        return make_json_response(200, json{{"uploaded", uploaded}, {"chunks", chunks}});
        } catch (const std::exception &e) {
            return make_json_response(400, json{{"detail", std::string("上传请求解析失败: ") + e.what()}});
        }
    });

    CROW_ROUTE(app, "/api/documents/<string>").methods(crow::HTTPMethod::Delete)([&state](const crow::request &, const std::string &document_id) {

        std::lock_guard<std::mutex> lk(state.mu);
        auto docs = load_stored_documents(state);
        auto it = std::find_if(docs.begin(), docs.end(), [&](const StoredDocument &d) {
            return d.id == document_id;
        });

        if (it == docs.end()) {
            return make_json_response(404, json{{"detail", "文档不存在"}});
        }

        fs::path path(it->path);
        if (fs::exists(path)) {
            fs::remove(path);
        }

        docs.erase(it);
        save_stored_documents(state, docs);
        int chunks = rebuild_index(state);

        return make_json_response(200, json{{"deleted_id", document_id}, {"chunks", chunks}});
    });

    CROW_ROUTE(app, "/api/index").methods(crow::HTTPMethod::Post)([&state](const crow::request &req) {
        try {
            json body = json::parse(req.body);
            std::vector<std::string> documents;
            if (body.contains("documents") && body["documents"].is_array()) {
                for (const auto &d : body["documents"]) {
                    if (d.is_string()) documents.push_back(d.get<std::string>());
                }
            }
            int chunk_size = body.value("chunk_size", 500);
            int overlap = body.value("overlap", 80);

            std::lock_guard<std::mutex> lk(state.mu);
            int chunks = state.rag.index_documents(documents, chunk_size, overlap);
            return make_json_response(200, json{{"chunks", chunks}});
        } catch (const std::exception &e) {
            return make_json_response(400, json{{"detail", std::string("请求格式错误: ") + e.what()}});
        }
    });

    CROW_ROUTE(app, "/api/chat").methods(crow::HTTPMethod::Post)([&state](const crow::request &req) {
        try {
            json body = json::parse(req.body);
            std::string question = body.value("question", "");
            if (trim(question).empty()) {
                return make_json_response(400, json{{"detail", "question 不能为空"}});
            }

            if (!body.contains("provider") || !body["provider"].is_object()) {
                return make_json_response(400, json{{"detail", "provider 配置缺失"}});
            }

            auto provider = body["provider"];
            std::string base_url = provider.value("base_url", "");
            std::string api_key = provider.value("api_key", "");
            std::string model = provider.value("model", "");
            double temperature = provider.value("temperature", 0.2);
            int top_k = body.value("top_k", 4);
            if (top_k < 1) top_k = 1;
            if (top_k > 10) top_k = 10;

            std::vector<std::string> contexts;
            {
                std::lock_guard<std::mutex> lk(state.mu);
                contexts = state.rag.retrieve(question, top_k);
            }

            std::ostringstream context_block;
            for (std::size_t i = 0; i < contexts.size(); ++i) {
                if (i > 0) context_block << "\n\n";
                context_block << "[文档片段 " << (i + 1) << "]\n" << contexts[i];
            }

            std::string system_prompt = body.value("system_prompt", "");
            if (system_prompt.empty()) {
                system_prompt = "你是一个检索增强问答助手。";
            }
            if (!contexts.empty()) {
                system_prompt += "\n请优先依据提供的文档片段回答。如果文档中没有信息，请明确说明。\n\n";
                system_prompt += context_block.str();
            }

            json messages = json::array();
            messages.push_back({{"role", "system"}, {"content", system_prompt}});

            if (body.contains("history") && body["history"].is_array()) {
                for (const auto &m : body["history"]) {
                    std::string role = m.value("role", "");
                    std::string content = m.value("content", "");
                    if (role == "user" || role == "assistant" || role == "system") {
                        messages.push_back({{"role", role}, {"content", content}});
                    }
                }
            }
            messages.push_back({{"role", "user"}, {"content", question}});

            std::string answer = chat_completion(base_url, api_key, model, temperature, messages);
            return make_json_response(200, json{{"answer", answer}, {"contexts", contexts}});
        } catch (const std::exception &e) {
            return make_json_response(500, json{{"detail", std::string("模型调用失败: ") + e.what()}});
        }
    });

    const int port = 8000;
    std::cout << "C++ RAG backend running on http://127.0.0.1:" << port << std::endl;
    std::cout << "Base dir: " << state.base_dir << std::endl;
    std::cout << "Health check: /api/health" << std::endl;

    app.bindaddr("0.0.0.0").port(static_cast<uint16_t>(port)).multithreaded().run();

    curl_global_cleanup();
    return 0;
}
