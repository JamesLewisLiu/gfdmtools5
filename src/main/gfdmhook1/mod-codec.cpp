#include <windows.h>
#include <wincrypt.h>
#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdio>
#include <memory>
#include <span>
#include <iterator>
#include <list>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string_view>
#include <vector>
#include "gfdmhook1/mod-codec.h"
#include "ifs/texbin.hpp"
#include "ifs/3rd_party/lodepng.h"
#include "ifs/log.hpp"
#include "ifs/3rd_party/rapidxml.hpp"
#include "ifs/3rd_party/rapidxml_print.hpp"

config_t::config_t() {}
config_t config;
static thread_local const gfdm_mod_backend *current_backend;
struct BackendScope {
    const gfdm_mod_backend *previous;
    explicit BackendScope(const gfdm_mod_backend *value):previous(current_backend){current_backend=value;}
    ~BackendScope(){current_backend=previous;}
};
static void warn(const char *,const char *format,...)
{
    char text[2048];va_list args;va_start(args,format);
    vsnprintf(text,sizeof(text),format,args);va_end(args);
    if(current_backend && current_backend->log)current_backend->log(1,text);
}
static void detail(const char *,const char *format,...)
{
    char text[2048];va_list args;va_start(args,format);
    vsnprintf(text,sizeof(text),format,args);va_end(args);
    if(current_backend && current_backend->log)current_backend->log(3,text);
}
log_formatter_t imp_log_body_fatal=warn,imp_log_body_warning=warn;
log_formatter_t imp_log_body_info=detail,imp_log_body_misc=detail;

