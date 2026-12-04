#include <cpu/user/user.hpp>
#include <common/krandom.hpp>
#include <common/ports.hpp>
#include <common/sha256.hpp>
#include <common/string.hpp>
#include <cpu/cereal/cereal.hpp>
#include <fs/vfs/vfs.hpp>
#include <memory/pmm.hpp>
#include <time/time.hpp>

namespace {

constexpr uint32_t kIterations = 10000;   // PBKDF2 rounds (about 0.1 s a check)
constexpr const char* kDatabase = "/config/users.db";
constexpr const char* kDatabaseNew = "/config/users.db.new";

void copyString(char* out, size_t size, const char* text) {
    size_t n = 0;
    for (; text && text[n] && n + 1 < size; ++n) out[n] = text[n];
    out[n] = '\0';
}

void appendString(char* out, size_t size, const char* text) {
    size_t n = 0;
    while (out[n]) ++n;
    for (; text && *text && n + 1 < size; ++text) out[n++] = *text;
    out[n] = '\0';
}

void appendNumber(char* out, size_t size, uint64_t value) {
    char digits[24];
    int n = 0;
    do {
        digits[n++] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value && n < 23);
    char text[24];
    for (int i = 0; i < n; ++i) text[i] = digits[n - 1 - i];
    text[n] = '\0';
    appendString(out, size, text);
}

void appendHex(char* out, size_t size, const uint8_t* data, size_t length) {
    const char* hex = "0123456789abcdef";
    char pair[3] = {};
    for (size_t i = 0; i < length; ++i) {
        pair[0] = hex[data[i] >> 4];
        pair[1] = hex[data[i] & 15];
        appendString(out, size, pair);
    }
}

bool parseHex(const char* text, size_t length, uint8_t* out, size_t outLength) {
    if (length != outLength * 2) return false;
    for (size_t i = 0; i < outLength; ++i) {
        uint8_t v = 0;
        for (int k = 0; k < 2; ++k) {
            const char c = text[2 * i + k];
            v = static_cast<uint8_t>(v << 4);
            if (c >= '0' && c <= '9') v |= static_cast<uint8_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint8_t>(c - 'a' + 10);
            else return false;
        }
        out[i] = v;
    }
    return true;
}

uint64_t parseNumber(const char* text, size_t length) {
    uint64_t v = 0;
    for (size_t i = 0; i < length && text[i] >= '0' && text[i] <= '9'; ++i) v = v * 10 + static_cast<uint64_t>(text[i] - '0');
    return v;
}

bool constantTimeEqual(const uint8_t* a, const uint8_t* b, size_t n) {
    uint8_t diff = 0;
    for (size_t i = 0; i < n; ++i) diff |= static_cast<uint8_t>(a[i] ^ b[i]);
    return diff == 0;
}

void writeFile(const char* path, const char* contents, uint32_t mode) {
    FileDescriptor* fd = nullptr;
    // O_WRONLY | O_CREAT | O_TRUNC
    if (VFS::get().open(path, 0x1 | 0100 | 01000, &fd, mode) != 0 || !fd) {
        return;
    }
    uint64_t len = 0;
    while (contents[len]) len++;
    if (len > 0) VFS::get().write(fd, contents, len);
    VFS::get().close(fd);
}

// QEMU's fw_cfg file `name` (opt/...), as text; false when there is none
// (or no QEMU: a PC does not decode the ports, reads give 0xFF).
bool fwCfgString(const char* name, char* out, size_t size) {
    outw(0x510, 0x0000);
    const char signature[4] = { 'Q', 'E', 'M', 'U' };
    for (char c : signature) {
        if (inb(0x511) != static_cast<uint8_t>(c)) return false;
    }
    outw(0x510, 0x0019);   // the file directory
    uint32_t count = 0;
    for (int i = 0; i < 4; ++i) count = (count << 8) | inb(0x511);
    if (count > 4096) return false;
    for (uint32_t f = 0; f < count; ++f) {
        uint32_t fileSize = 0;
        for (int i = 0; i < 4; ++i) fileSize = (fileSize << 8) | inb(0x511);
        uint16_t select = static_cast<uint16_t>(inb(0x511) << 8);
        select |= inb(0x511);
        inb(0x511);
        inb(0x511);
        char fileName[56];
        for (int i = 0; i < 56; ++i) fileName[i] = static_cast<char>(inb(0x511));
        fileName[55] = '\0';
        if (strcmp(fileName, name) != 0) continue;
        outw(0x510, select);
        size_t n = 0;
        for (; n < fileSize && n + 1 < size; ++n) out[n] = static_cast<char>(inb(0x511));
        while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\0')) --n;
        out[n] = '\0';
        return n > 0;
    }
    return false;
}

void log(const char* a, const char* b = "", const char* c = "") {
    char line[200] = "[accounts] ";
    appendString(line, sizeof(line), a);
    appendString(line, sizeof(line), b);
    appendString(line, sizeof(line), c);
    appendString(line, sizeof(line), "\n");
    Cereal::get().write(line);
}

}  // namespace

