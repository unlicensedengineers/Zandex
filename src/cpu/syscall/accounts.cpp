// Accounts (186): who can sign in (cpu/user/user.hpp; <instantos/accounts.h>).
#include <cpu/cereal/cereal.hpp>
#include <common/string.hpp>
#include <cpu/process/process.hpp>
#include <cpu/process/scheduler.hpp>
#include <cpu/syscall/syscall.hpp>
#include <cpu/user/user.hpp>

namespace {

void copyString(char* out, size_t size, const char* text) {
    size_t n = 0;
    for (; text && text[n] && n + 1 < size; ++n) out[n] = text[n];
    out[n] = '\0';
}

void fill(AccountInfo& out, const User& u) {
    memset(&out, 0, sizeof(out));
    out.uid = u.uid;
    out.gid = u.gid;
    out.flags = u.flags;
    out.createdUnix = u.createdUnix;
    out.passwordChangedUnix = u.passwordChangedUnix;
    copyString(out.name, sizeof(out.name), u.username);
    copyString(out.displayName, sizeof(out.displayName), u.displayName);
    copyString(out.home, sizeof(out.home), u.homeDir);
}

// User names: 1-31 of a-z, 0-9, '-', '_', starting with a letter.
bool validName(const char* name) {
    if (!name[0] || !(name[0] >= 'a' && name[0] <= 'z')) return false;
    size_t n = 0;
    for (; name[n]; ++n) {
        const char c = name[n];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
    }
    return n < MAX_USERNAME_LEN;
}

bool validDisplay(const char* text) {
    for (const char* c = text; *c; ++c) {
        if (*c == ':' || *c == '\n' || *c == '\r') return false;
    }
    return text[0] != '\0';
}

void wipe(AccountRequest& r) {
    volatile char* p = reinterpret_cast<volatile char*>(&r);
    for (size_t i = 0; i < sizeof(r); ++i) p[i] = 0;
}

}  // namespace