namespace {
#define GFDM_CODEC_STRING2(x) #x
#define GFDM_CODEC_STRING(x) GFDM_CODEC_STRING2(x)
#ifndef GITREV
#define GITREV standalone
#endif
const std::string codec_version="codec2|" GFDM_CODEC_STRING(GITREV) "|";
constexpr size_t limit=128*1024*1024;
std::mutex codec_mutex;
struct Entry {std::string plan,output,stamp;};
std::map<std::string,Entry> memory_cache;
std::set<std::string> reported_errors;
std::string lower(std::string value)
{for(char &c:value)if(c>='A'&&c<='Z')c+='a'-'A';return value;}
std::string stamp(const std::string &path)
{
    HANDLE h=CreateFileA(path.c_str(),0,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(h==INVALID_HANDLE_VALUE)return {};
    BY_HANDLE_FILE_INFORMATION i{};bool ok=GetFileInformationByHandle(h,&i)!=0;CloseHandle(h);
    if(!ok)return {};
    char text[80];
    snprintf(text, sizeof(text), "%lu:%lu:%lu:%lu:%lu:%lu:%lu", i.dwVolumeSerialNumber,
        i.nFileIndexHigh, i.nFileIndexLow, i.nFileSizeHigh, i.nFileSizeLow,
        i.ftLastWriteTime.dwHighDateTime, i.ftLastWriteTime.dwLowDateTime);
    return text;
}
std::string hash(const void *data,size_t size)
{
    HCRYPTPROV provider=0;HCRYPTHASH h=0;std::array<unsigned char,32> digest{};DWORD n=digest.size();
    if(size>MAXDWORD || !CryptAcquireContextA(&provider,nullptr,nullptr,PROV_RSA_AES,CRYPT_VERIFYCONTEXT))
        throw std::runtime_error("Cannot initialize mod cache hash");
    bool ok=CryptCreateHash(provider,CALG_SHA_256,0,0,&h) &&
        CryptHashData(h,static_cast<const BYTE*>(data),static_cast<DWORD>(size),0) &&
        CryptGetHashParam(h,HP_HASHVAL,digest.data(),&n,0);
    if (h) CryptDestroyHash(h);
    CryptReleaseContext(provider, 0);
    if(!ok)throw std::runtime_error("Cannot hash mod cache input");
    constexpr char digits[] = "0123456789abcdef";
    std::string out(digest.size() * 2, '0');
    size_t i = 0;
    for (unsigned char b : digest) {
        out[i++] = digits[b >> 4];
        out[i++] = digits[b & 15];
    }
    return out;
}

std::vector<unsigned char> read(const std::string &path)
{
    HANDLE h = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot read mod input");
    std::unique_ptr<void, decltype(&CloseHandle)> file(h, CloseHandle);
    LARGE_INTEGER size;
    if (!GetFileSizeEx(h, &size) || size.QuadPart < 0 || size.QuadPart > limit)
        throw std::runtime_error("Invalid mod input size (128 MiB limit)");
    std::vector<unsigned char> bytes(static_cast<size_t>(size.QuadPart));
    DWORD count;
    if (!bytes.empty() && (!ReadFile(h, bytes.data(), bytes.size(), &count, nullptr) ||
                           count != bytes.size()))
        throw std::runtime_error("Short mod input read");
    return bytes;
}

bool regular(const std::string &path)
{
    DWORD a = GetFileAttributesA(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
}

// A single live enumeration serves both whole-file overrides and conversions.
// The AVS mount uses narrow paths. Never map an unrepresentable filename to
// an unrelated best-fit alias in the active code page.
template<class Visit>
void enumerate(const std::string &folder, bool directories, Visit visit)
{
    wchar_t pattern[MAX_PATH];
    int n = MultiByteToWideChar(CP_ACP, 0, folder.c_str(), -1, pattern, MAX_PATH);
    if (!n || n + 2 > MAX_PATH) return;
    wcscpy(pattern + n - 1, L"/*");
    WIN32_FIND_DATAW item;
    HANDLE h = FindFirstFileW(pattern, &item);
    if (h == INVALID_HANDLE_VALUE) return;
    std::unique_ptr<void, decltype(&FindClose)> search(h, FindClose);
    do {
        if ((item.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            bool(item.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != directories ||
            !wcscmp(item.cFileName, L".") || !wcscmp(item.cFileName, L".."))
            continue;
        char name[MAX_PATH];
        if (!WideCharToMultiByte(CP_ACP, 0, item.cFileName, -1, name, MAX_PATH, nullptr, nullptr) ||
            !MultiByteToWideChar(CP_ACP, 0, name, -1, pattern, MAX_PATH) ||
            wcscmp(item.cFileName, pattern))
            continue;
        visit(name);
    } while (FindNextFileW(h, &item));
}

void make_cache_dir(const std::string &path)
{
    if (CreateDirectoryA(path.c_str(), nullptr)) return;
    DWORD attr = GetFileAttributesA(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY) ||
        (attr & FILE_ATTRIBUTE_REPARSE_POINT))
        throw std::runtime_error("Cannot create mod cache directory");
}

std::string temp_name(const std::string &path)
{
    return path + "." + std::to_string(GetCurrentProcessId()) + "." +
        std::to_string(GetCurrentThreadId()) + ".tmp";
}

void atomic_text(const std::string &path, const std::string &text)
{
    auto temp = temp_name(path);
    FILE *file = fopen(temp.c_str(), "wb");
    if (!file) throw std::runtime_error("Cannot open mod cache");
    bool written = fwrite(text.data(), 1, text.size(), file) == text.size();
    if (fclose(file) || !written ||
        !MoveFileExA(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileA(temp.c_str());
        throw std::runtime_error("Cannot publish mod cache");
    }
}

rapidxml::xml_node<> *xml_root(rapidxml::xml_document<> &doc)
{
    rapidxml::xml_node<> *result=nullptr;
    for(auto n=doc.first_node();n;n=n->next_sibling())if(n->type()==rapidxml::node_element) {
        if (result) throw std::runtime_error("XML must have one root element");
        result = n;
    }
    if (!result) throw std::runtime_error("XML has no root element");
    return result;
}
std::vector<char> xml_bytes(std::span<const unsigned char> bytes,const gfdm_mod_backend &backend)
{
    if(!bytes.empty()&&bytes.front()==0xa0) {
        unsigned char *decoded=nullptr;size_t size=0;
        if(!backend.xml_text || !backend.release || !backend.xml_text(bytes.data(),bytes.size(),&decoded,&size))
            throw std::runtime_error("Cannot decode binary XML");
        std::unique_ptr<unsigned char, decltype(backend.release)> owner(decoded, backend.release);
        std::vector<char> result(decoded, decoded + size);
        result.push_back(0);
        return result;
    }
    std::vector<char> result(bytes.begin(),bytes.end());result.push_back(0);return result;
}
}

extern "C" gfdm_mod_result gfdm_mod_resolve(const char *root, const char *relative,
    const gfdm_mod_backend *backend, char *output, size_t capacity)
{
    if (!root || !relative || !backend || !output) return GFDM_MOD_NONE;
    std::string plan, complete;
    auto publish = [&](const std::string &path, gfdm_mod_result kind) {
        if (path.empty() || path.size() >= capacity) return GFDM_MOD_NONE;
        memcpy(output, path.c_str(), path.size() + 1);
        return kind;
    };
    try {
        std::string rel = relative;
        std::replace(rel.begin(), rel.end(), '\\', '/');
        if (rel.empty() || rel.front() == '/' || rel.find(':') != std::string::npos)
            return GFDM_MOD_NONE;
        std::string_view rest(rel);
        for (;;) {
            auto end = rest.find('/');
            auto part = rest.substr(0, end);
            if (part.empty() || part == ".." || part == ".") return GFDM_MOD_NONE;
            if (end == rest.npos) break;
            rest.remove_prefix(end + 1);
        }

        std::vector<std::string> mods;
        enumerate(root, true, [&](const char *name) {
            if (_stricmp(name, "_cache")) mods.emplace_back(name);
        });
        if (mods.empty()) return GFDM_MOD_NONE;
        std::sort(mods.begin(), mods.end(), [](const auto &a, const auto &b) {
            return _stricmp(a.c_str(), b.c_str()) < 0;
        });

        auto extension = rest.size() > 4 ? lower(rel.substr(rel.size() - 4)) : "";
        std::map<std::string, std::string> pngs;
        std::vector<std::string> merges;
        for (const auto &mod : mods) {
            auto file = std::string(root) + "/" + mod + "/" + rel;
            if (complete.empty() && regular(file)) complete = file;
            if (extension == ".xml") {
                file.replace(file.size() - 4, 4, ".merged.xml");
                if (regular(file)) merges.push_back(std::move(file));
            } else if (extension == ".bin") {
                file.resize(file.size() - 4);
                DWORD attrs = GetFileAttributesA(file.c_str());
                if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) ||
                    (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
                    continue;
                auto scan = [&](const std::string &folder) {
                    enumerate(folder, false, [&](const char *leaf) {
                        size_t n = strlen(leaf);
                        if (n <= 4 || _stricmp(leaf + n - 4, ".png")) return;
                        std::string name(leaf, n - 4);
                        for (char &c : name) if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
                        pngs.try_emplace(std::move(name), folder + "/" + leaf);
                    });
                };
                scan(file);
                auto nested = file + "/tex";
                attrs = GetFileAttributesA(nested.c_str());
                if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) &&
                    !(attrs & FILE_ATTRIBUTE_REPARSE_POINT))
                    scan(nested);
            } else if (!complete.empty()) {
                break;
            }
        }
        if (pngs.empty() && merges.empty()) return publish(complete, GFDM_MOD_FILE);

        // Only actual patch work shares state or needs serialization.
        std::lock_guard<std::mutex> lock(codec_mutex);
        BackendScope scope(backend);
        std::vector<std::string> inputs;
        if (!complete.empty()) inputs.push_back(complete);
        for (const auto &[name, path] : pngs) inputs.push_back(path);
        inputs.insert(inputs.end(), merges.begin(), merges.end());
        char absolute[MAX_PATH];
        DWORD n = GetFullPathNameA(root, MAX_PATH, absolute, nullptr);
        if (!n || n >= MAX_PATH) throw std::runtime_error("Invalid mod root");
        const auto key = lower(std::string(absolute) + "/" + rel);
        auto make_plan = [&]() {
            auto result = key + "|" + codec_version;
            for (const auto &path : inputs) {
                auto id = stamp(path);
                if (id.empty()) throw std::runtime_error("Cannot identify mod input");
                result += path + ":" + id + "|";
            }
            return result;
        };
        plan = make_plan();
        auto found = memory_cache.find(key);
        if (found != memory_cache.end() && found->second.plan == plan &&
            regular(found->second.output) && stamp(found->second.output) == found->second.stamp)
            return publish(found->second.output, GFDM_MOD_GENERATED);

        std::vector<unsigned char> replacement;
        std::unique_ptr<unsigned char, decltype(backend->release)> native(nullptr, backend->release);
        std::span<const unsigned char> base;
        if (!complete.empty()) {
            replacement = read(complete);
            base = replacement;
        } else {
            unsigned char *data = nullptr;
            size_t size = 0;
            if (!backend->read_base || !backend->release) throw std::runtime_error("No native mod base reader");
            int result = backend->read_base(backend->context, &data, &size);
            if (result < 0) throw std::runtime_error("Native mod base read failed");
            if (result > 0) {
                native.reset(data);
                if (size > limit || (!data && size)) throw std::runtime_error("Invalid mod base size");
                base = {data, size};
            }
        }
        std::string fingerprint=plan+hash(base.data(),base.size());
        auto cache = std::string(root) + "/_cache";
        make_cache_dir(cache);
        auto generated = cache + "/generated";
        make_cache_dir(generated);
        auto destination = generated + "/" + hash(fingerprint.data(), fingerprint.size()) + extension;
        auto checksum = destination + ".sha256";
        if (destination.size() >= capacity) return publish(complete, GFDM_MOD_FILE);
        WIN32_FILE_ATTRIBUTE_DATA info;
        if (regular(destination) && regular(checksum) &&
            GetFileAttributesExA(checksum.c_str(), GetFileExInfoStandard, &info) &&
            info.nFileSizeHigh == 0 && info.nFileSizeLow == 64) {
            auto content = read(destination), expected = read(checksum);
            if (hash(content.data(),content.size()) == std::string(expected.begin(), expected.end())) {
                memory_cache[key] = {plan, destination, stamp(destination)};
                return publish(destination, GFDM_MOD_GENERATED);
            }
        }
        std::string written;
        if(extension==".xml") {
            if(base.empty())throw std::runtime_error("Merged XML requires a base document");
            std::list<std::vector<char>> storage;storage.push_back(xml_bytes(base,*backend));
            rapidxml::xml_document<> document;document.parse<rapidxml::parse_declaration_node|rapidxml::parse_no_utf8>(storage.back().data());
            auto target=xml_root(document);
            for(const auto &path:merges) {
                storage.push_back(xml_bytes(read(path),*backend));rapidxml::xml_document<> fragment;
                fragment.parse<rapidxml::parse_declaration_node|rapidxml::parse_no_utf8>(storage.back().data());auto source=xml_root(fragment);
                if(std::string(source->name(),source->name_size())!=std::string(target->name(),target->name_size()))throw std::runtime_error("Merged XML root differs from base");
                for(auto child=source->first_node();child;child=child->next_sibling())target->append_node(document.clone_node(child));
            }
            rapidxml::print(std::back_inserter(written),document,0);atomic_text(destination,written);
        } else {
            Texbin texture;
            if(!base.empty()) {
                auto original=Texbin::from_bytes(base);if(!original)throw std::runtime_error("PNG target is not a supported texbin");texture=std::move(*original);
            }
            for(const auto &[name,path]:pngs) {
                auto input=read(path);LodePNGState state;lodepng_state_init(&state);
                unsigned width=0,height=0;
                unsigned error=lodepng_inspect(&width,&height,&state,input.data(),input.size());
                lodepng_state_cleanup(&state);
                if(error||!width||!height||static_cast<uint64_t>(width)*height*4>64*1024*1024)
                    throw std::runtime_error("Invalid or oversized PNG replacement");
                if(!texture.add_or_replace_image(name.c_str(),input))throw std::runtime_error("PNG replacement rejected");
            }
            auto temporary=temp_name(destination);
            try {
                if (!texture.save(temporary.c_str()))
                    throw std::runtime_error("Cannot encode texbin cache");
                if (!MoveFileExA(temporary.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING))
                    throw std::runtime_error("Cannot publish texbin cache");
            } catch (...) {
                DeleteFileA(temporary.c_str());
                throw;
            }
        }
        /* Changes while rebuilding are retried on the next open, not cached. */
        auto encoded=read(destination);atomic_text(checksum,hash(encoded.data(),encoded.size()));
        if (make_plan() != plan) throw std::runtime_error("Mod input changed during conversion");
        memory_cache[key] = {plan, destination, stamp(destination)};
        return publish(destination, GFDM_MOD_GENERATED);
    } catch (const std::exception &error) {
        std::lock_guard<std::mutex> lock(codec_mutex);
        if (reported_errors.insert(plan + error.what()).second && backend->log)
            backend->log(1, error.what());
    } catch (...) {
        if (backend->log) backend->log(1, "Unknown mod converter failure");
    }
    // A concurrent removal during conversion must not return a stale override.
    return !complete.empty() && regular(complete)
        ? publish(complete, GFDM_MOD_FILE) : GFDM_MOD_NONE;
}