UserManager& UserManager::get() {
    static UserManager instance;
    return instance;
}

void UserManager::initialize() {
    if (initialized) return;
    for (uint32_t i = 0; i < MAX_USERS; i++) {
        users[i].valid  = false;
        users[i].locked = false;
    }
    nextUID     = FIRST_USER_UID;
    userCount   = 0;
    initialized = true;
    createRootUser();
}

void UserManager::hashInto(User& u, const char* password) {
    kernel_fill_entropy(u.salt, sizeof(u.salt));
    pbkdf2_sha256(reinterpret_cast<const uint8_t*>(password), strlen(password), u.salt, sizeof(u.salt), kIterations, u.hash);
}

bool UserManager::verify(const User& u, const char* password) const {
    if (u.flags & UserNoPassword) return password && password[0] == '\0';
    if (!password) return false;
    uint8_t hash[32];
    pbkdf2_sha256(reinterpret_cast<const uint8_t*>(password), strlen(password), u.salt, sizeof(u.salt), kIterations, hash);
    return constantTimeEqual(hash, u.hash, sizeof(hash));
}

void UserManager::createRootUser() {
    User& root = users[0];
    memset(&root, 0, sizeof(root));
    root.uid   = ROOT_UID;
    root.gid   = ROOT_GID;
    // Hidden from the sign-in screen until given a password of its own; the
    // old one stays for the programs that log in as root.
    root.flags = UserAdmin | UserHidden;
    hashInto(root, "root");
    root.valid = true;
    copyString(root.username, MAX_USERNAME_LEN, "root");
    copyString(root.displayName, MAX_DISPLAY_LEN, "root");
    copyString(root.homeDir, MAX_HOME_LEN, "/root");
    copyString(root.shell, MAX_SHELL_LEN, "/bin/bash");
    userCount++;
}

void UserManager::startStorage(bool installed) {
    persistent_ = installed;
    live_ = !installed;
    char forced[MAX_USERNAME_LEN] = {};
    if (fwCfgString("opt/instantos/autologin", forced, sizeof(forced))) {
        copyString(forcedAutoLogin_, sizeof(forcedAutoLogin_), forced);
        log("signs in as ", forcedAutoLogin_, " (fw_cfg opt/instantos/autologin)");
    }
    if (persistent_) {
        VFS::get().mkdir("/config", 0755);
        load();
    } else {
        // The live image: one account without a password.
        const uint32_t uid = addAccount("live", "Live", "", UserAdmin);
        if (uid == INVALID_UID) log("could not make the live account");
    }
    writeEtc();
}

