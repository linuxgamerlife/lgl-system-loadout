#include "core/plan.h"
#include "core/selection.h"
#include "core/system.h"

#include <glib.h>

#include <set>
#include <string>

using namespace loadout;

namespace {

IdentityProbe probeFor(const unsigned int uid, const unsigned int euid)
{
    IdentityProbe probe;
    probe.uid = uid;
    probe.euid = euid;
    probe.lookupUid = [](const unsigned int id) -> Account {
        if (id == 1000)
            return {"lgl", "/home/lgl", 1000};
        return {};
    };
    probe.lookupName = [](const std::string &name) -> Account {
        if (name == "lgl")
            return {"lgl", "/home/lgl", 1000};
        if (name == "root")
            return {"root", "/root", 0};
        return {};
    };
    return probe;
}

void resolvesTheInvokingUser()
{
    const auto identity = resolveTargetIdentity(probeFor(1000, 1000));
    g_assert_true(identity.error.empty());
    g_assert_false(identity.privileged);
    g_assert_cmpstr(identity.user.c_str(), ==, "lgl");
    g_assert_cmpstr(identity.home.c_str(), ==, "/home/lgl");
    g_assert_cmpuint(identity.uid, ==, 1000);
}

void failsClosedWithoutAPasswdEntry()
{
    auto probe = probeFor(1000, 1000);
    probe.lookupUid = [](const unsigned int) -> Account { return {}; };

    const auto identity = resolveTargetIdentity(probe);
    g_assert_false(identity.error.empty());
    g_assert_true(identity.user.empty());
    g_assert_true(identity.home.empty());
    g_assert_false(identity.privileged);
    // The bug this guards: an unresolvable caller used to become root.
    g_assert_cmpstr(identity.user.c_str(), !=, "root");
    g_assert_cmpstr(identity.home.c_str(), !=, "/root");
}

void usesPkexecUidOverHomeAndLogname()
{
    g_setenv("HOME", "/root", TRUE);

    auto probe = probeFor(0, 0);
    probe.pkexecUid = "1000";
    probe.logname = "root";

    const auto identity = resolveTargetIdentity(probe);
    g_assert_true(identity.error.empty());
    g_assert_false(identity.privileged);
    g_assert_cmpstr(identity.user.c_str(), ==, "lgl");
    g_assert_cmpstr(identity.home.c_str(), ==, "/home/lgl");
    g_assert_cmpstr(identity.home.c_str(), !=, "/root");
}

void rejectsPkexecZero()
{
    auto probe = probeFor(0, 0);
    probe.pkexecUid = "0";
    probe.logname = "root";

    const auto identity = resolveTargetIdentity(probe);
    g_assert_true(identity.privileged);
    g_assert_true(identity.user.empty());
    g_assert_true(identity.home.empty());
}

void usesSudoUser()
{
    g_setenv("HOME", "/root", TRUE);

    auto probe = probeFor(0, 0);
    probe.sudoUser = "lgl";
    probe.logname = "root";

    const auto identity = resolveTargetIdentity(probe);
    g_assert_true(identity.error.empty());
    g_assert_false(identity.privileged);
    g_assert_cmpstr(identity.user.c_str(), ==, "lgl");
    g_assert_cmpstr(identity.home.c_str(), ==, "/home/lgl");
}

void rootSessionHasNoTarget()
{
    auto probe = probeFor(0, 0);
    probe.logname = "root";

    const auto identity = resolveTargetIdentity(probe);
    g_assert_true(identity.privileged);
    g_assert_true(identity.error.empty());
    g_assert_true(identity.user.empty());
    g_assert_true(identity.home.empty());

    SystemInfo system;
    system.targetUser = identity.user;
    system.targetHome = identity.home;
    system.targetUid = identity.uid;

    Selection selection;
    selection.set("content/audacity", true);
    const auto plan = buildPlan(selection, system, "/run/lgl-abc123");

    bool blocked = false;
    for (const auto &step : plan) {
        g_assert_false(step.local);
        for (const auto &argument : step.command)
            g_assert_false(argument.rfind("/root", 0) == 0);
        if (step.desktop)
            g_assert_cmpstr(step.desktop->home.c_str(), !=, "/root");
        if (!step.blockReason.empty())
            blocked = true;
    }
    g_assert_true(blocked);
}

void appImageInstallNeverTargetsRoot()
{
    SystemInfo system;
    system.targetUser = "lgl";
    system.targetHome = "/home/lgl";
    system.targetUid = 1000;

    Selection selection;
    selection.set("content/audacity", true);
    selection.set("comms/artcraft", true);
    const auto plan = buildPlan(selection, system, "/run/lgl-abc123");

    bool local = false;
    std::set<std::string> desktops;
    for (const auto &step : plan) {
        for (const auto &argument : step.command)
            g_assert_false(argument.rfind("/root", 0) == 0);
        if (step.local) {
            local = true;
            g_assert_cmpstr(step.localHome.c_str(), ==, "/home/lgl");
        }
        if (step.desktop) {
            desktops.insert(step.desktop->id);
            g_assert_cmpstr(step.desktop->home.c_str(), !=, "/root");
            g_assert_false(step.desktop->executable.rfind("/root", 0) == 0);
        }
    }
    g_assert_true(local);
    g_assert_cmpuint(desktops.size(), ==, 2);
}

void unresolvedIdentityChecksAvoidTheRootFilesystem()
{
    SystemInfo system;  // no target user or home: the identity did not resolve.

    for (const char *key :
         {"content/audacity", "comms/artcraft", "development/opencode", "development/herdr"}) {
        const auto check = checkFor(key, system);
        // The system-wide checks must survive even without a home.
        g_assert_cmpuint(check.any.size(), >=, 2);
        for (const auto &argv : check.any) {
            for (const auto &argument : argv) {
                g_assert_cmpstr(argument.c_str(), !=, "/");
                g_assert_false(argument.rfind("/.", 0) == 0);
            }
        }
    }
}

} // namespace

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, nullptr);
    g_test_add_func("/system/invoking-user", resolvesTheInvokingUser);
    g_test_add_func("/system/no-passwd-entry", failsClosedWithoutAPasswdEntry);
    g_test_add_func("/system/pkexec-uid", usesPkexecUidOverHomeAndLogname);
    g_test_add_func("/system/pkexec-zero", rejectsPkexecZero);
    g_test_add_func("/system/sudo-user", usesSudoUser);
    g_test_add_func("/system/root-session", rootSessionHasNoTarget);
    g_test_add_func("/system/appimage-target", appImageInstallNeverTargetsRoot);
    g_test_add_func("/system/check-root-filesystem", unresolvedIdentityChecksAvoidTheRootFilesystem);
    return g_test_run();
}
