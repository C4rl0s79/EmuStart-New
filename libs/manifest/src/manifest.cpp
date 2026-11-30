#include "es/manifest/manifest.hpp"

#include "es/common/casefold.hpp"
#include "es/common/path.hpp"
#include "es/manifest/canonical.hpp"

#include <boost/json/array.hpp>
#include <boost/json/object.hpp>
#include <boost/json/value_from.hpp>

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <regex>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_set>

namespace es::manifest {

namespace json = boost::json;

namespace {

// Błąd przerywający odczyt albo walidację; zamieniany na MResult na granicy API.
struct Failure {
    ManifestError error;
};

[[noreturn]] void raise(ManifestErrc code, std::string detail) {
    throw Failure{ManifestError{code, std::move(detail)}};
}

template <class T>
MResult<T> guarded(auto&& body) {
    try {
        if constexpr (std::is_void_v<T>) {
            body();
            return {};
        } else {
            return body();
        }
    } catch (const Failure& f) {
        return std::unexpected(f.error);
    }
}

std::size_t code_points(std::string_view s) noexcept {
    return static_cast<std::size_t>(
        std::ranges::count_if(s, [](char c) { return (static_cast<unsigned char>(c) & 0xC0U) != 0x80U; }));
}

void check_text(std::string_view s, std::string_view what) {
    if (std::ranges::any_of(s, [](char c) { return static_cast<unsigned char>(c) < 0x20U; }) || !is_nfc(s)) {
        raise(ManifestErrc::non_canonical, std::string(what) + ": znak sterujący albo tekst spoza NFC");
    }
}

std::string hex_of(const Digest& d) {
    static constexpr std::string_view kHex = "0123456789abcdef";
    std::string out;
    out.reserve(d.size() * 2);
    for (const std::uint8_t b : d) {
        out.push_back(kHex[b >> 4U]);
        out.push_back(kHex[b & 0x0FU]);
    }
    return out;
}

Digest digest_of(std::string_view hex, std::string_view what) {
    Digest out{};
    if (hex.size() != out.size() * 2) {
        raise(ManifestErrc::non_canonical, std::string(what) + ": oczekiwano 64 znaków hex");
    }
    const auto nibble = [&](char c) -> std::uint8_t {
        if (c >= '0' && c <= '9') {
            return static_cast<std::uint8_t>(c - '0');
        }
        if (c >= 'a' && c <= 'f') {
            return static_cast<std::uint8_t>(c - 'a' + 10);
        }
        raise(ManifestErrc::non_canonical, std::string(what) + ": hex tylko małymi literami");
    };
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<std::uint8_t>((nibble(hex[2 * i]) << 4U) | nibble(hex[2 * i + 1]));
    }
    return out;
}

// Obiekt o ściśle określonym zestawie pól: każde pole spoza listy → non_canonical.
class Fields {
public:
    Fields(const json::value& v, std::string where, std::initializer_list<std::string_view> allowed)
        : where_(std::move(where)) {
        if (!v.is_object()) {
            raise(ManifestErrc::non_canonical, where_ + ": oczekiwano obiektu");
        }
        obj_ = &v.get_object();
        for (const auto& kv : *obj_) {
            if (std::ranges::find(allowed, std::string_view(kv.key())) == allowed.end()) {
                raise(ManifestErrc::non_canonical, where_ + ": nieznane pole " + std::string(kv.key()));
            }
        }
    }

    [[nodiscard]] const json::value* find(std::string_view key) const { return obj_->if_contains(key); }

    [[nodiscard]] const json::value& need(std::string_view key) const {
        const json::value* v = find(key);
        if (v == nullptr) {
            raise(ManifestErrc::non_canonical, where_ + ": brak pola " + std::string(key));
        }
        return *v;
    }

    [[nodiscard]] std::string str(std::string_view key) const { return as_str(need(key), key); }

    [[nodiscard]] std::optional<std::string> str_opt(std::string_view key) const {
        const json::value* v = find(key);
        return v == nullptr ? std::nullopt : std::optional<std::string>(as_str(*v, key));
    }