void UserManager::load() {
    FileDescriptor* fd = nullptr;
    if (VFS::get().open(kDatabase, 0, &fd, 0) != 0 || !fd) {
        if (VFS::get().open(kDatabaseNew, 0, &fd, 0) != 0 || !fd) {
            log("no ", kDatabase, " yet: the first start makes an account");
            return;
        }
    }
    static char text[16384];
    int64_t total = 0;
    for (;;) {
        const int64_t got = VFS::get().read(fd, text + total, sizeof(text) - 1 - static_cast<uint64_t>(total));
        if (got <= 0) break;
        total += got;
        if (static_cast<uint64_t>(total) >= sizeof(text) - 1) break;
    }
    VFS::get().close(fd);
    text[total] = '\0';
    // uid:gid:flags:name:display:salt:hash:home:shell:created:changed
    int loaded = 0;
    char* line = text;
    while (*line) {
        char* end = line;
        while (*end && *end != '\n') ++end;
        const bool more = *end != '\0';
        *end = '\0';
        const char* field[11] = {};
        size_t length[11] = {};
        int n = 0;
        const char* p = line;
        while (n < 11) {
            field[n] = p;
            while (*p && *p != ':') ++p;
            length[n] = static_cast<size_t>(p - field[n]);
            ++n;
            if (!*p) break;
            ++p;
        }
        if (*line != '#' && n == 11 && length[3] > 0 && length[3] < MAX_USERNAME_LEN) {
            User u {};
            u.uid = static_cast<uint32_t>(parseNumber(field[0], length[0]));
            u.gid = static_cast<uint32_t>(parseNumber(field[1], length[1]));
            u.flags = static_cast<uint32_t>(parseNumber(field[2], length[2]));
            memcpy(u.username, field[3], length[3]);
            memcpy(u.displayName, field[4], length[4] < MAX_DISPLAY_LEN ? length[4] : MAX_DISPLAY_LEN - 1);
            const bool ok = parseHex(field[5], length[5], u.salt, sizeof(u.salt)) &&
                            parseHex(field[6], length[6], u.hash, sizeof(u.hash));
            memcpy(u.homeDir, field[7], length[7] < MAX_HOME_LEN ? length[7] : MAX_HOME_LEN - 1);
            memcpy(u.shell, field[8], length[8] < MAX_SHELL_LEN ? length[8] : MAX_SHELL_LEN - 1);
            u.createdUnix = parseNumber(field[9], length[9]);
            u.passwordChangedUnix = parseNumber(field[10], length[10]);
            u.valid = true;
            if (ok) {
                if (u.uid == ROOT_UID) {
                    users[0] = u;   // root's own, as it was set
                    ++loaded;
                } else if (!uidExists(u.uid) && !nameExists(u.username)) {
                    const int slot = findFreeSlot();
                    if (slot >= 0) {
                        users[slot] = u;
                        ++userCount;
                        ++loaded;
                        if (u.uid >= nextUID) nextUID = u.uid + 1;
                    }
                }
            }
        }
        line = more ? end + 1 : end;
    }
    char count[16] = {};
    appendNumber(count, sizeof(count), static_cast<uint64_t>(loaded));
    log("read ", count, " accounts from /config/users.db");
}

void UserManager::save() {
    if (persistent_) {
        static char text[16384];
        text[0] = '\0';
        appendString(text, sizeof(text), "# InstantOS accounts: uid:gid:flags:name:display:salt:hash:home:shell:created:changed\n");
        for (uint32_t i = 0; i < MAX_USERS; ++i) {
            const User& u = users[i];
            if (!u.valid) continue;
            appendNumber(text, sizeof(text), u.uid);
            appendString(text, sizeof(text), ":");
            appendNumber(text, sizeof(text), u.gid);
            appendString(text, sizeof(text), ":");
            appendNumber(text, sizeof(text), u.flags);
            appendString(text, sizeof(text), ":");
            appendString(text, sizeof(text), u.username);
            appendString(text, sizeof(text), ":");
            appendString(text, sizeof(text), u.displayName);
            appendString(text, sizeof(text), ":");
            appendHex(text, sizeof(text), u.salt, sizeof(u.salt));
            appendString(text, sizeof(text), ":");
            appendHex(text, sizeof(text), u.hash, sizeof(u.hash));
            appendString(text, sizeof(text), ":");
            appendString(text, sizeof(text), u.homeDir);
            appendString(text, sizeof(text), ":");
            appendString(text, sizeof(text), u.shell);
            appendString(text, sizeof(text), ":");
            appendNumber(text, sizeof(text), u.createdUnix);
            appendString(text, sizeof(text), ":");
            appendNumber(text, sizeof(text), u.passwordChangedUnix);
            appendString(text, sizeof(text), "\n");
        }
        writeFile(kDatabaseNew, text, 0600);
        VFS::get().unlink(kDatabase);
        VFS::get().rename(kDatabaseNew, kDatabase);
    }
    writeEtc();
}

// /etc/passwd and /etc/group for mlibc programs (whoami, bash's prompt).
void UserManager::writeEtc() {
    static char passwd[8192];
    static char group[4096];
    passwd[0] = group[0] = '\0';
    appendString(group, sizeof(group), "root:x:0:\nusers:x:100:");
    bool first = true;
    for (uint32_t i = 0; i < MAX_USERS; ++i) {
        const User& u = users[i];
        if (!u.valid) continue;
        appendString(passwd, sizeof(passwd), u.username);
        appendString(passwd, sizeof(passwd), ":x:");
        appendNumber(passwd, sizeof(passwd), u.uid);
        appendString(passwd, sizeof(passwd), ":");
        appendNumber(passwd, sizeof(passwd), u.gid);
        appendString(passwd, sizeof(passwd), ":");
        appendString(passwd, sizeof(passwd), u.displayName);
        appendString(passwd, sizeof(passwd), ":");
        appendString(passwd, sizeof(passwd), u.uid == ROOT_UID ? "/" : u.homeDir);
        appendString(passwd, sizeof(passwd), ":");
        appendString(passwd, sizeof(passwd), u.shell);
        appendString(passwd, sizeof(passwd), "\n");
        if (u.uid != ROOT_UID) {
            if (!first) appendString(group, sizeof(group), ",");
            appendString(group, sizeof(group), u.username);
            first = false;
        }
    }
    appendString(group, sizeof(group), "\n");
    for (uint32_t i = 0; i < MAX_USERS; ++i) {
        const User& u = users[i];
        if (!u.valid || u.uid == ROOT_UID) continue;
        appendString(group, sizeof(group), u.username);
        appendString(group, sizeof(group), ":x:");
        appendNumber(group, sizeof(group), u.gid);
        appendString(group, sizeof(group), ":\n");
    }
    writeFile("/etc/passwd", passwd, 0644);
    writeFile("/etc/group", group, 0644);
}

