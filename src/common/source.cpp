// --==:: N Language. ::==--
// Module: N -> Compiler -> Core -> Common -> Source

#include "nlang/common/source.h"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace nlang {
namespace {

std::vector<std::uint32_t> computeLineStarts(std::string_view text) {
    std::vector<std::uint32_t> starts;
    starts.push_back(0);
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n') {
            starts.push_back(static_cast<std::uint32_t>(i + 1));
        }
    }
    return starts;
}

bool isUtf8Continuation(unsigned char c) { return (c & 0xC0) == 0x80; }

} // namespace

SourceId SourceManager::addFile(std::string path, std::string content) {
    // Strip a UTF-8 BOM if present.
    if (content.size() >= 3 && static_cast<unsigned char>(content[0]) == 0xEF &&
        static_cast<unsigned char>(content[1]) == 0xBB &&
        static_cast<unsigned char>(content[2]) == 0xBF) {
        content.erase(0, 3);
    }

    SourceFile file;
    file.path = std::move(path);
    file.content = std::move(content);
    file.lineStarts = computeLineStarts(file.content);

    files_.push_back(std::move(file));
    return static_cast<SourceId>(files_.size() - 1);
}

std::optional<SourceId> SourceManager::loadFile(const std::string& path,
                                                std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "cannot open '" + path + "'";
        return std::nullopt;
    }

    std::ostringstream buffer;
    buffer << in.rdbuf();
    if (in.bad()) {
        error = "cannot read '" + path + "'";
        return std::nullopt;
    }

    return addFile(path, buffer.str());
}

const SourceFile& SourceManager::file(SourceId id) const { return files_.at(id); }

LineCol SourceManager::lineCol(SourceId id, std::uint32_t offset) const {
    const SourceFile& f = file(id);
    offset = std::min<std::uint32_t>(offset, static_cast<std::uint32_t>(f.content.size()));

    // Find the last line start <= offset.
    std::size_t lo = 0;
    std::size_t hi = f.lineStarts.size();
    while (lo + 1 < hi) {
        const std::size_t mid = (lo + hi) / 2;
        if (f.lineStarts[mid] <= offset) {
            lo = mid;
        } else {
            hi = mid;
        }
    }

    LineCol result;
    result.line = static_cast<std::uint32_t>(lo + 1);

    std::uint32_t column = 1;
    for (std::uint32_t i = f.lineStarts[lo]; i < offset; ++i) {
        if (!isUtf8Continuation(static_cast<unsigned char>(f.content[i]))) {
            ++column;
        }
    }
    result.column = column;
    return result;
}

std::string_view SourceManager::lineText(SourceId id, std::uint32_t line) const {
    const SourceFile& f = file(id);
    if (line == 0 || line > f.lineStarts.size()) {
        return {};
    }

    const std::uint32_t begin = f.lineStarts[line - 1];
    const std::uint32_t end =
        line < f.lineStarts.size() ? f.lineStarts[line] : static_cast<std::uint32_t>(f.content.size());

    std::string_view view(f.content.data() + begin, end - begin);
    while (!view.empty() && (view.back() == '\n' || view.back() == '\r')) {
        view.remove_suffix(1);
    }
    return view;
}

} // namespace nlang
