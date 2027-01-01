#include "sending.h"

#include "api.h"

#include <boost/crc.hpp>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <charconv>
#include <ctime>
#include <optional>
#include <stdexcept>
#include <utility>

namespace http = boost::beast::http;

namespace sending {
namespace {

constexpr std::size_t kPiece = 128 * 1024;

class OpenFile {
public:
    // Not if it is a link, which could lead out of the folder, or anything else but a plain file.
    explicit OpenFile(const std::filesystem::path& path) : fd_(open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK)) {
        if (fd_ >= 0 && (fstat(fd_, &info_) != 0 || !S_ISREG(info_.st_mode))) close(std::exchange(fd_, -1));
    }
    OpenFile(OpenFile&& other) noexcept : fd_(std::exchange(other.fd_, -1)), info_(other.info_) {}
    OpenFile(const OpenFile&) = delete;
    OpenFile& operator=(const OpenFile&) = delete;
    ~OpenFile() { if (fd_ >= 0) close(fd_); }

    explicit operator bool() const { return fd_ >= 0; }
    std::uint64_t size() const { return static_cast<std::uint64_t>(info_.st_size); }
    std::string mark() const {
#ifdef __APPLE__
        const auto changed = info_.st_mtimespec;
#else
        const auto changed = info_.st_mtim;
#endif
        return '"' + std::to_string(info_.st_ino) + '-' + std::to_string(size()) + '-' + std::to_string(changed.tv_sec) + '-' + std::to_string(changed.tv_nsec) + '"';
    }
    // Fills `piece` from `at`. Throws if the file got shorter meanwhile.
    void read(std::string& piece, std::uint64_t at, std::size_t much) const {
        piece.resize(much);
        for (std::size_t have = 0; have < much;) {
            const auto got = pread(fd_, piece.data() + have, much - have, static_cast<off_t>(at + have));
            if (got <= 0) throw std::runtime_error("a file changed while it was sent");
            have += static_cast<std::size_t>(got);
        }
    }

private:
    int fd_;
    struct stat info_{};
};

class PartOfFile final : public Source {
public:
    PartOfFile(OpenFile file, std::uint64_t from, std::uint64_t size) : file_(std::move(file)), at_(from), left_(size) {}
    void next(std::string& piece) override {
        const auto much = static_cast<std::size_t>(std::min<std::uint64_t>(left_, kPiece));
        file_.read(piece, at_, much);
        at_ += much, left_ -= much;
    }

private:
    OpenFile file_;
    std::uint64_t at_, left_;
};

struct Range {
    std::uint64_t from = 0, size = 0;
};
// One range, as browsers ask for. Nothing for anything else, which gets the whole file. A
// size of 0 means that there is nothing there.
std::optional<Range> asked_range(std::string_view text, std::uint64_t size) {
    if (!text.starts_with("bytes=")) return std::nullopt;
    text.remove_prefix(6);
    const auto dash = text.find('-');
    if (dash == std::string_view::npos) return std::nullopt;
    const auto number = [](std::string_view digits) -> std::optional<std::uint64_t> {
        std::uint64_t value = 0;
        const auto [end, failed] = std::from_chars(digits.data(), digits.data() + digits.size(), value);
        if (digits.empty() || failed != std::errc{} || end != digits.data() + digits.size()) return std::nullopt;
        return value;
    };
    const auto first = text.substr(0, dash), last = text.substr(dash + 1);
    const auto from = number(first), to = number(last);
    if (first.empty()) {  // the last so many bytes
        if (!to) return std::nullopt;
        const auto much = std::min(*to, size);
        return Range{size - much, much};
    }
    if (!from || (!last.empty() && (!to || *to < *from))) return std::nullopt;
    if (*from >= size) return Range{};
    return Range{*from, (last.empty() ? size : std::min(*to + 1, size)) - *from};
}

template <class T>
void add(std::string& out, T value) {  // little-endian
    for (std::size_t i = 0; i < sizeof value; ++i) out.push_back(static_cast<char>(static_cast<std::uint64_t>(value) >> (8 * i) & 0xFF));
}

constexpr std::uint32_t kMax32 = 0xFFFFFFFF;

// The zip format: for each file a header, the content and its checksum, then a list of them all.
// Anything over 4 GB, or more than 65534 files, needs the longer fields of "zip64".
class Zip final : public Source {
public:
    explicit Zip(std::vector<Zipped> files) : files_(std::move(files)), sums_(files_.size()), starts_(files_.size()) {
        for (std::size_t i = 0; i < files_.size(); ++i) {
            starts_[i] = size_;
            size_ += header(i).size() + files_[i].size + (folder(i) ? 0 : trailer(i).size());
        }
        list_at_ = size_;
        size_ += list().size();
    }
    std::uint64_t size() const { return size_; }