void UserManager::makeHome(const User& u) {
    if (live_) VFS::get().mkdir("/tmp/home", 0755);
    VFS::get().mkdir(u.homeDir, 0755);
}

uint32_t UserManager::addAccount(const char* username, const char* displayName, const char* password, uint32_t flags) {
    if (!initialized || !username || !username[0] || strlen(username) >= MAX_USERNAME_LEN) return INVALID_UID;
    if (nameExists(username)) return INVALID_UID;
    const int slot = findFreeSlot();
    if (slot < 0) return INVALID_UID;
    const uint32_t uid = allocateUID();
    if (uid == INVALID_UID) return INVALID_UID;
    User& u = users[slot];
    memset(&u, 0, sizeof(u));
    u.uid = uid;
    u.gid = uid;
    u.flags = flags & (UserAdmin | UserAutoLogin | UserHidden);
    copyString(u.username, MAX_USERNAME_LEN, username);
    copyString(u.displayName, MAX_DISPLAY_LEN, displayName && displayName[0] ? displayName : username);
    // Home folders: /Users/<name> (plans/layout.md); the live image's in /tmp.
    copyString(u.homeDir, MAX_HOME_LEN, live_ ? "/tmp/home/" : "/Users/");
    appendString(u.homeDir, MAX_HOME_LEN, username);
    copyString(u.shell, MAX_SHELL_LEN, "/bin/bash");
    u.createdUnix = time_get_unix();
    u.valid = true;
    ++userCount;
    setPassword(uid, password ? password : "");
    if (flags & UserAutoLogin) setFlags(uid, UserAutoLogin, UserAutoLogin);
    makeHome(u);
    log("added ", username, (flags & UserAdmin) ? " (administrator)" : "");
    return uid;
}

bool UserManager::addUser(const char* username,
                          const char* password,
                          uint32_t    uid,
                          uint32_t    gid,
                          const char* homeDir,
                          const char* shell) {
    if (!initialized || !username || !password) return false;
    if (uid == INVALID_UID) uid = allocateUID();
    if (uidExists(uid) || nameExists(username)) return false;
    int slot = findFreeSlot();
    if (slot < 0) return false;
    User& u = users[slot];
    memset(&u, 0, sizeof(u));
    u.uid = uid;
    u.gid = gid;
    hashInto(u, password);
    u.valid = true;
    copyString(u.username, MAX_USERNAME_LEN, username);
    copyString(u.displayName, MAX_DISPLAY_LEN, username);
    copyString(u.homeDir, MAX_HOME_LEN, homeDir ? homeDir : "");
    copyString(u.shell, MAX_SHELL_LEN, shell ? shell : "/bin/bash");
    userCount++;
    return true;
}

bool UserManager::uidExists(uint32_t uid) const {
    for (uint32_t i = 0; i < MAX_USERS; i++) {
        if (users[i].valid && users[i].uid == uid) return true;
    }
    return false;
}

bool UserManager::nameExists(const char* username) const {
    if (!username) return false;
    for (uint32_t i = 0; i < MAX_USERS; i++) {
        if (users[i].valid && strncmp(users[i].username, username, MAX_USERNAME_LEN) == 0) return true;
    }
    return false;
}

int UserManager::findFreeSlot() const {
    for (uint32_t i = 0; i < MAX_USERS; i++) {
        if (!users[i].valid) return static_cast<int>(i);
    }
    return -1;
}

bool UserManager::removeUser(uint32_t uid) {
    if (!initialized || uid == ROOT_UID) return false;
    for (uint32_t i = 0; i < MAX_USERS; i++) {
        if (users[i].valid && users[i].uid == uid) {
            users[i].valid = false;
            userCount--;
            log("removed ", users[i].username);
            return true;
        }
    }
    return false;
}