    [[nodiscard]] std::uint64_t uint(std::string_view key) const {
        const json::value& v = need(key);
        if (v.is_uint64()) {
            return v.get_uint64();
        }
        if (v.is_int64() && v.get_int64() >= 0) {
            return static_cast<std::uint64_t>(v.get_int64());
        }
        raise(ManifestErrc::non_canonical,
              where_ + ": " + std::string(key) + " nie jest liczbą całkowitą >= 0");
    }

    [[nodiscard]] const json::array& arr(std::string_view key) const { return as_arr(need(key), key); }

    // Tablica opcjonalna: brak = pusta; obecna musi być niepusta (wartość domyślną się pomija).
    [[nodiscard]] const json::array* arr_opt(std::string_view key) const {
        const json::value* v = find(key);
        if (v == nullptr) {
            return nullptr;
        }
        const json::array& a = as_arr(*v, key);
        if (a.empty()) {
            raise(ManifestErrc::non_canonical,
                  where_ + ": pusta tablica " + std::string(key) + " zamiast pominięcia");
        }
        return &a;
    }

    template <class E>
    [[nodiscard]] E enum_of(std::string_view key) const {
        const std::string name = str(key);
        const std::optional<E> e = api::parse<E>(name);
        if (!e) {
            raise(ManifestErrc::unsupported_format, where_ + ": nieznana wartość " + std::string(key));
        }
        return *e;
    }

    [[nodiscard]] const std::string& where() const noexcept { return where_; }

private:
    [[nodiscard]] std::string as_str(const json::value& v, std::string_view key) const {
        if (!v.is_string()) {
            raise(ManifestErrc::non_canonical, where_ + ": " + std::string(key) + " nie jest tekstem");
        }
        return std::string(v.get_string());
    }
    [[nodiscard]] const json::array& as_arr(const json::value& v, std::string_view key) const {
        if (!v.is_array()) {
            raise(ManifestErrc::non_canonical, where_ + ": " + std::string(key) + " nie jest tablicą");
        }
        return v.get_array();
    }