    void next(std::string& piece) override {
        piece.clear();
        // Small files together, as a piece each would be slow.
        while (piece.size() < kPiece) {
            if (file_) {
                const auto much = static_cast<std::size_t>(std::min<std::uint64_t>(left_, kPiece));
                file_->read(part_, files_[at_].size - left_, much);
                sum_.process_bytes(part_.data(), part_.size());
                piece += part_;
                left_ -= much;
                if (left_) continue;
                file_.reset();
                sums_[at_] = static_cast<std::uint32_t>(sum_.checksum());
                piece += trailer(at_++);
            } else if (at_ < files_.size()) {
                piece += header(at_);
                if (folder(at_)) {
                    ++at_;
                    continue;
                }
                file_.emplace(files_[at_].file);
                left_ = files_[at_].size;
                sum_.reset();
                if (!*file_ || file_->size() != left_) throw std::runtime_error("a file changed while its folder was sent");
            } else {
                if (!std::exchange(listed_, true)) piece += list();
                return;
            }
        }
    }

private:
    bool folder(std::size_t i) const { return files_[i].name.ends_with('/'); }
    bool large(std::size_t i) const { return files_[i].size >= kMax32; }

    // What both the header and the list say about a file.
    void describe(std::string& out, std::size_t i, bool large) const {
        std::tm at{};
        const auto time = static_cast<std::time_t>(files_[i].modified);
        localtime_r(&time, &at);
        const int year = std::clamp(at.tm_year - 80, 0, 127);
        add<std::uint16_t>(out, large ? 45 : 20);
        add<std::uint16_t>(out, folder(i) ? 0x800 : 0x808);  // names are UTF-8, and the checksum comes after the content
        add<std::uint16_t>(out, 0);                          // not compressed
        add<std::uint16_t>(out, static_cast<std::uint16_t>(at.tm_hour << 11 | at.tm_min << 5 | at.tm_sec / 2));
        add<std::uint16_t>(out, static_cast<std::uint16_t>(year << 9 | (at.tm_mon + 1) << 5 | at.tm_mday));
        add<std::uint32_t>(out, sums_[i]);
        const auto size = large ? kMax32 : static_cast<std::uint32_t>(files_[i].size);
        add<std::uint32_t>(out, size);
        add<std::uint32_t>(out, size);
        add<std::uint16_t>(out, static_cast<std::uint16_t>(files_[i].name.size()));
    }
    std::string header(std::size_t i) const {
        std::string out = "PK\x03\x04";
        describe(out, i, large(i));
        add<std::uint16_t>(out, large(i) ? 20 : 0);
        out += files_[i].name;
        if (large(i)) {
            add<std::uint16_t>(out, 1), add<std::uint16_t>(out, 16);
            add(out, files_[i].size), add(out, files_[i].size);
        }
        return out;
    }
    std::string trailer(std::size_t i) const {
        std::string out = "PK\x07\x08";
        add<std::uint32_t>(out, sums_[i]);
        for (int k = 0; k < 2; ++k) large(i) ? add(out, files_[i].size) : add(out, static_cast<std::uint32_t>(files_[i].size));
        return out;
    }
    std::string list() const {
        std::string out;
        for (std::size_t i = 0; i < files_.size(); ++i) {
            const bool far = starts_[i] >= kMax32, longer = large(i) || far;
            out += "PK\x01\x02";
            add<std::uint16_t>(out, 3 << 8 | 45);  // made on Unix, for the permissions below
            describe(out, i, longer);
            // describe() leaves the sizes out of any longer entry, so they are both in the extra field.
            add<std::uint16_t>(out, longer ? 28 : 0);
            add<std::uint16_t>(out, 0), add<std::uint16_t>(out, 0), add<std::uint16_t>(out, 0);
            add<std::uint32_t>(out, folder(i) ? 040755u << 16 | 0x10 : 0100644u << 16);
            add<std::uint32_t>(out, longer ? kMax32 : static_cast<std::uint32_t>(starts_[i]));
            out += files_[i].name;
            if (longer) add<std::uint16_t>(out, 1), add<std::uint16_t>(out, 24), add(out, files_[i].size), add(out, files_[i].size), add(out, starts_[i]);
        }
        const std::uint64_t bytes = out.size(), count = files_.size();
        const bool longer = list_at_ >= kMax32 || bytes >= kMax32 || count >= 0xFFFF;
        if (longer) {
            const auto end = list_at_ + bytes;
            out += "PK\x06\x06";
            add<std::uint64_t>(out, 44), add<std::uint16_t>(out, 45), add<std::uint16_t>(out, 45);
            add<std::uint32_t>(out, 0), add<std::uint32_t>(out, 0);
            add(out, count), add(out, count), add(out, bytes), add(out, list_at_);
            out += "PK\x06\x07";
            add<std::uint32_t>(out, 0), add(out, end), add<std::uint32_t>(out, 1);
        }
        out += "PK\x05\x06";
        add<std::uint32_t>(out, 0);
        for (int k = 0; k < 2; ++k) add(out, static_cast<std::uint16_t>(longer ? 0xFFFF : count));
        add(out, longer ? kMax32 : static_cast<std::uint32_t>(bytes));
        add(out, longer ? kMax32 : static_cast<std::uint32_t>(list_at_));
        add<std::uint16_t>(out, 0);
        return out;
    }

