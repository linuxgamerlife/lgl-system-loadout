#include "core/system.h"

#include "core/process.h"

#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cctype>
#include <cstdlib>
#include <limits>
#include <sstream>

namespace loadout {
namespace {

std::string trimmed(const std::string &text)
{
    constexpr const char *whitespace = " \t\r\n\f\v";
    const auto first = text.find_first_not_of(whitespace);
    if (first == std::string::npos)
        return {};
    return text.substr(first, text.find_last_not_of(whitespace) - first + 1);
}

// PKEXEC_UID is only an identity when it parses as a non-zero uid; the helper
// applies the same rule before it accepts a session.
bool parseUid(const std::string &text, unsigned int &uid)
{
    if (text.empty())
        return false;
    for (const char character : text)
        if (character < '0' || character > '9')
            return false;
    try {
        const auto value = std::stoul(text);
        if (value == 0 || value > std::numeric_limits<uid_t>::max())
            return false;
        uid = static_cast<unsigned int>(value);
        return true;
    } catch (const std::exception &) {
        return false;
    }
}

Account accountFromPasswd(const passwd *entry)
{
    Account account;
    if (entry && entry->pw_name && *entry->pw_name && entry->pw_dir && *entry->pw_dir) {
        account.name = entry->pw_name;
        account.home = entry->pw_dir;
        account.uid = static_cast<unsigned int>(entry->pw_uid);
    }
    return account;
}

} // namespace

std::string parseFedoraVersion(const std::string &raw)
{
    const auto value = trimmed(raw);
    if (value.empty() || value.front() == '%')
        return "44";
    for (const char character : value)
        if (!std::isdigit(static_cast<unsigned char>(character)))
            return "44";
    return value;
}

TargetIdentity resolveTargetIdentity(const IdentityProbe &probe)
{
    TargetIdentity identity;

    // A real passwd hit is the only thing that can name a target account.
    const auto use = [&identity](const Account &account) {
        if (account.name == "root")
            identity.privileged = true;
        else {
            identity.user = account.name;
            identity.home = account.home;
            identity.uid = account.uid;
        }
    };

    const auto lookupUid = [&probe](const unsigned int uid) {
        return probe.lookupUid ? probe.lookupUid(uid) : Account{};
    };
    const auto lookupName = [&probe](const std::string &name) {
        return probe.lookupName ? probe.lookupName(name) : Account{};
    };
    const auto usable = [](const Account &account) {
        return !account.name.empty() && !account.home.empty();
    };

    if (probe.euid != 0) {
        const Account self = lookupUid(probe.uid);
        if (!usable(self)) {
            identity.error =
                "could not resolve the account for uid " + std::to_string(probe.uid);
            return identity;
        }
        use(self);
        return identity;
    }

    // Root: the process was started by pkexec, sudo, su, or a root login.
    unsigned int pkexecUid = 0;
    if (parseUid(probe.pkexecUid, pkexecUid)) {
        const Account caller = lookupUid(pkexecUid);
        if (!usable(caller)) {
            identity.error = "could not resolve the account for PKEXEC_UID " +
                             std::to_string(pkexecUid);
            return identity;
        }
        use(caller);
        return identity;
    }

    if (!probe.sudoUser.empty()) {
        const Account caller = lookupName(probe.sudoUser);
        if (!usable(caller)) {
            identity.error = "could not resolve SUDO_USER " + probe.sudoUser;
            return identity;
        }
        use(caller);
        return identity;
    }

    if (!probe.logname.empty() && probe.logname != "root") {
        const Account caller = lookupName(probe.logname);
        if (usable(caller))
            use(caller);
    }
    if (!identity.user.empty())
        return identity;

    // Nothing identified an unprivileged caller: this is a genuine root run.
    identity.privileged = true;
    return identity;
}

std::string homeDir(const SystemInfo &system)
{
    if (!system.targetHome.empty())
        return system.targetHome;
    if (system.targetUser.empty())
        return {};
    return "/home/" + system.targetUser;
}

std::string applicationsDir(const SystemInfo &system)
{
    const auto home = homeDir(system);
    return home.empty() ? home : home + "/Applications";
}

std::string homeProblem(const std::string &home, const unsigned int ownerUid)
{
    if (home.empty())
        return "the target account home directory could not be resolved";

    struct stat info {};
    if (::stat(home.c_str(), &info) != 0)
        return home + " does not exist";
    if (!S_ISDIR(info.st_mode))
        return home + " is not a directory";
    if (info.st_uid != ownerUid)
        return home + " is not owned by user id " + std::to_string(ownerUid);
    if (::access(home.c_str(), W_OK | X_OK) != 0)
        return home + " is not writable";
    return {};
}

SystemInfo detectSystem()
{
    SystemInfo system;

    const auto release = runCommand({"/usr/bin/rpm", "-E", "%fedora"}, 3000);
    system.fedoraVersion = parseFedoraVersion(release.output);

    const auto machine = runCommand({"/usr/bin/uname", "-m"}, 2000);
    const auto architecture = trimmed(machine.output);
    if (!architecture.empty() && architecture.size() <= 16) {
        system.architecture = architecture;
    } else {
#if defined(__aarch64__)
        system.architecture = "aarch64";
#elif defined(__x86_64__)
        system.architecture = "x86_64";
#endif
    }

    IdentityProbe probe;
    probe.uid = static_cast<unsigned int>(getuid());
    probe.euid = static_cast<unsigned int>(geteuid());
    if (const char *pkexecUid = std::getenv("PKEXEC_UID"))
        probe.pkexecUid = pkexecUid;
    if (const char *sudoUser = std::getenv("SUDO_USER"))
        probe.sudoUser = sudoUser;
    const auto login = runCommand({"/usr/bin/logname"}, 2000);
    probe.logname = trimmed(login.output);
    probe.lookupUid = [](const unsigned int uid) {
        return accountFromPasswd(getpwuid(static_cast<uid_t>(uid)));
    };
    probe.lookupName = [](const std::string &name) {
        return accountFromPasswd(getpwnam(name.c_str()));
    };

    const auto identity = resolveTargetIdentity(probe);
    system.targetUser = identity.user;
    system.targetHome = identity.home;
    system.targetUid = identity.uid;
    system.privileged = identity.privileged;
    system.identityError = identity.error;

    return system;
}

int availableDiskMb()
{
    const auto result = runCommand({"/usr/bin/df", "--output=avail", "-m", "/"}, 3000);
    std::istringstream lines(result.output);
    std::string line;
    std::string last;
    while (std::getline(lines, line))
        if (!trimmed(line).empty())
            last = trimmed(line);
    if (last.empty())
        return -1;
    try {
        const auto value = std::stoi(last);
        return value > 0 ? value : -1;
    } catch (const std::exception &) {
        return -1;
    }
}

bool helperActionKnown()
{
    const auto result = runCommand(
        {"/usr/bin/pkaction", "--action-id", "com.linuxgamerlife.lgl-system-loadout.run-helper"},
        3000);
    return result.exitCode == 0;
}

} // namespace loadout