    const json::object* obj_ = nullptr;
    std::string where_;
};

std::string json_string(const json::value& v, std::string_view where) {
    if (!v.is_string()) {
        raise(ManifestErrc::non_canonical, std::string(where) + ": oczekiwano tekstu");
    }
    return std::string(v.get_string());
}

void check_format(const Fields& f, std::string_view format) {
    if (f.str("format") != format) {
        raise(ManifestErrc::unsupported_format, "format inny niż " + std::string(format));
    }
    const json::value& version = f.need("version");
    if (!(version.is_int64() && version.get_int64() == 1) &&
        !(version.is_uint64() && version.get_uint64() == 1)) {
        raise(ManifestErrc::unsupported_format, "wersja inna niż 1");
    }
}

std::string fold_or_raise(std::string_view path) {
    auto folded = fold_path(path);
    if (!folded) {
        raise(folded.error().code, folded.error().detail);
    }
    return *folded;
}

// Sortuje i sprawdza flagi (po nazwie na drodze, bez powtórzeń).
bool flags_canonical(const std::vector<api::FileFlag>& flags) {
    for (std::size_t i = 1; i < flags.size(); ++i) {
        if (!(api::to_string(flags[i - 1]) < api::to_string(flags[i]))) {
            return false;
        }
    }
    return true;
}

void validate_file(const File& f) {
    auto rel = common::safe_rel(f.path);
    if (!rel || *rel != f.path) {
        raise(ManifestErrc::invalid_path, "niedozwolona ścieżka: " + f.path);
    }
    check_text(f.path, "ścieżka");
    if (!flags_canonical(f.flags)) {
        raise(ManifestErrc::non_canonical, f.path + ": flagi nieposortowane albo powtórzone");
    }
    if (f.size > kMaxFileSize) {
        raise(ManifestErrc::limit_exceeded, f.path + ": plik większy niż 2^48 bajtów");
    }
    std::uint64_t expected = 0;
    for (const Chunk& c : f.chunks) {
        if (c.offset > expected) {
            raise(ManifestErrc::chunk_gap, f.path + ": dziura przed offsetem " + std::to_string(c.offset));
        }
        if (c.offset < expected) {
            raise(ManifestErrc::chunk_overlap, f.path + ": chunk nachodzi na poprzedni");
        }
        if (c.size == 0 || c.size > kMaxChunkSize) {
            raise(ManifestErrc::limit_exceeded, f.path + ": rozmiar chunka poza 1..32 MiB");
        }
        if (c.comp == api::ChunkCompression::none ? c.csize != c.size
                                                  : (c.csize == 0 || c.csize > max_zlib_csize(c.size))) {
            raise(ManifestErrc::size_mismatch, f.path + ": csize niezgodne z kompresją");
        }
        expected += c.size;
    }
    if (expected != f.size) {
        raise(ManifestErrc::size_mismatch, f.path + ": suma chunków różna od rozmiaru pliku");
    }
    if (f.chunks.empty() && f.sha256 != crypto::sha256(std::string_view{})) {
        raise(ManifestErrc::hash_mismatch, f.path + ": plik pusty z SHA-256 innym niż pustego ciągu");
    }
}

void validate_manifest(const EsManifest& m) {
    if (m.unit.key.empty() || code_points(m.unit.key) > kMaxUnitKeyChars) {
        raise(ManifestErrc::limit_exceeded, "unit.key pusty albo dłuższy niż 256 znaków");
    }
    check_text(m.unit.key, "unit.key");
    if (m.files.size() > kMaxFiles) {
        raise(ManifestErrc::limit_exceeded, "więcej niż 500 tys. plików");
    }
    std::uint64_t size = 0;
    std::uint64_t chunks = 0;
    std::unordered_set<std::string> folded_paths;
    folded_paths.reserve(m.files.size());
    std::string previous;
    for (std::size_t i = 0; i < m.files.size(); ++i) {
        const File& f = m.files[i];
        validate_file(f);
        std::string folded = fold_or_raise(f.path);
        if (!folded_paths.insert(folded).second) {
            raise(ManifestErrc::duplicate_path,
                  "ścieżka powtórzona (bez rozróżniania wielkości liter): " + f.path);
        }
        if (i > 0 && !(previous < folded)) {
            raise(ManifestErrc::non_canonical, "pliki nieposortowane po fold(path)");
        }
        previous = std::move(folded);
        size += f.size;
        chunks += f.chunks.size();
        if (chunks > kMaxChunks) {
            raise(ManifestErrc::limit_exceeded, "więcej niż 4 mln chunków");
        }
    }
    // Plik nie może być katalogiem innego pliku (np. "a" i "a/b").
    for (const std::string& p : folded_paths) {
        for (std::size_t pos = p.find('/'); pos != std::string::npos; pos = p.find('/', pos + 1)) {
            if (folded_paths.contains(p.substr(0, pos))) {
                raise(ManifestErrc::path_prefix_conflict, "plik jest też katalogiem innego pliku");
            }
        }
    }
    if (size != m.size || chunks != m.chunks_total) {
        raise(ManifestErrc::size_mismatch, "size albo chunks_total niezgodne z plikami");
    }
}

Chunk read_chunk(const json::value& v, const std::string& where) {
    const Fields f(v, where, {"comp", "csize", "offset", "sha256", "size"});
    Chunk c;
    c.comp = f.enum_of<api::ChunkCompression>("comp");
    c.csize = f.uint("csize");
    c.offset = f.uint("offset");
    c.sha256 = digest_of(f.str("sha256"), where + ".sha256");
    c.size = f.uint("size");
    return c;
}

File read_file(const json::value& v, std::size_t index) {
    const Fields f(v, "files[" + std::to_string(index) + "]", {"chunks", "flags", "path", "sha256", "size"});
    File out;
    out.path = f.str("path");
    out.size = f.uint("size");
    out.sha256 = digest_of(f.str("sha256"), f.where() + ".sha256");
    if (const json::array* flags = f.arr_opt("flags")) {
        for (const json::value& name : *flags) {
            const std::optional<api::FileFlag> flag = api::parse<api::FileFlag>(json_string(name, "flags"));
            if (!flag) {
                raise(ManifestErrc::unsupported_format, f.where() + ": nieznana flaga");
            }
            out.flags.push_back(*flag);
        }
    }
    const json::array& chunks = f.arr("chunks");
    out.chunks.reserve(chunks.size());
    for (std::size_t i = 0; i < chunks.size(); ++i) {
        out.chunks.push_back(read_chunk(chunks[i], f.where() + ".chunks[" + std::to_string(i) + "]"));
    }
    return out;
}

json::value write_manifest(const EsManifest& m) {
    json::array files;
    files.reserve(m.files.size());
    for (const File& f : m.files) {
        json::array chunks;
        chunks.reserve(f.chunks.size());
        for (const Chunk& c : f.chunks) {
            // sql-lint-allow: klucze JSON manifestu (offset), nie SQL
            chunks.push_back(json::object{{"comp", api::to_string(c.comp)},
                                          {"csize", c.csize},
                                          {"offset", c.offset},
                                          {"sha256", hex_of(c.sha256)},
                                          {"size", c.size}});
        }
        json::object file{
            {"chunks", std::move(chunks)}, {"path", f.path}, {"sha256", hex_of(f.sha256)}, {"size", f.size}};
        if (!f.flags.empty()) {
            json::array flags;
            for (const api::FileFlag flag : f.flags) {
                flags.push_back(json::value(api::to_string(flag)));
            }
            file["flags"] = std::move(flags);
        }
        files.push_back(std::move(file));
    }
    return json::object{{"chunks_total", m.chunks_total},
                        {"files", std::move(files)},
                        {"format", "es-manifest"},
                        {"size", m.size},
                        {"unit", json::object{{"key", m.unit.key}, {"kind", api::to_string(m.unit.kind)}}},
                        {"version", 1}};
}

std::string canonical_or_throw(const json::value& v) {
    auto bytes = to_canonical(v);
    if (!bytes) {
        throw std::logic_error("es_manifest: zapis niezwalidowanego dokumentu: " + bytes.error().detail);
    }
    return std::move(*bytes);
}

// ------------------------------------------------------------------------------------------- EsIndex
bool matches(std::string_view s, const std::regex& re) {
    return std::regex_match(s.begin(), s.end(), re);
}

bool sorted_unique(const std::vector<std::string>& v) {
    for (std::size_t i = 1; i < v.size(); ++i) {
        if (!(v[i - 1] < v[i])) {
            return false;
        }
    }
    return true;
}

const std::regex& language_re() {
    static const std::regex re("^[A-Za-z]{2,3}(-[A-Za-z0-9]{2,8})*$");
    return re;
}

void validate_index(const EsIndex& x) {
    if (!valid_package_id(x.package_kind, x.package_id)) {
        raise(ManifestErrc::unsupported_format, "package.id niezgodne z rodzajem pakietu");
    }
    if (code_points(x.release_label) > kMaxReleaseLabelChars) {
        raise(ManifestErrc::limit_exceeded, "release.label dłuższe niż 64 znaki");
    }
    check_text(x.release_label, "release.label");
    if (x.source_fields.contains("type")) {
        raise(ManifestErrc::non_canonical, "release.source: pole type podane osobno");
    }
    if (!to_canonical(json::value(x.source_fields))) {
        raise(ManifestErrc::non_canonical, "release.source: wartości spoza postaci kanonicznej");
    }
    auto dir = common::safe_rel(x.install_dir);
    if (!dir || *dir != x.install_dir || x.install_dir.find('/') != std::string::npos) {
        raise(ManifestErrc::invalid_path, "install.dir musi być jednym segmentem ścieżki");
    }
    check_text(x.install_dir, "install.dir");
    if (x.requires_.size() > kMaxRequires || !sorted_unique(x.requires_)) {
        raise(ManifestErrc::non_canonical, "requires: więcej niż 64, nieposortowane albo powtórzone");
    }
    for (const std::string& r : x.requires_) {
        bool known = false;
        for (std::size_t k = 0; k < api::enum_count<api::PackageKind>; ++k) {
            known = known || valid_package_id(static_cast<api::PackageKind>(k), r);
        }
        if (!known) {
            raise(ManifestErrc::unsupported_format, "requires: nieznane id pakietu");
        }
    }
    if (x.units.empty() || x.units.size() > kMaxUnits) {
        raise(ManifestErrc::limit_exceeded, "liczba jednostek poza 1..1024");
    }
    for (std::size_t i = 0; i < x.units.size(); ++i) {
        const IndexUnit& u = x.units[i];
        if (u.key.empty() || code_points(u.key) > kMaxUnitKeyChars) {
            raise(ManifestErrc::limit_exceeded, "units: klucz pusty albo dłuższy niż 256 znaków");
        }
        check_text(u.key, "units.key");
        if (i > 0 && !(x.units[i - 1].key < u.key)) {
            raise(ManifestErrc::non_canonical, "units nieposortowane po key albo powtórzone");
        }
        if (!sorted_unique(u.languages) || !sorted_unique(u.bitness)) {
            raise(ManifestErrc::non_canonical, "units: languages albo bitness nieposortowane");
        }
        for (const std::string& lang : u.languages) {
            if (!matches(lang, language_re())) {
                raise(ManifestErrc::unsupported_format, "units: język spoza BCP 47");
            }
        }
        for (const std::string& b : u.bitness) {
            if (b != "32" && b != "64") {
                raise(ManifestErrc::unsupported_format, "units: bitness inne niż 32 i 64");
            }
        }
        if (u.os && !api::parse<api::OsPlatform>(*u.os)) {
            raise(ManifestErrc::unsupported_format, "units: nieznany os");
        }
        static const std::regex product_re("^[0-9]{1,20}$");
        if (u.product_id && !matches(*u.product_id, product_re)) {
            raise(ManifestErrc::unsupported_format, "units: product_id spoza [0-9]{1,20}");
        }
    }
    if (x.signature && !to_canonical(*x.signature)) {
        raise(ManifestErrc::non_canonical, "signature spoza postaci kanonicznej");
    }
}

std::vector<std::string> strings_of(const json::array* a, std::string_view where) {
    std::vector<std::string> out;
    if (a != nullptr) {
        for (const json::value& v : *a) {
            out.push_back(json_string(v, where));
        }
    }
    return out;
}

IndexUnit read_unit(const json::value& v, std::size_t i) {
    const Fields f(
        v, "units[" + std::to_string(i) + "]",
        {"bitness", "csize", "files", "key", "kind", "languages", "manifest", "os", "product_id", "size"});
    IndexUnit u;
    u.bitness = strings_of(f.arr_opt("bitness"), "bitness");
    u.csize = f.uint("csize");
    u.files = f.uint("files");
    u.key = f.str("key");
    u.kind = f.enum_of<api::UnitKind>("kind");
    u.languages = strings_of(f.arr_opt("languages"), "languages");
    u.manifest = digest_of(f.str("manifest"), f.where() + ".manifest");
    u.os = f.str_opt("os");
    u.product_id = f.str_opt("product_id");
    u.size = f.uint("size");
    return u;
}

json::value write_index(const EsIndex& x) {
    json::object source = x.source_fields;
    source["type"] = api::to_string(x.source_type);
    json::object out{
        {"format", "es-index"},
        {"install", json::object{{"dir", x.install_dir}}},
        {"package", json::object{{"id", x.package_id}, {"kind", api::to_string(x.package_kind)}}},
        {"release", json::object{{"label", x.release_label}, {"source", std::move(source)}}},
        {"version", 1}};
    if (!x.requires_.empty()) {
        json::array req;
        for (const std::string& r : x.requires_) {
            req.push_back(json::object{{"package", r}});
        }
        out["requires"] = std::move(req);
    }
    json::array units;
    for (const IndexUnit& u : x.units) {
        json::object o{{"csize", u.csize},
                       {"files", u.files},
                       {"key", u.key},
                       {"kind", api::to_string(u.kind)},
                       {"manifest", hex_of(u.manifest)},
                       {"size", u.size}};
        if (!u.bitness.empty()) {
            o["bitness"] = json::value_from(u.bitness);
        }
        if (!u.languages.empty()) {
            o["languages"] = json::value_from(u.languages);
        }
        if (u.os) {
            o["os"] = *u.os;
        }
        if (u.product_id) {
            o["product_id"] = *u.product_id;
        }
        units.push_back(std::move(o));
    }
    out["units"] = std::move(units);
    if (x.signature) {
        out["signature"] = *x.signature;
    }
    return out;
}

}  // namespace