uint64_t Syscall::sys_accounts(uint64_t op, uint64_t a, uint64_t b, uint64_t c) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);
    UserManager& users = UserManager::get();
    const bool privileged = current->isPrivileged();
    const uint32_t me = current->getUID();

    switch (op) {
    case AccountsList: {
        const uint64_t capacity = b;
        uint64_t count = 0;
        for (uint32_t i = 0; i < MAX_USERS; ++i) {
            const User* u = users.getUserByIndex(i);
            if (!u) continue;
            if (a && count < capacity) {
                AccountInfo info;
                fill(info, *u);
                if (!copyToUser(a + count * sizeof(AccountInfo), &info, sizeof(info))) return syscall_error(SysErrFault);
            }
            ++count;
        }
        return count;
    }
    case AccountsStatusOp: {
        AccountsStatus status {};
        if (users.persistent()) status.flags |= AccountsPersistent;
        if (users.needsSetup()) status.flags |= AccountsNeedsSetup;
        if (users.live()) status.flags |= AccountsLive;
        status.count = users.getUserCount();
        copyString(status.forcedAutoLogin, sizeof(status.forcedAutoLogin), users.forcedAutoLogin());
        return copyToUser(a, &status, sizeof(status)) ? 0 : syscall_error(SysErrFault);
    }
    case AccountsRemove: {
        if (!privileged) return syscall_error(SysErrPermission);
        const uint32_t uid = static_cast<uint32_t>(a);
        User* u = users.getUserByUID(uid);
        if (!u) return syscall_error(SysErrNoEntry);
        if (uid == ROOT_UID || uid == me) return syscall_error(SysErrBusy);
        if ((u->flags & UserAdmin) && users.adminCount() <= 1) return syscall_error(SysErrBusy);
        users.removeUser(uid);
        users.save();
        return 0;
    }
    case AccountsSetFlags: {
        const uint32_t uid = static_cast<uint32_t>(a);
        const uint32_t flags = static_cast<uint32_t>(b);
        uint32_t mask = static_cast<uint32_t>(c) & (AccountAdmin | AccountAutoLogin | AccountHidden);
        if (!users.getUserByUID(uid)) return syscall_error(SysErrNoEntry);
        if ((mask & (AccountAdmin | AccountHidden)) && !privileged) return syscall_error(SysErrPermission);
        if ((mask & AccountAutoLogin) && !privileged && uid != me) return syscall_error(SysErrPermission);
        if (!users.setFlags(uid, flags, mask)) return syscall_error(SysErrBusy);
        users.save();
        return 0;
    }
    default:
        break;
    }

    // The rest take an AccountRequest.
    AccountRequest request;
    if (!copyFromUser(&request, a, sizeof(request))) return syscall_error(SysErrFault);
    request.name[sizeof(request.name) - 1] = '\0';
    request.displayName[sizeof(request.displayName) - 1] = '\0';
    request.password[sizeof(request.password) - 1] = '\0';
    request.oldPassword[sizeof(request.oldPassword) - 1] = '\0';
    uint64_t result = 0;

    switch (op) {
    case AccountsAdd: {
        if (!privileged) {
            result = syscall_error(SysErrPermission);
        } else if (!validName(request.name) || (request.displayName[0] && !validDisplay(request.displayName))) {
            result = syscall_error(SysErrInvalid);
        } else if (users.getUserByName(request.name)) {
            result = syscall_error(SysErrExists);
        } else {
            const uint32_t uid = users.addAccount(request.name, request.displayName, request.password,
                                                  request.flags & (AccountAdmin | AccountAutoLogin));
            if (uid == INVALID_UID) {
                result = syscall_error(SysErrNoSpace);
            } else {
                users.save();
                result = uid;
            }
        }
        break;
    }
    case AccountsSetPassword: {
        User* u = users.getUserByUID(request.uid);
        if (!u) {
            result = syscall_error(SysErrNoEntry);
        } else if (request.uid != me && !privileged) {
            result = syscall_error(SysErrPermission);
        } else if (request.uid == me && !privileged && !users.authenticateUID(me, request.oldPassword)) {
            result = syscall_error(SysErrAccess);   // your own: the old one first
        } else if (request.uid == me && privileged && me != ROOT_UID &&
                   !(u->flags & UserNoPassword) && !users.authenticateUID(me, request.oldPassword)) {
            result = syscall_error(SysErrAccess);   // an administrator's own too
        } else {
            users.setPassword(request.uid, request.password);
            users.save();
        }
        break;
    }
    case AccountsSetDisplayName: {
        if (!users.getUserByUID(request.uid)) {
            result = syscall_error(SysErrNoEntry);
        } else if (request.uid != me && !privileged) {
            result = syscall_error(SysErrPermission);
        } else if (!validDisplay(request.displayName) || !users.setDisplayName(request.uid, request.displayName)) {
            result = syscall_error(SysErrInvalid);
        } else {
            users.save();
        }
        break;
    }
    case AccountsVerify: {
        // The sign-in and lock screens (the compositor runs as root).
        if (me != ROOT_UID) {
            result = syscall_error(SysErrPermission);
        } else {
            User* u = request.name[0] ? users.getUserByName(request.name) : users.getUserByUID(request.uid);
            result = u && users.authenticateUID(u->uid, request.password) ? 0 : syscall_error(SysErrAccess);
        }
        break;
    }
    case AccountsBecome: {
        // su: the account's own password, whoever asks.
        User* u = users.getUserByName(request.name);
        if (!u) {
            result = syscall_error(SysErrNoEntry);
        } else if (!users.authenticateUID(u->uid, request.password)) {
            result = syscall_error(SysErrAccess);
            Cereal::get().write("[accounts] su: a wrong password for ");
            Cereal::get().write(u->username);
            Cereal::get().write("\n");
        } else {
            current->setUID(u->uid);
            current->setGID(u->gid);
            Cereal::get().write("[accounts] su: became ");
            Cereal::get().write(u->username);
            Cereal::get().write("\n");
        }
        break;
    }
    default:
        result = syscall_error(SysErrInvalid);
        break;
    }
    wipe(request);
    return result;
}
