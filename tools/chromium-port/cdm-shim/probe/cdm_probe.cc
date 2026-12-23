// cdm-probe: the Widevine CDM through libzandex-cdm.so with a small host of
// our own, no Chromium (plans/widevine.md step 3). It loads the CDM, makes an
// instance, asks for a license for a test stream's key (the request goes to
// a license server through curl), and checks the key turns usable; with
// samples (--sample FILE, from make_sample.py) it also decrypts them. Prints "[cdmprobe] SCORE pass=N fail=M".
//
//   cdm-probe CDM.so SHIM.so|--direct [--server URL] [--pssh BASE64] [--sample FILE]
//
// Built against Chromium's media/cdm/api/content_decryption_module.h
// (build.sh probe), for the host (glibc) or Zandex (mlibc + libc++).

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include <deque>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "media/cdm/api/content_decryption_module.h"
#include "../zandex_cdm.h"

namespace {

int gPassed, gFailed;

void check(bool ok, const char* what, const std::string& detail = "") {
    if (ok) ++gPassed;
    else ++gFailed;
    printf("[cdmprobe] %s %s%s%s\n", ok ? "ok  " : "FAIL", what, detail.empty() ? "" : ": ", detail.c_str());
    fflush(stdout);
}

double nowSeconds() {
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    return tv.tv_sec + tv.tv_usec / 1e6;
}

std::vector<uint8_t> base64Decode(const std::string& in) {
    static const std::string chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::vector<uint8_t> out;
    uint32_t acc = 0;
    int bits = 0;
    for (char c : in) {
        if (c == '=') break;
        const size_t v = chars.find(c);
        if (v == std::string::npos) continue;
        acc = (acc << 6) | static_cast<uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<uint8_t>(acc >> bits));
        }
    }
    return out;
}

std::string hex(const uint8_t* p, size_t n) {
    std::string s;
    char b[4];
    for (size_t i = 0; i < n; ++i) {
        snprintf(b, sizeof(b), "%02x", p[i]);
        s += b;
    }
    return s;
}

bool readFile(const std::string& path, std::vector<uint8_t>* out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    uint8_t buf[65536];
    size_t n;
    out->clear();
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out->insert(out->end(), buf, buf + n);
    fclose(f);
    return true;
}

// Tasks run one at a time from main's loop, as Chromium posts them: the CDM
// is never called back into from inside one of its own calls.
std::deque<std::function<void()>> gTasks;
struct Timer {
    double due;
    void* context;
};
std::vector<Timer> gTimers;

class SimpleBuffer : public cdm::Buffer {
public:
    explicit SimpleBuffer(uint32_t capacity) : data_(capacity) {}
    void Destroy() override { delete this; }
    uint32_t Capacity() const override { return static_cast<uint32_t>(data_.size()); }
    uint8_t* Data() override { return data_.data(); }
    void SetSize(uint32_t size) override { size_ = size; }
    uint32_t Size() const override { return size_; }

private:
    std::vector<uint8_t> data_;
    uint32_t size_ = 0;
};

class DecryptedBlock : public cdm::DecryptedBlock {
public:
    void SetDecryptedBuffer(cdm::Buffer* buffer) override { buffer_ = buffer; }
    cdm::Buffer* DecryptedBuffer() override { return buffer_; }
    void SetTimestamp(int64_t t) override { timestamp_ = t; }
    int64_t Timestamp() const override { return timestamp_; }
    ~DecryptedBlock() override {
        if (buffer_) buffer_->Destroy();
    }

private:
    cdm::Buffer* buffer_ = nullptr;
    int64_t timestamp_ = 0;
};

// Storage the CDM asks for: kept in memory for the run.
std::map<std::string, std::vector<uint8_t>> gFiles;

class MemoryFileIO : public cdm::FileIO {
public:
    explicit MemoryFileIO(cdm::FileIOClient* client) : client_(client) {}
    void Open(const char* name, uint32_t len) override {
        name_.assign(name, len);
        printf("[cdmprobe] the CDM opens storage \"%s\"\n", name_.c_str());
        gTasks.push_back([c = client_] { c->OnOpenComplete(cdm::FileIOClient::Status::kSuccess); });
    }
    void Read() override {
        gTasks.push_back([this] {
            const auto& d = gFiles[name_];
            client_->OnReadComplete(cdm::FileIOClient::Status::kSuccess, d.data(), static_cast<uint32_t>(d.size()));
        });
    }
    void Write(const uint8_t* data, uint32_t size) override {
        gFiles[name_].assign(data, data + size);
        gTasks.push_back([c = client_] { c->OnWriteComplete(cdm::FileIOClient::Status::kSuccess); });
    }
    void Close() override { delete this; }

private:
    cdm::FileIOClient* client_;
    std::string name_;
};