bool File::has_flag(api::FileFlag f) const noexcept {
    return std::ranges::find(flags, f) != flags.end();
}

MResult<std::string> fold_path(std::string_view path) {
    auto folded = common::fold_path_utf8(path);
    if (!folded) {
        return fail(ManifestErrc::invalid_path, "ścieżka nie jest poprawnym UTF-8");
    }
    return std::move(*folded);
}

Digest document_hash(std::string_view canonical_bytes) {
    return crypto::sha256(canonical_bytes);
}

MResult<void> validate(const EsManifest& m) {
    return guarded<void>([&] { validate_manifest(m); });
}

MResult<EsManifest> make_manifest(Unit unit, std::vector<File> files) {
    return guarded<EsManifest>([&] {
        EsManifest m;
        m.unit = std::move(unit);
        std::vector<std::pair<std::string, File>> keyed;
        keyed.reserve(files.size());
        for (File& f : files) {
            std::ranges::sort(f.chunks, {}, &Chunk::offset);
            std::ranges::sort(f.flags, {}, [](api::FileFlag x) { return api::to_string(x); });
            const auto [first, last] = std::ranges::unique(f.flags);
            f.flags.erase(first, last);
            m.size += f.size;
            m.chunks_total += f.chunks.size();
            std::string key = fold_or_raise(f.path);
            keyed.emplace_back(std::move(key), std::move(f));
        }
        std::ranges::sort(keyed, {}, &std::pair<std::string, File>::first);
        m.files.reserve(keyed.size());
        for (auto& [key, f] : keyed) {
            m.files.push_back(std::move(f));
        }
        validate_manifest(m);
        return m;
    });
}