bool UserManager::lockUser(uint32_t uid) {
    User* u = getUserByUID(uid);
    if (!u) return false;
    u->locked = true;
    return true;
}

bool UserManager::unlockUser(uint32_t uid) {
    User* u = getUserByUID(uid);
    if (!u) return false;
    u->locked = false;
    return true;
}

bool UserManager::setPassword(uint32_t uid, const char* newPassword) {
    if (!newPassword) return false;
    User* u = getUserByUID(uid);
    if (!u) return false;
    if (newPassword[0] == '\0') {
        u->flags |= UserNoPassword;
        memset(u->hash, 0, sizeof(u->hash));
    } else {
        u->flags &= ~UserNoPassword;
        hashInto(*u, newPassword);
    }
    // root comes onto the sign-in screen once given a password by hand.
    if (uid == ROOT_UID && newPassword[0]) u->flags &= ~UserHidden;
    u->passwordChangedUnix = time_get_unix();
    return true;
}

bool UserManager::setDisplayName(uint32_t uid, const char* displayName) {
    User* u = getUserByUID(uid);
    if (!u || !displayName || !displayName[0]) return false;
    for (const char* c = displayName; *c; ++c) {
        if (*c == ':' || *c == '\n') return false;
    }
    copyString(u->displayName, MAX_DISPLAY_LEN, displayName);
    return true;
}

bool UserManager::setFlags(uint32_t uid, uint32_t flags, uint32_t mask) {
    User* u = getUserByUID(uid);
    if (!u) return false;
    mask &= UserAdmin | UserAutoLogin | UserHidden;
    if ((mask & UserAdmin) && !(flags & UserAdmin) && (u->flags & UserAdmin) && adminCount() <= 1) {
        return false;   // the last administrator stays one
    }
    if ((mask & UserAutoLogin) && (flags & UserAutoLogin)) {
        for (uint32_t i = 0; i < MAX_USERS; ++i) users[i].flags &= ~UserAutoLogin;   // at most one
    }
    u->flags = (u->flags & ~mask) | (flags & mask);
    return true;
}

User* UserManager::getUserByUID(uint32_t uid) {
    for (uint32_t i = 0; i < MAX_USERS; i++) {
        if (users[i].valid && users[i].uid == uid) return &users[i];
    }
    return nullptr;
}

User* UserManager::getUserByName(const char* username) {
    if (!username) return nullptr;
    for (uint32_t i = 0; i < MAX_USERS; i++) {
        if (users[i].valid && strncmp(users[i].username, username, MAX_USERNAME_LEN) == 0) return &users[i];
    }
    return nullptr;
}

uint32_t UserManager::getUIDByName(const char* username) {
    User* u = getUserByName(username);
    return u ? u->uid : INVALID_UID;
}

User* UserManager::getUserByIndex(uint32_t idx) {
    if (idx >= MAX_USERS) return nullptr;
    return users[idx].valid ? &users[idx] : nullptr;
}

uint32_t UserManager::getUserCount() const {
    return userCount;
}

bool UserManager::authenticate(const char* username, const char* password) {
    if (!username || !password) return false;
    User* u = getUserByName(username);
    if (!u || u->locked) return false;
    return verify(*u, password);
}

bool UserManager::authenticateUID(uint32_t uid, const char* password) {
    if (!password) return false;
    User* u = getUserByUID(uid);
    if (!u || u->locked) return false;
    return verify(*u, password);
}

bool UserManager::isAdmin(uint32_t uid) {
    if (uid == ROOT_UID) return true;
    User* u = getUserByUID(uid);
    return u && (u->flags & UserAdmin);
}

uint32_t UserManager::adminCount() const {
    uint32_t n = 0;
    for (uint32_t i = 0; i < MAX_USERS; ++i) {
        if (users[i].valid && users[i].uid != ROOT_UID && (users[i].flags & UserAdmin)) ++n;
    }
    return n;
}

bool UserManager::needsSetup() const {
    if (!persistent_) return false;
    for (uint32_t i = 0; i < MAX_USERS; ++i) {
        if (users[i].valid && users[i].uid != ROOT_UID) return false;
    }
    return true;
}

uint32_t UserManager::allocateUID() {
    uint32_t candidate = nextUID;
    for (uint32_t tries = 0; tries < (0xFFFFFFFE - FIRST_USER_UID); tries++) {
        if (candidate == INVALID_UID) { candidate = FIRST_USER_UID; }
        if (!uidExists(candidate)) {
            nextUID = candidate + 1;
            return candidate;
        }
        candidate++;
    }
    return INVALID_UID;
}