    const std::vector<Zipped> files_;
    std::vector<std::uint32_t> sums_;
    std::vector<std::uint64_t> starts_;
    std::uint64_t size_ = 0, list_at_ = 0;
    std::size_t at_ = 0;
    std::optional<OpenFile> file_;
    std::uint64_t left_ = 0;
    boost::crc_32_type sum_;
    std::string part_;
    bool listed_ = false;
};

void save_as(StreamResponse& res, const std::string& name) {
    const auto encoded = api::percent_encode(name);
    res.set(http::field::content_disposition, encoded == name ? "attachment; filename=\"" + name + '"' : "attachment; filename*=UTF-8''" + encoded);
}

bool still_same(const RequestHeader& req, const std::string& mark) {
    const auto wanted = req.find(http::field::if_range);
    return wanted == req.end() || wanted->value() == mark;
}

}  // namespace

Look look(std::string_view name) {
    struct Known {
        std::string_view end;
        Look look;
    };
    static constexpr std::string_view text = "text/plain; charset=utf-8";
    static constexpr Known known[] = {
        {"png", {"image", "image/png"}}, {"jpg", {"image", "image/jpeg"}}, {"jpeg", {"image", "image/jpeg"}}, {"gif", {"image", "image/gif"}},
        {"webp", {"image", "image/webp"}}, {"avif", {"image", "image/avif"}}, {"bmp", {"image", "image/bmp"}},
        // Browsers play a .mov by what is in it, but some refuse its real type.
        {"mp4", {"video", "video/mp4"}}, {"m4v", {"video", "video/mp4"}}, {"mov", {"video", "video/mp4"}}, {"webm", {"video", "video/webm"}},
        {"mp3", {"audio", "audio/mpeg"}}, {"m4a", {"audio", "audio/mp4"}}, {"aac", {"audio", "audio/aac"}}, {"ogg", {"audio", "audio/ogg"}},
        {"opus", {"audio", "audio/ogg"}}, {"wav", {"audio", "audio/wav"}}, {"flac", {"audio", "audio/flac"}},
        {"pdf", {"pdf", "application/pdf"}},
        {"txt", {"text", text}}, {"md", {"text", text}}, {"log", {"text", text}}, {"csv", {"text", text}}, {"json", {"text", text}},
        {"xml", {"text", text}}, {"yml", {"text", text}}, {"yaml", {"text", text}}, {"ini", {"text", text}}, {"conf", {"text", text}},
        {"sh", {"text", text}}, {"py", {"text", text}}, {"js", {"text", text}}, {"ts", {"text", text}}, {"css", {"text", text}},
        {"html", {"text", text}}, {"c", {"text", text}}, {"h", {"text", text}}, {"cpp", {"text", text}}, {"hpp", {"text", text}},
        {"java", {"text", text}}, {"kt", {"text", text}}, {"srt", {"text", text}}};
    const auto dot = name.rfind('.');
    if (dot == std::string_view::npos || name.size() - dot > 5) return {};
    std::string end(name.substr(dot + 1));
    for (char& c : end)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    const auto* found = std::find_if(std::begin(known), std::end(known), [&](const Known& one) { return one.end == end; });
    return found == std::end(known) ? Look{} : found->look;
}

std::string mark(const std::filesystem::path& path) {
    const OpenFile file(path);
    return file ? file.mark() : std::string();
}

bool from_the_start(const RequestHeader& req) {
    const std::string_view range = req[http::field::range];
    return range.empty() || range.starts_with("bytes=0-");
}

Reply file(const RequestHeader& req, const std::filesystem::path& path, const How& how) {
    OpenFile file(path);
    if (!file) return Response{http::status::not_found, 11};
    const auto size = file.size();
    const auto mark = file.mark();
    StreamResponse res{http::status::ok, 11};
    res.set(http::field::content_type, how.type);
    res.set(http::field::cache_control, how.cache);
    res.set(http::field::accept_ranges, "bytes");
    res.set(http::field::etag, mark);
    if (!how.save_as.empty()) save_as(res, how.save_as);
    Range range{0, size};
    if (const auto asked = still_same(req, mark) ? asked_range(req[http::field::range], size) : std::nullopt) {
        if (asked->size == 0) {
            Response none{http::status::range_not_satisfiable, 11};
            none.set(http::field::content_range, "bytes */" + std::to_string(size));
            return none;
        }
        range = *asked;
        res.result(http::status::partial_content);
        res.set(http::field::content_range, "bytes " + std::to_string(range.from) + '-' + std::to_string(range.from + range.size - 1) + '/' + std::to_string(size));
    }
    res.content_length(range.size);
    res.body() = {std::make_unique<PartOfFile>(std::move(file), range.from, range.size), range.size};
    return res;
}

Reply zip(std::vector<Zipped> files, const std::string& name) {
    auto made = std::make_unique<Zip>(std::move(files));
    const auto size = made->size();
    StreamResponse res{http::status::ok, 11};
    res.set(http::field::content_type, "application/zip");
    res.set(http::field::cache_control, "no-store");
    save_as(res, name);
    res.content_length(size);
    res.body() = {std::move(made), size};
    return res;
}

}  // namespace sending