std::string serialize(const EsManifest& m) {
    return canonical_or_throw(write_manifest(m));
}

MResult<EsManifest> parse_manifest(std::string_view bytes) {
    auto doc = parse_canonical(bytes);
    if (!doc) {
        return std::unexpected(std::move(doc.error()));
    }
    return guarded<EsManifest>([&] {
        const Fields f(*doc, "manifest", {"chunks_total", "files", "format", "size", "unit", "version"});
        check_format(f, "es-manifest");
        EsManifest m;
        const Fields unit(f.need("unit"), "unit", {"key", "kind"});
        m.unit.key = unit.str("key");
        m.unit.kind = unit.enum_of<api::UnitKind>("kind");
        m.size = f.uint("size");
        m.chunks_total = f.uint("chunks_total");
        const json::array& files = f.arr("files");
        if (files.size() > kMaxFiles) {
            raise(ManifestErrc::limit_exceeded, "więcej niż 500 tys. plików");
        }
        m.files.reserve(files.size());
        for (std::size_t i = 0; i < files.size(); ++i) {
            m.files.push_back(read_file(files[i], i));
        }
        validate_manifest(m);
        if (serialize(m) != bytes) {
            raise(ManifestErrc::non_canonical, "ponowny zapis daje inne bajty");
        }
        return m;
    });
}