class Host : public cdm::Host_10 {
public:
    cdm::ContentDecryptionModule_10* cdm = nullptr;
    int initialized = -1;
    std::map<uint32_t, int> promises;   // id -> 1 resolved, 0 rejected
    std::string sessionId;
    std::vector<uint8_t> licenseRequest;
    bool usableKey = false;
    std::vector<std::vector<uint8_t>> keyIds;

    cdm::Buffer* Allocate(uint32_t capacity) override { return new SimpleBuffer(capacity); }
    void SetTimer(int64_t delay_ms, void* context) override {
        gTimers.push_back({nowSeconds() + delay_ms / 1000.0, context});
    }
    cdm::Time GetCurrentWallTime() override { return nowSeconds(); }
    void OnInitialized(bool success) override {
        initialized = success;
    }
    void OnResolveKeyStatusPromise(uint32_t id, cdm::KeyStatus) override { promises[id] = 1; }
    void OnResolveNewSessionPromise(uint32_t id, const char* session, uint32_t size) override {
        sessionId.assign(session, size);
        promises[id] = 1;
    }
    void OnResolvePromise(uint32_t id) override { promises[id] = 1; }
    void OnRejectPromise(uint32_t id, cdm::Exception exception, uint32_t system_code, const char* msg,
                         uint32_t size) override {
        printf("[cdmprobe] promise %u rejected: exception %d, code %u, %.*s\n", id, static_cast<int>(exception),
               system_code, static_cast<int>(size), msg);
        promises[id] = 0;
    }
    void OnSessionMessage(const char* session, uint32_t session_size, cdm::MessageType type, const char* message,
                          uint32_t message_size) override {
        printf("[cdmprobe] session %.*s: message type %d, %u bytes\n", static_cast<int>(session_size), session,
               static_cast<int>(type), message_size);
        if (type == cdm::MessageType::kLicenseRequest) licenseRequest.assign(message, message + message_size);
    }
    void OnSessionKeysChange(const char*, uint32_t, bool has_additional_usable_key, const cdm::KeyInformation* keys,
                             uint32_t count) override {
        for (uint32_t i = 0; i < count; ++i) {
            printf("[cdmprobe] key %s: status %d\n", hex(keys[i].key_id, keys[i].key_id_size).c_str(),
                   static_cast<int>(keys[i].status));
            if (keys[i].status == cdm::KeyStatus::kUsable) {
                usableKey = true;
                keyIds.emplace_back(keys[i].key_id, keys[i].key_id + keys[i].key_id_size);
            }
        }
        (void)has_additional_usable_key;
    }
    void OnExpirationChange(const char*, uint32_t, cdm::Time) override {}
    void OnSessionClosed(const char*, uint32_t) override {}
    void SendPlatformChallenge(const char*, uint32_t, const char*, uint32_t) override {
        printf("[cdmprobe] the CDM asks for a platform challenge (not here)\n");
        cdm::PlatformChallengeResponse none = {};
        gTasks.push_back([this, none] { cdm->OnPlatformChallengeResponse(none); });
    }
    void EnableOutputProtection(uint32_t) override {}
    void QueryOutputProtectionStatus() override {
        gTasks.push_back([this] {
            cdm->OnQueryOutputProtectionStatus(cdm::kQuerySucceeded, cdm::kLinkTypeInternal, 0);
        });
    }
    void OnDeferredInitializationDone(cdm::StreamType, cdm::Status) override {}
    cdm::FileIO* CreateFileIO(cdm::FileIOClient* client) override { return new MemoryFileIO(client); }
    void RequestStorageId(uint32_t version) override {
        gTasks.push_back([this, version] { cdm->OnStorageId(version, nullptr, 0); });
    }
};

Host gHost;

void* getHost(int version, void* user) {
    printf("[cdmprobe] the CDM asks for host interface %d\n", version);
    return version == cdm::Host_10::kVersion ? static_cast<cdm::Host_10*>(static_cast<Host*>(user)) : nullptr;
}

// Runs posted tasks and due timers until `done` or the deadline.
bool runUntil(const std::function<bool()>& done, double seconds) {
    const double deadline = nowSeconds() + seconds;
    while (!done()) {
        if (nowSeconds() > deadline) return false;
        if (!gTasks.empty()) {
            auto t = std::move(gTasks.front());
            gTasks.pop_front();
            t();
            continue;
        }
        bool fired = false;
        for (size_t i = 0; i < gTimers.size(); ++i) {
            if (gTimers[i].due <= nowSeconds()) {
                void* ctx = gTimers[i].context;
                gTimers.erase(gTimers.begin() + static_cast<long>(i));
                gHost.cdm->TimerExpired(ctx);
                fired = true;
                break;
            }
        }
        if (!fired) usleep(2000);
    }
    return true;
}

