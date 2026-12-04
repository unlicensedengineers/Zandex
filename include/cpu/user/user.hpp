#pragma once
// The accounts (cpu/user/user.cpp; the Accounts syscall, 186): who can sign
// in, with a display name, flags (administrator, signs in by itself, hidden
// from the sign-in screen, no password) and a PBKDF2-SHA256 password hash.
//
// On an installed system they are kept in /config/users.db on the root disk
// (0600); on the live image there is one account, "live", an administrator
// without a password, in memory. root is always there (uid 0): hidden from
// the sign-in screen until someone gives it a password of their own, but
// its old password still works for programs that log in as root (login).
// Administrators count as privileged (Process::isPrivileged).

#include <stdint.h>
#include <stddef.h>

constexpr uint32_t MAX_USERS        = 32;
constexpr uint32_t ROOT_UID         = 0;
constexpr uint32_t ROOT_GID         = 0;
constexpr uint32_t INVALID_UID      = 0xFFFFFFFF;
constexpr uint32_t INVALID_GID      = 0xFFFFFFFF;
constexpr uint32_t FIRST_USER_UID   = 1000;
constexpr size_t   MAX_USERNAME_LEN = 32;
constexpr size_t   MAX_DISPLAY_LEN  = 64;
constexpr size_t   MAX_HOME_LEN     = 256;
constexpr size_t   MAX_SHELL_LEN    = 256;

// Account flags (also the ABI's AccountFlags).
enum UserFlags : uint32_t {
    UserAdmin      = 1u << 0,   // may change the system; counts as privileged
    UserAutoLogin  = 1u << 1,   // signs in by itself when the PC starts (at most one)
    UserHidden     = 1u << 2,   // not on the sign-in screen (root, until given a password)
    UserNoPassword = 1u << 3,   // signs in without a password
};

struct User {
    uint32_t uid;
    uint32_t gid;
    char     username[MAX_USERNAME_LEN];
    char     displayName[MAX_DISPLAY_LEN];
    uint32_t flags;
    uint8_t  salt[16];
    uint8_t  hash[32];
    uint64_t createdUnix;
    uint64_t passwordChangedUnix;
    char     homeDir[MAX_HOME_LEN];
    char     shell[MAX_SHELL_LEN];
    bool     valid;
    bool     locked;
};

class UserManager {
public:
    static UserManager& get();

    void initialize();
    // Once the root file system is mounted: read /config/users.db (an
    // installed system), or make the live account; write /etc/passwd and
    // /etc/group. `installed`: the root is a disk we may write.
    void startStorage(bool installed);

    // An account; its uid, or INVALID_UID (the name taken, no room, ...).
    uint32_t addAccount(const char* username, const char* displayName, const char* password, uint32_t flags);

    bool addUser(const char* username,
                 const char* password,
                 uint32_t    uid,
                 uint32_t    gid,
                 const char* homeDir,
                 const char* shell);

    bool removeUser(uint32_t uid);

    bool lockUser(uint32_t uid);
    bool unlockUser(uint32_t uid);

    // An empty password: none (UserNoPassword).
    bool setPassword(uint32_t uid, const char* newPassword);
    bool setDisplayName(uint32_t uid, const char* displayName);
    bool setFlags(uint32_t uid, uint32_t flags, uint32_t mask);

    User*    getUserByUID(uint32_t uid);
    User*    getUserByName(const char* username);
    uint32_t getUIDByName(const char* username);

    User* getUserByIndex(uint32_t idx);
    uint32_t getUserCount() const;

    bool authenticate(const char* username, const char* password);
    bool authenticateUID(uint32_t uid, const char* password);

    uint32_t allocateUID();

    bool isRoot(uint32_t uid) const { return uid == ROOT_UID; }
    bool isAdmin(uint32_t uid);
    uint32_t adminCount() const;

    bool persistent() const { return persistent_; }
    bool live() const { return live_; }
    // An installed system with no account but root: the first start asks for one.
    bool needsSetup() const;
    // The account the tests sign in as (QEMU fw_cfg opt/instantos/autologin).
    const char* forcedAutoLogin() const { return forcedAutoLogin_; }

    // Writes /config/users.db (when persistent) and /etc/passwd, /etc/group.
    void save();

private:
    UserManager() : nextUID(FIRST_USER_UID), userCount(0), initialized(false) {}

    UserManager(const UserManager&)            = delete;
    UserManager& operator=(const UserManager&) = delete;

    void createRootUser();
    bool uidExists(uint32_t uid) const;
    bool nameExists(const char* username) const;
    int  findFreeSlot() const;
    void hashInto(User& u, const char* password);
    bool verify(const User& u, const char* password) const;
    void load();
    void writeEtc();
    void makeHome(const User& u);

    User     users[MAX_USERS];
    uint32_t nextUID;
    uint32_t userCount;
    bool     initialized;
    bool     persistent_ = false;
    bool     live_ = false;
    char     forcedAutoLogin_[MAX_USERNAME_LEN] = {};
};