// ----------------------------------------------------------------------------------------------- EsIndex
bool valid_package_id(api::PackageKind kind, std::string_view id) noexcept {
    // Wyrażenia C-24 (es-manifest-v1 §4).
    static const std::regex gog("^gog:[0-9]{1,20}$");
    static const std::regex gogx("^gogx:[0-9]{1,20}$");
    static const std::regex gogr("^gogr:[A-Za-z0-9_-]{1,64}$");
    static const std::regex rom("^rom:[0-9]{1,20}$");
    static const std::regex emu("^emu:[a-z0-9_]{1,32}:(stable|nightly)$");
    static const std::regex core("^core:[a-z0-9_]{1,64}:(stable|nightly)$");
    static const std::regex bios("^bios:[a-z0-9_]{1,32}$");
    try {
        switch (kind) {
            case api::PackageKind::gog_game:
                return matches(id, gog);
            case api::PackageKind::gog_extras:
                return matches(id, gogx);
            case api::PackageKind::gog_redist:
                return matches(id, gogr);
            case api::PackageKind::rom:
                return matches(id, rom);
            case api::PackageKind::emulator:
                return matches(id, emu);
            case api::PackageKind::emu_core:
                return matches(id, core);
            case api::PackageKind::bios_set:
                return matches(id, bios);
            case api::PackageKind::client_app:
                return id == "client:windows";
        }
    } catch (...) {  // std::regex może rzucić przy złożoności; traktujemy jak niezgodność
        return false;
    }
    return false;
}

MResult<void> validate(const EsIndex& index) {
    return guarded<void>([&] { validate_index(index); });
}

std::string serialize(const EsIndex& index) {
    return canonical_or_throw(write_index(index));
}