// The license exchange: curl posts the request.
bool postLicense(const std::string& server, const std::vector<uint8_t>& request, std::vector<uint8_t>* response) {
    const char* tmp = getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp";
    const std::string req = std::string(tmp) + "/cdmprobe-request.bin", resp = std::string(tmp) + "/cdmprobe-license.bin";
    FILE* f = fopen(req.c_str(), "wb");
    if (!f) return false;
    fwrite(request.data(), 1, request.size(), f);
    fclose(f);
    unlink(resp.c_str());
    const std::string cmd = "curl -sS -f --max-time 30 -H 'Content-Type: application/octet-stream' --data-binary @" +
                            req + " -o " + resp + " '" + server + "'";
    const int rc = system(cmd.c_str());
    return rc == 0 && readFile(resp, response) && !response->empty();
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: cdm-probe CDM.so SHIM.so [--server URL] [--pssh BASE64] [--sample FILE]\n");
        return 2;
    }
    std::string server = "https://cwip-shaka-proxy.appspot.com/no_auth";
    // Shaka's "angel-one" Widevine stream.
    std::string pssh = "AAAAPnBzc2gAAAAA7e+LqXnWSs6jyCfc1R0h7QAAAB4iFnNoYWthX2NlYzJmNjRhYTc4OTBhMTFI49yVmwY=";
    std::string samplePath;
    for (int i = 3; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "--server")) server = argv[i + 1];
        else if (!strcmp(argv[i], "--pssh")) pssh = argv[i + 1];
        else if (!strcmp(argv[i], "--sample")) samplePath = argv[i + 1];
    }

    zandex_cdm z = {};
    if (!strcmp(argv[2], "--direct")) {
        // The host's own loader (glibc's ld.so), to compare with the shim.
        void* lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
        check(lib != nullptr, "dlopen the CDM directly", lib ? "" : dlerror());
        if (!lib) return 1;
        z.initialize_cdm_module = dlsym(lib, "InitializeCdmModule_4");
        z.create_cdm_instance = dlsym(lib, "CreateCdmInstance");
        z.get_cdm_version = dlsym(lib, "GetCdmVersion");
    } else {
        void* shim = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL);
        check(shim != nullptr, "dlopen the shim", shim ? "" : dlerror());
        if (!shim) return 1;
        auto load = reinterpret_cast<zandex_cdm_load_fn>(dlsym(shim, "zandex_cdm_load"));
        check(load != nullptr, "the shim exports zandex_cdm_load");
        if (!load) return 1;
        char err[256] = {0};
        const int lr = load(argv[1], &z, err, sizeof(err));
        check(lr == 0, "load the CDM", err);
        if (lr != 0) return 1;
    }

    reinterpret_cast<void (*)()>(z.initialize_cdm_module)();
    const char* version = reinterpret_cast<const char* (*)()>(z.get_cdm_version)();
    check(version && *version, "GetCdmVersion", version ? version : "");

    using CreateFn = void* (*)(int, const char*, uint32_t, GetCdmHostFunc, void*);
    const char kKeySystem[] = "com.widevine.alpha";
    void* instance = reinterpret_cast<CreateFn>(z.create_cdm_instance)(
        cdm::ContentDecryptionModule_10::kVersion, kKeySystem, sizeof(kKeySystem) - 1, getHost, &gHost);
    check(instance != nullptr, "CreateCdmInstance (interface 10)");
    if (!instance) return 1;
    gHost.cdm = static_cast<cdm::ContentDecryptionModule_10*>(instance);

    gHost.cdm->Initialize(false, false, false);
    runUntil([] { return gHost.initialized >= 0; }, 20);
    check(gHost.initialized == 1, "Initialize");

    const std::vector<uint8_t> init = base64Decode(pssh);
    gHost.cdm->CreateSessionAndGenerateRequest(1, cdm::SessionType::kTemporary, cdm::InitDataType::kCenc, init.data(),
                                               static_cast<uint32_t>(init.size()));
    runUntil([] { return gHost.promises.count(1) && !gHost.licenseRequest.empty(); }, 20);
    check(gHost.promises[1] == 1 && !gHost.licenseRequest.empty(), "a license request",
          std::to_string(gHost.licenseRequest.size()) + " bytes, session " + gHost.sessionId);

    std::vector<uint8_t> license;
    const bool posted = !gHost.licenseRequest.empty() && postLicense(server, gHost.licenseRequest, &license);
    check(posted, "the license server answers", std::to_string(license.size()) + " bytes");
    if (posted) {
        gHost.cdm->UpdateSession(2, gHost.sessionId.data(), static_cast<uint32_t>(gHost.sessionId.size()),
                                 license.data(), static_cast<uint32_t>(license.size()));
        runUntil([] { return gHost.promises.count(2) != 0; }, 20);
        check(gHost.promises[2] == 1 && gHost.usableKey, "the key is usable");
    }

    // Samples (make_sample.py): each decrypted must be H.264 in 4-byte
    // length-prefixed NAL units, as the encrypted bytes are not.
    if (!samplePath.empty()) {
        std::vector<uint8_t> s;
        if (!readFile(samplePath, &s) || s.size() < 8 || memcmp(s.data(), "CDMS", 4) != 0) {
            check(false, "read the samples", samplePath);
        } else {
            uint32_t count;
            memcpy(&count, s.data() + 4, 4);
            size_t at = 8;
            // The CDM returns kNoKey (2) for some samples whatever loads it (the
            // same with glibc's own loader, --direct: samples 2-6 of
            // angel-one's first encrypted fragment); every one it decrypts
            // must be H.264. The pattern is printed to compare runs.
            int good = 0, decrypted = 0, odd = 0;
            std::string why, pattern;
            for (uint32_t i = 0; i < count && at + 40 <= s.size(); ++i) {
                const uint8_t* kid = s.data() + at;
                const uint8_t* iv = kid + 16;
                uint32_t nsub;
                memcpy(&nsub, s.data() + at + 32, 4);
                at += 36;
                std::vector<cdm::SubsampleEntry> subs(nsub);
                for (uint32_t k = 0; k < nsub; ++k) {
                    memcpy(&subs[k].clear_bytes, s.data() + at, 4);
                    memcpy(&subs[k].cipher_bytes, s.data() + at + 4, 4);
                    at += 8;
                }
                uint32_t size;
                memcpy(&size, s.data() + at, 4);
                at += 4;
                if (at + size > s.size()) break;
                cdm::InputBuffer_2 in = {};
                in.data = s.data() + at;
                in.data_size = size;
                in.encryption_scheme = cdm::EncryptionScheme::kCenc;
                in.key_id = kid;
                in.key_id_size = 16;
                in.iv = iv;
                in.iv_size = 16;
                in.subsamples = subs.data();
                in.num_subsamples = nsub;
                in.timestamp = static_cast<int64_t>(i) * 40000;   // microseconds: 25 fps
                DecryptedBlock out;
                const cdm::Status st = gHost.cdm->Decrypt(in, &out);
                pattern += static_cast<char>('0' + static_cast<int>(st));
                if (st == cdm::kSuccess) ++decrypted;
                else if (st != cdm::kNoKey) ++odd;
                bool nalOk = false;
                if (st == cdm::kSuccess && out.DecryptedBuffer() && out.DecryptedBuffer()->Size() == size) {
                    const uint8_t* d = out.DecryptedBuffer()->Data();
                    size_t p = 0;
                    nalOk = true;
                    while (p + 5 <= size) {
                        const uint32_t len = (uint32_t(d[p]) << 24) | (d[p + 1] << 16) | (d[p + 2] << 8) | d[p + 3];
                        const uint8_t type = d[p + 4] & 0x1f;
                        if (len == 0 || p + 4 + len > size || (d[p + 4] & 0x80) || type == 0 || type > 12) {
                            nalOk = false;
                            break;
                        }
                        p += 4 + len;
                    }
                    nalOk = nalOk && p == size;
                }
                if (getenv("CDMPROBE_VERBOSE")) {
                    printf("[cdmprobe] sample %u: %u bytes, %u subsamples (first %u clear + %u), iv %s, status %d%s\n", i,
                           size, nsub, nsub ? subs[0].clear_bytes : 0, nsub ? subs[0].cipher_bytes : 0,
                           hex(iv, 16).c_str(), static_cast<int>(st), nalOk ? ", H.264" : "");
                }
                if (nalOk) ++good;
                else if (st == cdm::kSuccess && why.empty()) why = ", sample " + std::to_string(i) + " is not H.264";
                at += size;
            }
            check(decrypted > 0 && good == decrypted && odd == 0, "Decrypt: what it decrypts is H.264",
                  "statuses " + pattern + why);
        }
    }

    gHost.cdm->Destroy();
    printf("[cdmprobe] SCORE pass=%d fail=%d\n", gPassed, gFailed);
    return gFailed ? 1 : 0;
}
