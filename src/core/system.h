#pragma once

#include <functional>
#include <string>

namespace loadout {

struct SystemInfo final {
    std::string fedoraVersion{"44"};
    std::string targetUser;
    std::string targetHome;
    unsigned int targetUid{0};
    // The caller really is root and no unprivileged account was identified.
    bool privileged{false};
    // Why the target account could not be resolved, when it could not.
    std::string identityError;
    std::string architecture{"x86_64"};
};

// A resolved passwd entry: the account user-scope tools are installed for.
struct Account final {
    std::string name;
    std::string home;
    unsigned int uid{0};
};

// The probe inputs are passed in rather than read from the process, so the
// resolution is testable without changing the identity of the test process.
struct IdentityProbe final {
    unsigned int uid{0};
    unsigned int euid{0};
    std::string pkexecUid;  // raw PKEXEC_UID, empty when unset
    std::string sudoUser;   // raw SUDO_USER, empty when unset
    std::string logname;    // raw logname output
    std::function<Account(unsigned int)> lookupUid;
    std::function<Account(const std::string &)> lookupName;
};

struct TargetIdentity final {
    std::string user;
    std::string home;
    unsigned int uid{0};
    bool privileged{false};
    std::string error;
};

// Resolve the account the wizard installs for. Never returns root for a caller
// it cannot identify, and never reads $HOME: pkexec and sudo both point it at
// root.
TargetIdentity resolveTargetIdentity(const IdentityProbe &probe);

// Startup probe: rpm -E %fedora, uname, and the invoking account. Only fast
// local binaries, with a timeout, and never dnf or the network.
SystemInfo detectSystem();

// The single source of truth for the user-scope paths.
std::string homeDir(const SystemInfo &system);
std::string applicationsDir(const SystemInfo &system);

// Explains why a user-scope step cannot write into `home`, or returns an empty
// string when it can.
std::string homeProblem(const std::string &home, unsigned int ownerUid);

std::string parseFedoraVersion(const std::string &raw);

int availableDiskMb();
bool helperActionKnown();

} // namespace loadout