MResult<EsIndex> parse_index(std::string_view bytes) {
    auto doc = parse_canonical(bytes);
    if (!doc) {
        return std::unexpected(std::move(doc.error()));
    }
    return guarded<EsIndex>([&] {
        const Fields f(
            *doc, "index",
            {"format", "install", "package", "release", "requires", "signature", "units", "version"});
        check_format(f, "es-index");
        EsIndex x;
        const Fields install(f.need("install"), "install", {"dir"});
        x.install_dir = install.str("dir");
        const Fields package(f.need("package"), "package", {"id", "kind"});
        x.package_id = package.str("id");
        x.package_kind = package.enum_of<api::PackageKind>("kind");
        const Fields release(f.need("release"), "release", {"label", "source"});
        x.release_label = release.str("label");
        const json::value& source = release.need("source");
        if (!source.is_object()) {
            raise(ManifestErrc::non_canonical, "release.source nie jest obiektem");
        }
        x.source_fields = source.get_object();
        const json::value* type = x.source_fields.if_contains("type");
        if (type == nullptr) {
            raise(ManifestErrc::non_canonical, "release.source bez type");
        }
        const std::optional<api::ReleaseSourceType> st =
            api::parse<api::ReleaseSourceType>(json_string(*type, "type"));
        if (!st) {
            raise(ManifestErrc::unsupported_format, "release.source: nieznany type");
        }
        x.source_type = *st;
        x.source_fields.erase("type");
        if (const json::array* req = f.arr_opt("requires")) {
            if (req->size() > kMaxRequires) {
                raise(ManifestErrc::limit_exceeded, "requires: więcej niż 64");
            }
            for (std::size_t i = 0; i < req->size(); ++i) {
                const Fields r((*req)[i], "requires[" + std::to_string(i) + "]", {"package"});
                x.requires_.push_back(r.str("package"));
            }
        }
        const json::array& units = f.arr("units");
        if (units.size() > kMaxUnits) {
            raise(ManifestErrc::limit_exceeded, "więcej niż 1024 jednostki");
        }
        for (std::size_t i = 0; i < units.size(); ++i) {
            x.units.push_back(read_unit(units[i], i));
        }
        if (const json::value* sig = f.find("signature")) {
            if (!sig->is_object()) {
                raise(ManifestErrc::non_canonical, "signature nie jest obiektem");
            }
            x.signature = *sig;
        }
        validate_index(x);
        if (serialize(x) != bytes) {
            raise(ManifestErrc::non_canonical, "ponowny zapis daje inne bajty");
        }
        return x;
    });
}

IndexUnit describe_unit(const EsManifest& m, std::string_view canonical_bytes) {
    IndexUnit u;
    u.key = m.unit.key;
    u.kind = m.unit.kind;
    u.manifest = document_hash(canonical_bytes);
    u.size = m.size;
    u.files = m.files.size();
    for (const File& f : m.files) {
        for (const Chunk& c : f.chunks) {
            u.csize += c.csize;
        }
    }
    return u;
}

MResult<EsManifest> check_manifest_for_unit(const EsIndex& index, std::string_view unit_key,
                                            std::string_view manifest_bytes) {
    const auto it = std::ranges::find(index.units, unit_key, &IndexUnit::key);
    if (it == index.units.end()) {
        return fail(ManifestErrc::hash_mismatch, "brak jednostki w indeksie");
    }
    if (document_hash(manifest_bytes) != it->manifest) {
        return fail(ManifestErrc::hash_mismatch, "SHA-256 manifestu różne od wpisu w indeksie");
    }
    auto m = parse_manifest(manifest_bytes);
    if (!m) {
        return m;
    }
    if (m->unit.key != it->key || m->unit.kind != it->kind) {
        return fail(ManifestErrc::hash_mismatch, "unit.key albo unit.kind różne od wpisu w indeksie");
    }
    const IndexUnit described = describe_unit(*m, manifest_bytes);
    if (described.size != it->size || described.files != it->files || described.csize != it->csize) {
        return fail(ManifestErrc::size_mismatch, "rozmiary manifestu różne od wpisu w indeksie");
    }
    return m;
}

MResult<void> check_index_package(const EsIndex& index, std::string_view expected_package_id) {
    if (index.package_id != expected_package_id) {
        return fail(ManifestErrc::hash_mismatch, "indeks innego pakietu");
    }
    return {};
}

}  // namespace es::manifest
